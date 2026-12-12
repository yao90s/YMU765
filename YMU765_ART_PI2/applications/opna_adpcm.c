#include "opna_adpcm.h"
#include <rtthread.h>
#include <string.h>

enum {
    PAGE_BYTES = 4096, YM2608_CHANNELS = 24,
    START = 0x80, RECORD = 0x40, EXTERNAL = 0x20, REPEAT = 0x10, RESET = 0x01,
    STEP_MIN = 127, STEP_MAX = 24576
};

struct opna_adpcm {
    uint8_t *pages[OPNA_ADPCM_RAM_BYTES / PAGE_BYTES];
    uint8_t regs[14], prescale;
    uint32_t clock, output_rate, clock_phase, clock_period;
    uint32_t nibble, fraction, step, upload_address;
    int32_t accumulator, previous, sample;
    bool active, latch, upload_complete;
};

opna_adpcm_t *opna_adpcm_create(uint32_t clock, uint32_t output_rate)
{
    opna_adpcm_t *adpcm = rt_calloc(1, sizeof *adpcm);
    if (adpcm) {
        adpcm->clock = clock;
        adpcm->output_rate = output_rate;
        adpcm->prescale = 6u;
        /* The MA-5 stream runs at half its DAC rate. */
        adpcm->clock_period = output_rate / 2u * YM2608_CHANNELS * adpcm->prescale;
        adpcm->regs[0x0C] = adpcm->regs[0x0D] = 0xFFu;
    }
    return adpcm;
}

void opna_adpcm_destroy(opna_adpcm_t *adpcm)
{
    for (unsigned i = 0; i < sizeof adpcm->pages / sizeof adpcm->pages[0]; ++i) {
        rt_free(adpcm->pages[i]);
    }
    rt_free(adpcm);
}

music_result_t opna_adpcm_load(opna_adpcm_t *adpcm, uint32_t offset, const uint8_t *data, unsigned size)
{
    if (offset > OPNA_ADPCM_RAM_BYTES || size > OPNA_ADPCM_RAM_BYTES - offset) { return MUSIC_INVALID; }
    while (size) {
        const unsigned at = offset % PAGE_BYTES;
        const unsigned bytes = size < PAGE_BYTES - at ? size : PAGE_BYTES - at;
        uint8_t **page = &adpcm->pages[offset / PAGE_BYTES];
        if (!*page) {
            *page = rt_calloc(1, PAGE_BYTES);
            if (!*page) { return MUSIC_NO_MEMORY; }
        }
        memcpy(*page + at, data, bytes);
        offset += bytes;
        data += bytes;
        size -= bytes;
    }
    return MUSIC_OK;
}

static unsigned word(const opna_adpcm_t *adpcm, unsigned reg)
{
    return adpcm->regs[reg] | ((unsigned)adpcm->regs[reg + 1u] << 8);
}

static unsigned address_shift(const opna_adpcm_t *adpcm)
{
    /* ROM and x8 DRAM use 32-byte units. x1 DRAM uses 4-byte units. */
    return (adpcm->regs[1] & 3u) ? 5u : 2u;
}

static void restart(opna_adpcm_t *adpcm)
{
    adpcm->nibble = word(adpcm, 2) << (address_shift(adpcm) + 1u);
    adpcm->accumulator = 0;
    adpcm->step = STEP_MIN;
}

static music_result_t write_sample_ram(opna_adpcm_t *adpcm, uint8_t value)
{
    if (adpcm->upload_complete || (adpcm->regs[1] & 1u)) { return MUSIC_OK; }
    const unsigned shift = address_shift(adpcm);
    /* Start, end and limit may be programmed after entering write mode. */
    if (adpcm->upload_address == UINT32_MAX) {
        adpcm->upload_address = word(adpcm, 2) << shift;
    }
    const uint32_t offset = adpcm->upload_address & (OPNA_ADPCM_RAM_BYTES - 1u);
    const music_result_t result = opna_adpcm_load(adpcm, offset, &value, 1);
    if (result != MUSIC_OK) { return result; }
    ++adpcm->upload_address;
    if (adpcm->upload_address == (word(adpcm, 4) + 1u) << shift) {
        adpcm->upload_address = UINT32_MAX;
        adpcm->upload_complete = (adpcm->regs[0] & REPEAT) != 0;
    } else if (adpcm->upload_address == (word(adpcm, 0x0C) + 1u) << shift) {
        adpcm->upload_address = 0;
    }
    return MUSIC_OK;
}

