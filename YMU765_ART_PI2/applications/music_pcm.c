#include "music_pcm.h"
#include "ymu765.h"
#include "stm32h7rsxx.h"
#include <math.h>
#include <rtatomic.h>
#include <rtthread.h>
#include <string.h>

enum {
    FILTER_TAPS = 48, FILTER_CENTER = FILTER_TAPS / 2 - 1, FILTER_PHASES = 32,
    HISTORY_FRAMES = 64, FILTER_SCALE = 32768, SOURCE_BLOCK_FRAMES = 512,
    RING_FRAMES = 1024, REFILL_FRAMES = 256, PG_STEP = 16,
    PCM_QUEUE_BLOCKS = 12, PCM_PREFILL_BLOCKS = 8, READER_PRIORITY = 19
};

/* The MA-5 stream voices play separate 1024-frame PCM16 rings. */
static const uint16_t sample_base[2] = {0x4000u, 0x4800u};
static const uint16_t descriptor[2] = {0x5C00u, 0x5800u};

typedef struct {
    music_result_t result;
    uint16_t frames;
    bool end;
    int16_t pcm[2][REFILL_FRAMES];
} pcm_block_t;

typedef struct {
    const music_pcm_source_t *source;
    uint32_t phase, output_rate;
    uint64_t decoded, center, source_end;
    unsigned read_pos, read_end;
    int16_t input[SOURCE_BLOCK_FRAMES * 2];
    int16_t history[2][2 * HISTORY_FRAMES];
    int16_t filter[FILTER_PHASES][FILTER_TAPS];
    rt_mq_t queue;
    struct rt_semaphore reader_primed, reader_exit;
    rt_atomic_t reader_done, stop_reader;
} pcm_stream_t;

static void init_filter(pcm_stream_t *stream)
{
    const float pi = 3.14159265358979323846f;
    const float ratio = (float)stream->output_rate / (float)stream->source->rate;
    const float cutoff = 0.455f * (ratio < 1.0f ? ratio : 1.0f);
    float window[FILTER_TAPS];
    for (unsigned tap = 0; tap < FILTER_TAPS; ++tap) {
        const float angle = 2.0f * pi * (float)tap / (FILTER_TAPS - 1u);
        window[tap] = 0.42f - 0.5f * cosf(angle) + 0.08f * cosf(2.0f * angle);
    }
    for (unsigned phase = 0; phase < FILTER_PHASES; ++phase) {
        float coeff[FILTER_TAPS];
        float sum = 0.0f;
        for (unsigned tap = 0; tap < FILTER_TAPS; ++tap) {
            const float distance = (float)tap - FILTER_CENTER - (float)phase / FILTER_PHASES;
            const float angle = pi * distance;
            const float sinc = distance == 0.0f ? 2.0f * cutoff : sinf(2.0f * cutoff * angle) / angle;
            coeff[tap] = sinc * window[tap];
            sum += coeff[tap];
        }
        for (unsigned tap = 0; tap < FILTER_TAPS; ++tap) {
            const float scaled = coeff[tap] * (FILTER_SCALE / sum);
            stream->filter[phase][tap] = (int16_t)(scaled + (scaled >= 0.0f ? 0.5f : -0.5f));
        }
    }
}

static music_result_t decode_through(pcm_stream_t *stream, uint64_t last)
{
    const unsigned channels = stream->source->channels;
    while (stream->decoded <= last) {
        if (stream->decoded < stream->source_end && stream->read_pos == stream->read_end) {
            unsigned count = 0;
            const music_result_t result = stream->source->read(stream->source->context,
                stream->input, SOURCE_BLOCK_FRAMES, &count);
            if (result != MUSIC_OK) { return result; }
            stream->read_pos = 0;
            stream->read_end = count;
            if (count < SOURCE_BLOCK_FRAMES) { stream->source_end = stream->decoded + count; }
        }
        const bool have_frame = stream->decoded < stream->source_end;
        const unsigned frame = stream->read_pos * channels;
        const unsigned slot = (unsigned)stream->decoded % HISTORY_FRAMES;
        for (unsigned channel = 0; channel < channels; ++channel) {
            const int16_t sample = have_frame ? stream->input[frame + channel] : 0;
            /* Mirror the ring so the filter always reads a contiguous window. */
            stream->history[channel][slot] = sample;
            stream->history[channel][slot + HISTORY_FRAMES] = sample;
        }
        if (have_frame) { ++stream->read_pos; }
        ++stream->decoded;
    }
    return MUSIC_OK;
}

