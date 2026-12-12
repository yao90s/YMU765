#include "music_score.h"
#include "opl2ma5.h"
#include "opl3ma5.h"
#include "opnma5.h"
#include "opna_adpcm.h"
#include <rtthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

enum {
    VGM_TIMEBASE = 44100, VGM_READ_BYTES = 4096, ADPCM_POLL_TICKS = 88, PCM_PG_STEP = 16,
    VGM_YM3812_CLOCK_OFFSET = 0x50, VGM_YM3526_CLOCK_OFFSET = 0x54, VGM_YMF262_CLOCK_OFFSET = 0x5C,
    VGM_YM2203_CLOCK_OFFSET = 0x44, VGM_YM2608_CLOCK_OFFSET = 0x48
};

#define VGM_CLOCK_DUAL   UINT32_C(0x40000000)
#define VGM_CLOCK_STEREO UINT32_C(0x80000000)
#define VGM_CLOCK_MASK   UINT32_C(0x3FFFFFFF)

typedef enum { VGM_YM3812, VGM_YM3526, VGM_YMF262, VGM_YM2203, VGM_YM2608, VGM_CHIP_COUNT } vgm_chip_t;
typedef enum { VGM_WRITE, VGM_WAIT, VGM_ADPCM_DATA, VGM_END } vgm_event_kind_t;

typedef struct {
    vgm_event_kind_t kind;
    vgm_chip_t chip;
    uint32_t block_size, ticks;
    uint16_t address;
    uint8_t value;
} vgm_event_t;

typedef struct {
    const uint8_t *data;
    int fd;
    uint32_t size, position, end, clock;
    uint32_t declared_ticks;
    uint32_t s98_divisor, s98_whole, s98_fraction, s98_remainder;
    uint32_t cache_start, cache_length;
    uint8_t cache[VGM_READ_BYTES];
    vgm_chip_t chip;
    bool dual_opl2, split_opl2, io_error, legacy_eof, defeated_fm6, s98;
} vgm_stream_t;

typedef struct {
    vgm_stream_t source;
    opna_adpcm_t *decoder;
    uint64_t ticks, rendered, next_frame, loaded, next_poll;
    uint64_t played[2];
    uint64_t wall_deadline;
    int64_t wall_adjust;
    rt_tick_t last_poll, last_motion;
    uint32_t output_rate;
    int16_t pcm[2][OPNA_ADPCM_BLOCK_FRAMES];
    bool ended;
} vgm_adpcm_t;