music_result_t opna_adpcm_write(opna_adpcm_t *adpcm, uint16_t address, uint8_t value)
{
    if (address >= 0x2Du && address <= 0x2Fu) {
        if (address != 0x2Eu || adpcm->prescale == 6u) {
            const unsigned prescale = address == 0x2Du ? 6u : address == 0x2Eu ? 3u : 2u;
            const uint32_t period = adpcm->output_rate / 2u * YM2608_CHANNELS * prescale;
            adpcm->clock_phase = (uint32_t)((uint64_t)adpcm->clock_phase * period / adpcm->clock_period);
            adpcm->clock_period = period;
            adpcm->prescale = (uint8_t)prescale;
        }
        return MUSIC_OK;
    }
    if (address < 0x100u || address >= 0x100u + sizeof adpcm->regs) { return MUSIC_OK; }
    const unsigned reg = address - 0x100u;
    adpcm->regs[reg] = value;
    if (reg == 0u) {
        adpcm->active = (value & (START | RESET)) == START;
        if (adpcm->active && (value & (EXTERNAL | RECORD)) != EXTERNAL) { return MUSIC_UNSUPPORTED; }
        adpcm->fraction = 0;
        adpcm->previous = adpcm->sample = 0;
        adpcm->latch = adpcm->active;
        adpcm->upload_address = UINT32_MAX;
        adpcm->upload_complete = false;
    } else if (reg == 8u && (adpcm->regs[0] & (START | RECORD | EXTERNAL | RESET)) == (RECORD | EXTERNAL)) {
        return write_sample_ram(adpcm, value);
    }
    return MUSIC_OK;
}

static int32_t clamp(int32_t value, int32_t low, int32_t high)
{
    return value < low ? low : value > high ? high : value;
}

static void decode_nibble(opna_adpcm_t *adpcm)
{
    static const uint8_t scale[] = {57, 57, 57, 57, 77, 102, 128, 153};
    const unsigned nibble = adpcm->nibble++;
    const unsigned address = (nibble >> 1) & (OPNA_ADPCM_RAM_BYTES - 1u);
    const uint8_t *page = adpcm->pages[address / PAGE_BYTES];
    const unsigned byte = page ? page[address % PAGE_BYTES] : 0u;
    const unsigned code = ((nibble & 1u) ? byte : byte >> 4) & 15u;
    const int32_t delta = (int32_t)((2u * (code & 7u) + 1u) * adpcm->step / 8u);
    adpcm->accumulator = clamp(adpcm->accumulator + ((code & 8u) ? -delta : delta), -32768, 32767);
    adpcm->step = (uint32_t)clamp((int32_t)(adpcm->step * scale[code & 7u] / 64u), STEP_MIN, STEP_MAX);
    adpcm->previous = adpcm->sample;
    adpcm->sample = adpcm->accumulator;

    const unsigned shift = address_shift(adpcm) + 1u;
    const unsigned end = (word(adpcm, 4) + 1u) << shift;
    const unsigned limit = (word(adpcm, 0x0C) + 1u) << shift;
    /* The YM2608 stops with the last three nibbles still in its input buffer. */
    if (adpcm->nibble == end - 3u) {
        if (adpcm->regs[0] & REPEAT) { restart(adpcm); }
        else { adpcm->active = false; }
    } else if (adpcm->nibble == limit) {
        adpcm->nibble = 0;
    }
}

void opna_adpcm_render(opna_adpcm_t *adpcm, int16_t *left, int16_t *right, unsigned frames)
{
    const unsigned delta = word(adpcm, 9);
    const unsigned pan = adpcm->regs[1];
    const int32_t level = adpcm->regs[0x0B];
    for (unsigned i = 0; i < frames; ++i) {
        adpcm->clock_phase += adpcm->clock;
        while (adpcm->clock_phase >= adpcm->clock_period) {
            adpcm->clock_phase -= adpcm->clock_period;
            if (!adpcm->active) { continue; }
            if (adpcm->latch) {
                restart(adpcm);
                adpcm->latch = false;
            }
            adpcm->fraction += delta;
            if (adpcm->fraction >= 65536u) {
                adpcm->fraction -= 65536u;
                decode_nibble(adpcm);
            }
        }
        /* Interpolate at the OPNA clock, then apply its linear level and
           the 6/5 playback gain. The native output shift leaves headroom. */
        const int32_t interpolated = (adpcm->previous * (int32_t)(65536u - adpcm->fraction) +
                                      adpcm->sample * (int32_t)adpcm->fraction) >> 16;
        const int16_t sample = adpcm->active ? (int16_t)(interpolated * level * 6 / (512 * 5)) : 0;
        left[i] = pan & 0x80u ? sample : 0;
        right[i] = pan & 0x40u ? sample : 0;
    }
}