static music_result_t render_block(pcm_stream_t *stream, pcm_block_t *block)
{
    const unsigned channels = stream->source->channels;
    const uint32_t source_step = stream->source->rate / stream->output_rate;
    const uint32_t phase_step = stream->source->rate % stream->output_rate;
    memset(block->pcm, 0, sizeof block->pcm);
    unsigned frame = 0;
    for (; frame < REFILL_FRAMES && stream->center < stream->source_end; ++frame) {
        const music_result_t result = decode_through(stream, stream->center + FILTER_TAPS / 2u);
        if (result != MUSIC_OK) { return result; }
        if (stream->center >= stream->source_end) { break; }
        const unsigned phase = stream->phase * FILTER_PHASES / stream->output_rate;
        const int16_t *coeff = stream->filter[phase];
        const unsigned first = (stream->center - FILTER_CENTER) % HISTORY_FRAMES;
        for (unsigned channel = 0; channel < channels; ++channel) {
            const int16_t *samples = stream->history[channel] + first;
            int64_t sum = 0;
            /* The M7 can accumulate two signed PCM16 products per instruction. */
            for (unsigned tap = 0; tap < FILTER_TAPS; tap += 2u) {
                const uint32_t pair = __UNALIGNED_UINT32_READ(samples + tap);
                const uint32_t weights = __UNALIGNED_UINT32_READ(coeff + tap);
                sum = (int64_t)__SMLALD(pair, weights, (uint64_t)sum);
            }
            sum /= FILTER_SCALE;
            block->pcm[channel][frame] = (int16_t)(sum < INT16_MIN ? INT16_MIN : sum > INT16_MAX ? INT16_MAX : sum);
        }
        stream->center += source_step;
        stream->phase += phase_step;
        if (stream->phase >= stream->output_rate) {
            stream->phase -= stream->output_rate;
            ++stream->center;
        }
    }
    block->frames = (uint16_t)frame;
    block->end = stream->center >= stream->source_end;
    return MUSIC_OK;
}

static void read_audio(void *arg)
{
    pcm_stream_t *stream = arg;
    pcm_block_t block;
    unsigned priming = PCM_PREFILL_BLOCKS;
    uint64_t send_until = UINT64_MAX;
    for (uint64_t sent_blocks = 0; sent_blocks < send_until; ++sent_blocks) {
        if (rt_atomic_load(&stream->stop_reader)) { break; }
        if (send_until == UINT64_MAX) {
            block.result = render_block(stream, &block);
            if (block.result == MUSIC_OK && block.end) {
                /* Always fill the initial ring and send a silent block after EOF. */
                send_until = sent_blocks + 2;
                if (send_until < RING_FRAMES / REFILL_FRAMES) { send_until = RING_FRAMES / REFILL_FRAMES; }
            }
        } else {
            memset(&block, 0, sizeof block);
            block.end = true;
        }
        rt_err_t sent;
        do {
            sent = rt_mq_send_wait(stream->queue, &block, sizeof block, rt_tick_from_millisecond(5));
        } while (sent == -RT_ETIMEOUT && !rt_atomic_load(&stream->stop_reader));
        if (sent == RT_EOK && priming && --priming == 0) { rt_sem_release(&stream->reader_primed); }
        if (sent != RT_EOK || block.result != MUSIC_OK) { break; }
    }
    rt_atomic_store(&stream->reader_done, 1);
    if (priming) { rt_sem_release(&stream->reader_primed); }
    rt_sem_release(&stream->reader_exit);
}