static uint32_t le32(const uint8_t *p)
{
    return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool refill(vgm_stream_t *stream, uint32_t offset)
{
    const uint32_t available = stream->size - offset;
    const uint32_t count = available < sizeof stream->cache ? available : sizeof stream->cache;
    if (lseek(stream->fd, (off_t)offset, SEEK_SET) != (off_t)offset) {
        stream->io_error = true;
        return false;
    }
    size_t got = 0;
    while (got < count) {
        const ssize_t n = read(stream->fd, stream->cache + got, count - got);
        if (n <= 0) { stream->io_error = true; return false; }
        got += (size_t)n;
    }
    stream->cache_start = offset;
    stream->cache_length = count;
    return true;
}

static bool read_vgm(vgm_stream_t *stream, uint8_t *dest, unsigned count)
{
    if (count > stream->end - stream->position) { return false; }
    if (stream->data) {
        memcpy(dest, stream->data + stream->position, count);
        stream->position += count;
        return true;
    }
    while (count) {
        const uint32_t offset = stream->position - stream->cache_start;
        if (offset >= stream->cache_length) {
            if (!refill(stream, stream->position)) { return false; }
        }
        const uint32_t index = stream->position - stream->cache_start;
        const uint32_t available = stream->cache_length - index;
        const unsigned bytes = count < available ? count : available;
        memcpy(dest, stream->cache + index, bytes);
        stream->position += bytes;
        dest += bytes;
        count -= bytes;
    }
    return true;
}

static music_result_t bad_read(const vgm_stream_t *stream)
{
    return stream->io_error ? MUSIC_IO_ERROR : MUSIC_INVALID;
}

static music_result_t read_vgm_event(vgm_stream_t *stream, vgm_event_t *event);

static music_result_t parse_vgm_header(vgm_stream_t *stream)
{
    uint8_t header[0x60] = {0};
    if (stream->size < 0x40) { return MUSIC_INVALID; }
    const unsigned length = stream->size < sizeof header ? stream->size : sizeof header;
    if (!read_vgm(stream, header, length)) { return bad_read(stream); }
    const uint32_t version = le32(header + 8);
    if (memcmp(header, "Vgm ", 4) != 0 || version < 0x151u) { return MUSIC_UNSUPPORTED; }
    const uint32_t data_offset = le32(header + 0x34);
    const uint32_t eof_offset = le32(header + 4);
    const uint64_t start = data_offset ? 0x34ull + data_offset : 0x40u;
    const uint64_t eof = eof_offset ? 4ull + eof_offset : stream->size;
    const uint32_t gd3_offset = le32(header + 0x14);
    const uint64_t commands_end = gd3_offset ? 0x14ull + gd3_offset : eof;
    if (start < 0x40u || start >= commands_end || commands_end > eof || eof > stream->size) { return MUSIC_INVALID; }

    /* VGM 1.50+ permits short headers. Data bytes must not be interpreted as clock fields. */
    static const uint8_t offsets[VGM_CHIP_COUNT] = {
        VGM_YM3812_CLOCK_OFFSET, VGM_YM3526_CLOCK_OFFSET, VGM_YMF262_CLOCK_OFFSET,
        VGM_YM2203_CLOCK_OFFSET, VGM_YM2608_CLOCK_OFFSET
    };
    uint32_t clocks[VGM_CHIP_COUNT] = {0};
    unsigned chips = 0;
    for (unsigned i = 0; i < VGM_CHIP_COUNT; ++i) {
        if (start < (unsigned)offsets[i] + 4u) { continue; }
        clocks[i] = le32(header + offsets[i]);
        if (clocks[i] & VGM_CLOCK_MASK) {
            stream->chip = (vgm_chip_t)i;
            ++chips;
        }
    }
    if (!chips) { return MUSIC_UNSUPPORTED; }
    stream->position = (uint32_t)start;
    stream->end = (uint32_t)commands_end;
    /* Some logs, including PAL, declare multiple clocks but write only one chip family. */
    if (chips > 1u) {
        vgm_event_t first;
        do {
            const music_result_t result = read_vgm_event(stream, &first);
            if (result != MUSIC_OK) { return result; }
        } while (first.kind == VGM_WAIT || first.kind == VGM_ADPCM_DATA);
        if (first.kind == VGM_END) { return MUSIC_INVALID; }
        stream->chip = first.chip;
        stream->position = (uint32_t)start;
    }
    const uint32_t clock = clocks[stream->chip], flags = clock & ~VGM_CLOCK_MASK;
    stream->clock = clock & VGM_CLOCK_MASK;
    stream->dual_opl2 = stream->chip == VGM_YM3812 && (flags & VGM_CLOCK_DUAL);
    stream->split_opl2 = stream->dual_opl2 && (flags & VGM_CLOCK_STEREO);
    if (!stream->clock || (flags && !stream->dual_opl2)) { return MUSIC_UNSUPPORTED; }
    stream->declared_ticks = le32(header + 0x18);
    /* PAL's VGM 1.51 OPL2 logs end at a command boundary without an 0x66 opcode. */
    stream->legacy_eof = stream->chip == VGM_YM3812 && !stream->dual_opl2 && version == 0x151u && !gd3_offset &&
                         eof_offset && eof == stream->size && stream->declared_ticks;
    return MUSIC_OK;
}

static music_result_t read_vgm_event(vgm_stream_t *stream, vgm_event_t *event)
{
    uint8_t opcode, bytes[6];
    if (!read_vgm(stream, &opcode, 1)) { return bad_read(stream); }
    if (opcode == 0x66u) {
        event->kind = VGM_END;
        return MUSIC_OK;
    }
    if (opcode == 0x55u || opcode == 0x56u || opcode == 0x57u ||
        opcode == 0x5Au || opcode == 0xAAu || opcode == 0x5Bu || opcode == 0x5Eu || opcode == 0x5Fu) {
        if (!read_vgm(stream, bytes, 2)) { return bad_read(stream); }
        event->kind = VGM_WRITE;
        switch (opcode) {
        case 0x55u: event->chip = VGM_YM2203; break;
        case 0x56u: case 0x57u: event->chip = VGM_YM2608; break;
        case 0x5Bu: event->chip = VGM_YM3526; break;
        case 0x5Eu: case 0x5Fu: event->chip = VGM_YMF262; break;
        default: event->chip = VGM_YM3812; break;
        }
        event->address = bytes[0] + (opcode == 0x57u || opcode == 0x5Fu || opcode == 0xAAu ? 0x100u : 0u);
        event->value = bytes[1];
        return MUSIC_OK;
    }
    event->kind = VGM_WAIT;
    if (opcode == 0x61u) {
        if (!read_vgm(stream, bytes, 2)) { return bad_read(stream); }
        event->ticks = (uint16_t)(bytes[0] | ((uint16_t)bytes[1] << 8));
    } else if (opcode == 0x62u || opcode == 0x63u) {
        event->ticks = opcode == 0x62u ? 735u : 882u;
    } else if (opcode >= 0x70u && opcode <= 0x7Fu) {
        event->ticks = (opcode & 15u) + 1u;
    } else if (opcode == 0x67u) {
        if (!read_vgm(stream, bytes, sizeof bytes) || bytes[0] != 0x66u) { return bad_read(stream); }
        const uint32_t raw_size = le32(bytes + 2);
        const uint32_t block_size = raw_size & 0x7FFFFFFFu;
        if (block_size > stream->end - stream->position) { return MUSIC_INVALID; }
        stream->position += block_size;
        if (bytes[1] == 0x81u && raw_size == block_size) {
            event->kind = VGM_ADPCM_DATA;
            event->block_size = block_size;
        }
        event->ticks = 0;
    } else {
        return MUSIC_UNSUPPORTED;
    }
    return MUSIC_OK;
}

static music_result_t parse_s98_header(vgm_stream_t *stream)
{
    uint8_t header[0x20];
    if (!read_vgm(stream, header, sizeof header)) { return bad_read(stream); }
    const uint8_t version = header[3];
    if (memcmp(header, "S98", 3) != 0 || (version != '0' && version != '1' && version != '3') ||
        le32(header + 0x0C) != 0u) {
        return MUSIC_UNSUPPORTED;
    }
    const uint32_t tag = le32(header + 0x10), start = le32(header + 0x14);
    if (start < sizeof header || start >= stream->size || tag > stream->size) { return MUSIC_INVALID; }
    if (tag >= start && tag != 0u) { stream->end = tag; }
    if (start >= stream->end) { return MUSIC_INVALID; }

    /* Older logs and S983 files without a table use the PC-98 OPNA clock. */
    stream->chip = VGM_YM2608;
    stream->clock = 7987200u;
    const uint32_t devices = version == '3' ? le32(header + 0x1C) : 0u;
    if (devices > (start - sizeof header) / 16u) { return MUSIC_INVALID; }
    if (devices > 1u) { return MUSIC_UNSUPPORTED; }
    if (devices) {
        uint8_t device[16];
        if (!read_vgm(stream, device, sizeof device)) { return bad_read(stream); }
        switch (le32(device)) {
        case 2: stream->chip = VGM_YM2203; break;
        case 4: stream->chip = VGM_YM2608; break;
        case 7: stream->chip = VGM_YM3526; break;
        case 8: stream->chip = VGM_YM3812; break;
        case 9: stream->chip = VGM_YMF262; break;
        default: return MUSIC_UNSUPPORTED;
        }
        stream->clock = le32(device + 4);
        if (!stream->clock || stream->clock > VGM_CLOCK_MASK) { return MUSIC_INVALID; }
    }
    const uint32_t numerator = version != '0' ? le32(header + 4) : 0u;
    const uint32_t denominator = version == '3' ? le32(header + 8) : 0u;
    const uint64_t unit = (uint64_t)(numerator ? numerator : 10u) * VGM_TIMEBASE;
    stream->s98_divisor = denominator ? denominator : 1000u;
    const uint64_t whole = unit / stream->s98_divisor;
    if (whole > UINT32_MAX) { return MUSIC_UNSUPPORTED; }
    stream->s98_whole = (uint32_t)whole;
    stream->s98_fraction = (uint32_t)(unit % stream->s98_divisor);
    stream->position = start;
    return MUSIC_OK;
}

static music_result_t read_s98_event(vgm_stream_t *stream, vgm_event_t *event)
{
    uint8_t opcode;
    if (!read_vgm(stream, &opcode, 1)) { return bad_read(stream); }
    if (opcode <= 1u) {
        uint8_t bytes[2];
        if (!read_vgm(stream, bytes, sizeof bytes)) { return bad_read(stream); }
        event->kind = VGM_WRITE;
        event->chip = stream->chip;
        event->address = (uint16_t)((opcode << 8) | bytes[0]);
        event->value = bytes[1];
        return MUSIC_OK;
    }
    if (opcode == 0xFDu) {
        event->kind = VGM_END;
        return MUSIC_OK;
    }
    uint32_t syncs = 1u;
    if (opcode == 0xFEu) {
        uint8_t byte;
        syncs = 0;
        for (unsigned shift = 0; ; shift += 7u) {
            if (!read_vgm(stream, &byte, 1)) { return bad_read(stream); }
            if (shift == 28u && byte > 15u) { return MUSIC_INVALID; }
            syncs |= (uint32_t)(byte & 127u) << shift;
            if (!(byte & 128u)) { break; }
        }
        if (syncs > UINT32_MAX - 2u) { return MUSIC_INVALID; }
        syncs += 2u;
    } else if (opcode != 0xFFu) {
        return MUSIC_INVALID;
    }
    /* Carry the fractional part across waits so tempo does not drift. */
    const uint64_t fraction = (uint64_t)syncs * stream->s98_fraction + stream->s98_remainder;
    const uint64_t ticks = (uint64_t)syncs * stream->s98_whole + fraction / stream->s98_divisor;
    if (ticks > UINT32_MAX) { return MUSIC_UNSUPPORTED; }
    stream->s98_remainder = (uint32_t)(fraction % stream->s98_divisor);
    event->kind = VGM_WAIT;
    event->ticks = (uint32_t)ticks;
    return MUSIC_OK;
}

static music_result_t read_event(vgm_stream_t *stream, vgm_event_t *event)
{
    return stream->s98 ? read_s98_event(stream, event) : read_vgm_event(stream, event);
}

static music_result_t find_adpcm(vgm_stream_t *vgm, bool *found)
{
    if (vgm->chip != VGM_YM2608) { return MUSIC_OK; }
    const uint32_t start = vgm->position;
    music_result_t result;
    for (;;) {
        vgm_event_t event;
        result = read_event(vgm, &event);
        if (result != MUSIC_OK || event.kind == VGM_END) { break; }
        if (event.kind == VGM_WRITE && event.chip == VGM_YM2608 &&
            event.address == 0x100u && (event.value & 0x81u) == 0x80u) {
            *found = true;
            break;
        }
    }
    vgm->position = start;
    vgm->s98_remainder = 0;
    return result;
}

static music_result_t load_adpcm_block(vgm_adpcm_t *adpcm, uint32_t size)
{
    uint8_t data[256];
    vgm_stream_t *source = &adpcm->source;
    if (size < 8u) { return MUSIC_INVALID; }
    source->position -= size;
    if (!read_vgm(source, data, 8u)) { return bad_read(source); }
    const uint32_t capacity = le32(data);
    uint32_t offset = le32(data + 4);
    size -= 8u;
    if (capacity > OPNA_ADPCM_RAM_BYTES) { return MUSIC_UNSUPPORTED; }
    if (offset > capacity || size > capacity - offset) { return MUSIC_INVALID; }
    while (size) {
        const unsigned bytes = size < sizeof data ? size : sizeof data;
        if (!read_vgm(source, data, bytes)) { return bad_read(source); }
        const music_result_t result = opna_adpcm_load(adpcm->decoder, offset, data, bytes);
        if (result != MUSIC_OK) { return result; }
        offset += bytes;
        size -= bytes;
    }
    return MUSIC_OK;
}

static music_result_t advance_adpcm(vgm_adpcm_t *adpcm)
{
    vgm_event_t event;
    const music_result_t parsed = read_event(&adpcm->source, &event);
    if (parsed != MUSIC_OK) { return parsed; }
    switch (event.kind) {
    case VGM_WRITE:
        if (event.chip != VGM_YM2608) { return MUSIC_UNSUPPORTED; }
        return opna_adpcm_write(adpcm->decoder, event.address, event.value);
    case VGM_ADPCM_DATA:
        return load_adpcm_block(adpcm, event.block_size);
    case VGM_WAIT:
        if (adpcm->ticks + event.ticks > UINT64_MAX / 1000000u) { return MUSIC_INVALID; }
        adpcm->ticks += event.ticks;
        adpcm->next_frame = (adpcm->ticks * adpcm->output_rate + 2u * VGM_TIMEBASE - 1u) / (2u * VGM_TIMEBASE);
        break;
    case VGM_END:
        adpcm->ended = true;
        break;
    }
    return MUSIC_OK;
}

static music_result_t upload_adpcm(vgm_adpcm_t *adpcm)
{
    for (unsigned i = 0; i < OPNA_ADPCM_BLOCK_FRAMES;) {
        if (adpcm->ended) {
            memset(adpcm->pcm[0] + i, 0, (OPNA_ADPCM_BLOCK_FRAMES - i) * sizeof(int16_t));
            memset(adpcm->pcm[1] + i, 0, (OPNA_ADPCM_BLOCK_FRAMES - i) * sizeof(int16_t));
            break;
        }
        if (adpcm->rendered == adpcm->next_frame) {
            const music_result_t result = advance_adpcm(adpcm);
            if (result != MUSIC_OK) { return result; }
            continue;
        }
        const uint64_t available = adpcm->next_frame - adpcm->rendered;
        const unsigned frames = available < OPNA_ADPCM_BLOCK_FRAMES - i ?
                                (unsigned)available : OPNA_ADPCM_BLOCK_FRAMES - i;
        opna_adpcm_render(adpcm->decoder, adpcm->pcm[0] + i, adpcm->pcm[1] + i, frames);
        i += frames;
        adpcm->rendered += frames;
    }
    const uint16_t offset = (uint16_t)(adpcm->loaded % OPNA_ADPCM_RING_FRAMES) * sizeof(int16_t);
    for (unsigned ch = 0; ch < 2; ++ch) {
        const uint16_t base = OPNA_ADPCM_PCM_BASE + ch * OPNA_ADPCM_RING_FRAMES * sizeof(int16_t);
        if (ymu_pcm_upload(base + offset, adpcm->pcm[ch], OPNA_ADPCM_BLOCK_FRAMES) != YMU_OK) {
            return MUSIC_CHIP_ERROR;
        }
    }
    adpcm->loaded += OPNA_ADPCM_BLOCK_FRAMES;
    return MUSIC_OK;
}

static music_result_t prepare_adpcm(vgm_adpcm_t *adpcm, uint32_t rate)
{
    adpcm->output_rate = rate;
    adpcm->decoder = opna_adpcm_create(adpcm->source.clock, rate);
    if (!adpcm->decoder) { return MUSIC_NO_MEMORY; }
    for (unsigned ch = 0; ch < 2; ++ch) {
        const uint16_t desc = OPNA_ADPCM_DESC_BASE + ch * 16u;
        const uint16_t base = OPNA_ADPCM_PCM_BASE + ch * OPNA_ADPCM_RING_FRAMES * sizeof(int16_t);
        if (ymu_pcm_write_descriptor(desc, base, OPNA_ADPCM_RING_FRAMES, ch * 31u, true) != YMU_OK) {
            return MUSIC_CHIP_ERROR;
        }
    }
    while (adpcm->loaded < OPNA_ADPCM_RING_FRAMES) {
        const music_result_t result = upload_adpcm(adpcm);
        if (result != MUSIC_OK) { return result; }
    }
    return MUSIC_OK;
}

static bool wait_adpcm_time(vgm_adpcm_t *adpcm, music_player_t *player, uint64_t ticks)
{
    const uint64_t elapsed = ticks * 1000000u / VGM_TIMEBASE;
    const int64_t due = (int64_t)elapsed + adpcm->wall_adjust;
    if (due > (int64_t)adpcm->wall_deadline) { adpcm->wall_deadline = (uint64_t)due; }
    if (!player->wait(player->context, adpcm->wall_deadline)) { return false; }
    player->elapsed_us = elapsed;
    return true;
}

static music_result_t refill_adpcm(vgm_adpcm_t *adpcm)
{
    const rt_tick_t now = rt_tick_get();
    const rt_tick_t ring_ticks = 2u * OPNA_ADPCM_RING_FRAMES * RT_TICK_PER_SECOND / adpcm->output_rate;
    if (now - adpcm->last_poll > ring_ticks) { return MUSIC_UNDERRUN; }
    adpcm->last_poll = now;
    const uint64_t previous = adpcm->played[0] + adpcm->played[1];
    for (unsigned ch = 0; ch < 2; ++ch) {
        const uint8_t pg = ymu_ireg_read(YMU_IMD_STREAM_PG0 + ch) & 0x3Fu;
        const unsigned offset = (unsigned)(pg * PCM_PG_STEP - adpcm->played[ch]);
        adpcm->played[ch] += offset & (OPNA_ADPCM_RING_FRAMES - 1u);
    }
    const uint64_t left = adpcm->played[0], right = adpcm->played[1];
    const uint64_t slow = left < right ? left : right, fast = left > right ? left : right;
    if (left + right != previous) { adpcm->last_motion = now; }
    else if (now - adpcm->last_motion > 2u * ring_ticks) { return MUSIC_CHIP_ERROR; }
    if (fast + PCM_PG_STEP >= adpcm->loaded) { return MUSIC_UNDERRUN; }

    /* Follow the MA-5 sample clock so long tracks keep register writes aligned
       with PCM. Average both coarse playheads and apply corrections gradually. */
    const int64_t expected = (int64_t)(adpcm->next_poll * adpcm->output_rate / (2u * VGM_TIMEBASE));
    const int64_t measured = (int64_t)((left + right + PCM_PG_STEP) / 2u);
    const int64_t error = expected - measured;
    adpcm->wall_adjust += error < -32 ? -320 : error > 32 ? 320 : error * 10;
    while (slow + OPNA_ADPCM_RING_FRAMES >= adpcm->loaded + OPNA_ADPCM_BLOCK_FRAMES) {
        const music_result_t result = upload_adpcm(adpcm);
        if (result != MUSIC_OK) { return result; }
    }
    return MUSIC_OK;
}

static music_result_t wait_adpcm(vgm_adpcm_t *adpcm, music_player_t *player, uint64_t ticks)
{
    while (adpcm->next_poll < ticks) {
        if (!wait_adpcm_time(adpcm, player, adpcm->next_poll)) { return MUSIC_STOPPED; }
        const music_result_t result = refill_adpcm(adpcm);
        if (result != MUSIC_OK) { return result; }
        adpcm->next_poll += ADPCM_POLL_TICKS;
    }
    return wait_adpcm_time(adpcm, player, ticks) ? MUSIC_OK : MUSIC_STOPPED;
}

static music_result_t start_output(vgm_adpcm_t *adpcm, music_player_t *player)
{
    music_output_enable(player);
    if (!adpcm) { return MUSIC_OK; }
    const music_result_t result = wait_adpcm(adpcm, player, 0);
    if (result != MUSIC_OK) { return result; }
    for (unsigned ch = 0; ch < 2; ++ch) {
        const uint8_t mixer = OPNA_ADPCM_MIXER_CHANNEL + ch;
        ymu_set_channel_panpot(mixer, ch ? 0x7Cu : 0u);
        ymu_pcm_start_pitch(ch, mixer, OPNA_ADPCM_DESC_BASE + ch * 16u, 0x7Cu, 0x1000u);
    }
    adpcm->last_poll = adpcm->last_motion = rt_tick_get();
    return MUSIC_OK;
}

static music_result_t play_fm(vgm_stream_t *vgm, vgm_adpcm_t *adpcm, music_player_t *player)
{
    const uint32_t errors = ymu_err_count;
    if (ymu_init(YMU765_OPL2_RATE_HZ) != YMU_OK) { return MUSIC_CHIP_ERROR; }
    const uint32_t rate = ymu_sample_rate_hz();
    player->sample_rate_hz = rate;
    const bool opn = vgm->chip == VGM_YM2203 || vgm->chip == VGM_YM2608;
    const bool two_banks = vgm->chip == VGM_YMF262 || vgm->dual_opl2 || vgm->chip == VGM_YM2608;
    ymu_status_t init;
    if (opn) {
        init = opnma5_init(vgm->clock, vgm->chip == VGM_YM2608, adpcm != NULL);
        if (init == YMU_OK && vgm->defeated_fm6 && vgm->chip == VGM_YM2608 &&
            vgm->clock == 7987200u && vgm->declared_ticks == 5107274u && !adpcm) {
            opnma5_enable_defeated_fm6();
        }
    } else if (vgm->dual_opl2) {
        init = opl3ma5_init_dual_opl2(vgm->clock, vgm->split_opl2);
    } else if (two_banks) {
        init = opl3ma5_init(vgm->clock);
    } else {
        /* The shared FM translator expects a clock in its 48 kHz reference domain. */
        const uint32_t clock = (uint32_t)(((uint64_t)vgm->clock * YMU765_SCORE_RATE_HZ + rate / 2u) / rate);
        init = opl2ma5_init(clock);
    }
    if (init != YMU_OK) { music_output_disable(player); return MUSIC_CHIP_ERROR; }
    if (vgm->s98 || adpcm) { music_output_disable(player); }
    if (vgm->s98 && vgm->chip == VGM_YM2608) { opnma5_write(0x29u, 0x80u, 0); }
    if (adpcm) {
        const music_result_t setup = prepare_adpcm(adpcm, rate);
        if (setup != MUSIC_OK) { return setup; }
    }
    /* S98 logs often upload the entire sample bank at time zero. Process
       those writes on both cursors before starting the live PCM ring. */
    bool started = !vgm->s98;
    music_result_t result = started ? start_output(adpcm, player) : MUSIC_OK;
    uint64_t ticks = 0;
    bool pending = false, ended = false;
    while (result == MUSIC_OK) {
        if (started && !adpcm && !music_wait(player, ticks * 1000000u / VGM_TIMEBASE)) {
            result = MUSIC_STOPPED;
            break;
        }
        vgm_event_t event;
        if (vgm->legacy_eof && vgm->position == vgm->end && ticks == vgm->declared_ticks) {
            event.kind = VGM_END;
        } else {
            result = read_event(vgm, &event);
        }
        if (result != MUSIC_OK) { break; }
        if (event.kind == VGM_WRITE) {
            if (event.chip != vgm->chip || (!two_banks && event.address > 0xFFu) ||
                (vgm->dual_opl2 && event.address == 0x1BDu && (event.value & 0x20u))) {
                result = MUSIC_UNSUPPORTED;
                break;
            }
            /* YM3526 uses the OPL2 path with waveform selection disabled. */
            const uint8_t value = vgm->chip == VGM_YM3526 && event.address == 1u ?
                                  event.value & (uint8_t)~0x20u : event.value;
            if (opn) {
                opnma5_write(event.address, value, ticks);
            } else {
                const ymu_status_t rc = two_banks ? opl3ma5_write(event.address, value)
                                                 : opl2ma5_write((uint8_t)event.address, value);
                if (rc != YMU_OK) { result = MUSIC_CHIP_ERROR; break; }
            }
            ++player->events;
            pending = true;
            continue;
        }
        if (event.kind == VGM_ADPCM_DATA || (event.kind == VGM_WAIT && event.ticks == 0)) { continue; }
        const ymu_status_t commit = opn ? opnma5_flush(ticks, event.kind == VGM_WAIT ? event.ticks : 0u) :
                                    !pending ? YMU_OK : two_banks ? opl3ma5_flush() : opl2ma5_flush();
        if (commit != YMU_OK) {
            result = MUSIC_CHIP_ERROR;
            break;
        }
        pending = false;
        if (event.kind == VGM_END) {
            result = player->events ? MUSIC_OK : MUSIC_INVALID;
            ended = true;
            break;
        }
        if (ticks + event.ticks > UINT64_MAX / 1000000u) { result = MUSIC_INVALID; break; }
        if (!started) {
            result = start_output(adpcm, player);
            if (result != MUSIC_OK) { break; }
            started = true;
        }
        ticks += event.ticks;
        if (adpcm) { result = wait_adpcm(adpcm, player, ticks); }
    }
    if (opn) { opnma5_stop(); }
    else if (two_banks) { opl3ma5_stop(); }
    else { opl2ma5_stop(); }
    music_output_disable(player);
    if (adpcm) {
        for (unsigned ch = 0; ch < 2; ++ch) {
            ymu_pcm_stop_channel(ch, OPNA_ADPCM_MIXER_CHANNEL + ch);
        }
    }
    if (result != MUSIC_OK) { return result; }
    if (ymu_err_count != errors) { return MUSIC_CHIP_ERROR; }
    return ended ? MUSIC_OK : MUSIC_STOPPED;
}

static music_result_t play_register_log(const uint8_t *data, int fd, uint32_t size, music_player_t *player,
                                        bool defeated_fm6, bool s98)
{
    vgm_stream_t *stream = rt_calloc(1, sizeof *stream);
    if (!stream) { return MUSIC_NO_MEMORY; }
    stream->data = data;
    stream->fd = fd;
    stream->size = size;
    stream->end = size;
    stream->defeated_fm6 = defeated_fm6;
    stream->s98 = s98;
    music_result_t result = s98 ? parse_s98_header(stream) : parse_vgm_header(stream);
    bool uses_adpcm = false;
    if (result == MUSIC_OK) { result = find_adpcm(stream, &uses_adpcm); }
    vgm_adpcm_t *adpcm = NULL;
    if (result == MUSIC_OK && uses_adpcm) {
        adpcm = rt_calloc(1, sizeof *adpcm);
        if (adpcm) { adpcm->source = *stream; }
        else { result = MUSIC_NO_MEMORY; }
    }
    if (result == MUSIC_OK) { result = play_fm(stream, adpcm, player); }
    if (adpcm) {
        if (adpcm->decoder) { opna_adpcm_destroy(adpcm->decoder); }
        rt_free(adpcm);
    }
    rt_free(stream);
    return result;
}

music_result_t music_play_vgm(const uint8_t *data, size_t size, music_player_t *player)
{
    return size <= INT32_MAX ? play_register_log(data, -1, (uint32_t)size, player, false, false) : MUSIC_INVALID;
}

music_result_t music_play_vgm_file(int fd, uint32_t size, music_player_t *player)
{
    return size <= INT32_MAX ? play_register_log(NULL, fd, size, player, false, false) : MUSIC_INVALID;
}

music_result_t music_play_defeated_vgm_file(int fd, uint32_t size, music_player_t *player)
{
    return size == 316454u ? play_register_log(NULL, fd, size, player, true, false) : music_play_vgm_file(fd, size, player);
}

music_result_t music_play_s98(const uint8_t *data, size_t size, music_player_t *player)
{
    return size <= INT32_MAX ? play_register_log(data, -1, (uint32_t)size, player, false, true) : MUSIC_INVALID;
}

music_result_t music_play_s98_file(int fd, uint32_t size, music_player_t *player)
{
    return size <= INT32_MAX ? play_register_log(NULL, fd, size, player, false, true) : MUSIC_INVALID;
}