static bool start_reader(pcm_stream_t *stream)
{
    stream->queue = rt_mq_create("audpcm", sizeof(pcm_block_t), PCM_QUEUE_BLOCKS, RT_IPC_FLAG_FIFO);
    if (!stream->queue) { return false; }
    if (rt_sem_init(&stream->reader_primed, "audbuf", 0, RT_IPC_FLAG_FIFO) == RT_EOK) {
        if (rt_sem_init(&stream->reader_exit, "audend", 0, RT_IPC_FLAG_FIFO) == RT_EOK) {
            /* Fill ahead from TF while the higher-priority player services the chip. */
            rt_thread_t reader = rt_thread_create("audread", read_audio, stream, 12288, READER_PRIORITY, 10);
            if (reader) {
                if (rt_thread_startup(reader) == RT_EOK) { return true; }
                rt_thread_delete(reader);
            }
            rt_sem_detach(&stream->reader_exit);
        }
        rt_sem_detach(&stream->reader_primed);
    }
    rt_mq_delete(stream->queue);
    return false;
}

static bool upload_block(const pcm_block_t *block, unsigned channels, uint64_t position)
{
    const uint16_t offset = (uint16_t)((position % RING_FRAMES) * 2u);
    for (unsigned channel = 0; channel < channels; ++channel) {
        if (ymu_pcm_upload(sample_base[channel] + offset, block->pcm[channel], REFILL_FRAMES) != YMU_OK) {
            return false;
        }
    }
    return true;
}

static music_result_t run_stream(pcm_stream_t *stream, music_player_t *player)
{
    const unsigned channels = stream->source->channels;
    pcm_block_t block;
    uint64_t end = UINT64_MAX;
    for (unsigned channel = 0; channel < channels; ++channel) {
        const uint8_t pan = channels == 1 ? 15u : (uint8_t)(channel * 31u);
        if (ymu_pcm_write_descriptor(descriptor[channel], sample_base[channel], RING_FRAMES, pan, true) != YMU_OK) {
            return MUSIC_CHIP_ERROR;
        }
        ymu_set_channel_panpot((uint8_t)channel, channels == 1 ? 0x3Cu : (uint8_t)(channel * 0x7Cu));
    }
    while (rt_sem_take(&stream->reader_primed, rt_tick_from_millisecond(5)) != RT_EOK) {
        if (!player->wait(player->context, 0)) { return MUSIC_STOPPED; }
    }
    for (unsigned offset = 0; offset < RING_FRAMES; offset += REFILL_FRAMES) {
        while (rt_mq_recv(stream->queue, &block, sizeof block, rt_tick_from_millisecond(5)) != sizeof block) {
            if (!player->wait(player->context, 0)) { return MUSIC_STOPPED; }
            if (rt_atomic_load(&stream->reader_done)) { return MUSIC_IO_ERROR; }
        }
        if (!player->wait(player->context, 0)) { return MUSIC_STOPPED; }
        if (block.result != MUSIC_OK) { return block.result; }
        if (block.end && end == UINT64_MAX) { end = offset + block.frames; }
        if (!upload_block(&block, channels, offset)) { return MUSIC_CHIP_ERROR; }
    }

    if (end == 0) { return MUSIC_INVALID; }
    uint64_t loaded = RING_FRAMES;
    uint64_t played[2] = {0};
    const rt_tick_t ring_ticks = (RING_FRAMES * RT_TICK_PER_SECOND) / stream->output_rate;
    rt_tick_t last_poll = rt_tick_get();
    rt_tick_t last_motion = last_poll;
    uint64_t previous = 0;
    bool staged = false;
    music_output_enable(player);
    for (unsigned channel = 0; channel < channels; ++channel) {
        ymu_pcm_start((uint8_t)channel, descriptor[channel], 0x7Cu, sample_base[channel], RING_FRAMES);
    }

    for (;;) {
        if (!player->wait(player->context, 0)) { return MUSIC_STOPPED; }
        /* Prepare the next block before its slot is available. One block of zero padding
           also gives the reader time to observe the final play position after EOF. */
        const bool needs_block = end == UINT64_MAX || loaded < end + REFILL_FRAMES;
        if (!staged && needs_block && rt_mq_recv(stream->queue, &block, sizeof block, 0) == sizeof block) {
            if (block.result != MUSIC_OK) { return block.result; }
            if (block.end && end == UINT64_MAX) { end = loaded + block.frames; }
            staged = true;
        }
        const rt_tick_t now = rt_tick_get();
        if (now - last_poll >= ring_ticks) { return MUSIC_UNDERRUN; }
        last_poll = now;
        uint64_t slow = UINT64_MAX, fast = 0;
        for (unsigned channel = 0; channel < channels; ++channel) {
            const unsigned address = (ymu_ireg_read((uint8_t)(YMU_IMD_STREAM_PG0 + channel)) & 0x3Fu) * PG_STEP;
            played[channel] += (address - (unsigned)played[channel]) & (RING_FRAMES - 1u);
            if (played[channel] < slow) { slow = played[channel]; }
            if (played[channel] > fast) { fast = played[channel]; }
        }
        if (slow != previous) { previous = slow; last_motion = now; }
        else if (now - last_motion >= 2u * ring_ticks) { return MUSIC_CHIP_ERROR; }
        const uint64_t consumed = slow < end ? slow : end;
        player->elapsed_us = consumed * 1000000u / stream->output_rate;
        if (slow >= end) { return MUSIC_OK; }
        if (needs_block && fast + PG_STEP >= loaded) { return MUSIC_UNDERRUN; }
        if (staged && slow + RING_FRAMES >= loaded + REFILL_FRAMES) {
            if (!upload_block(&block, channels, loaded)) { return MUSIC_CHIP_ERROR; }
            loaded += REFILL_FRAMES;
            staged = false;
            ++player->events;
            continue;
        }
        rt_thread_mdelay(1);
    }
}

music_result_t music_play_pcm(const music_pcm_source_t *source, music_player_t *player)
{
    if (!source->rate || source->rate > 384000u || source->channels < 1 || source->channels > 2) {
        return MUSIC_UNSUPPORTED;
    }
    pcm_stream_t *stream = rt_calloc(1, sizeof *stream);
    if (!stream) { return MUSIC_NO_MEMORY; }
    const uint32_t errors = ymu_err_count;
    if (ymu_init(YMU765_SCORE_RATE_HZ) != YMU_OK) {
        rt_free(stream);
        return MUSIC_CHIP_ERROR;
    }
    music_output_disable(player);
    stream->source = source;
    stream->output_rate = ymu_sample_rate_hz();
    stream->source_end = UINT64_MAX;
    player->sample_rate_hz = stream->output_rate;
    player->source_rate_hz = source->rate;
    player->source_channels = source->channels;
    init_filter(stream);
    if (!start_reader(stream)) { rt_free(stream); return MUSIC_NO_MEMORY; }

    const music_result_t result = run_stream(stream, player);
    music_output_disable(player);
    for (uint8_t channel = 0; channel < source->channels; ++channel) { ymu_pcm_stop(channel); }
    rt_atomic_store(&stream->stop_reader, 1);
    rt_sem_take(&stream->reader_exit, RT_WAITING_FOREVER);
    rt_sem_detach(&stream->reader_exit);
    rt_sem_detach(&stream->reader_primed);
    rt_mq_delete(stream->queue);
    rt_free(stream);
    if (result == MUSIC_OK && errors != ymu_err_count) { return MUSIC_CHIP_ERROR; }
    return result;
}
