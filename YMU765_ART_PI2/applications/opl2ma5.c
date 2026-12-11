/* OPL2 register translation adapted from YMU762/ymu762_min/opl2ma3.c. */
#include "opl2ma5.h"
#include <string.h>

#ifndef YMU765_OPL2_ADAPTIVE_CY
#define YMU765_OPL2_ADAPTIVE_CY 0
#endif

enum {
    OPL_CHANNELS = 9,
    DRUM_CHANNEL = 9,
    RHYTHM = 0x20,
    KEY_ON = 0x20,
    HH = 0, TC = 1, TOM = 2, SD = 3, BD = 4,
    HH_WT_SLOT = 0, TC_WT_SLOT = 1, SD_WT_SLOT = 2,
    FM_RAM = 0x4400, DRUM_FM_RAM = 0x4520, PATCH_STRIDE = 32,
    OPL_VOLUME = 0x48
};

#if YMU765_OPL2_PCM_DRUMS
#include "opl2_reference_drums.h"

#if YMU765_OPL2_ADAPTIVE_CY
#include "opl2_cy_loop.h"

/* Pack four word-aligned 13-byte descriptors after the OPL3 FM patches.
 * Keep all waveforms within the MA-5's 8 KiB RAM window.
 */
enum {
    CY_DESC = 0x4580, HH_DESC = 0x458E, SD_DESC = 0x459C, CY_LOW_RATIO_DESC = 0x45AA,
    HH_PCM = 0x45B8,
    CY_LOW_RATIO_SEED_STEP = 10976  /* FNUM 343, block 4, MULTI 1, doubled units. */
};
#else
enum {
    CY_DESC = 0x45E0, HH_DESC = 0x4600, SD_DESC = 0x4610,
    HH_PCM = 0x4620
};
#endif
enum {
    CY_PCM = 0x4000, SD_PCM = HH_PCM + sizeof opl2_hh_pcm,
    SD_PCM_END = SD_PCM + sizeof opl2_sd_pcm,
    SD_GUARD_BYTES = 2,
    CY_PCM_PITCH = 0x1000, HH_PCM_PITCH = 0x1000, SD_PCM_PITCH = 0x0C00,
    CY_REFERENCE_TL = 31, HH_REFERENCE_TL = 22, SD_REFERENCE_TL = 18,
    PCM_REFERENCE_VOLUME = 0x5C
};
#endif

static struct {
    uint8_t regs[256];
    uint16_t playing;
    uint16_t dirty;
    uint16_t pitch[OPL_CHANNELS];
    uint8_t drums;
    uint32_t clock_hz;
#if YMU765_OPL2_PCM_DRUMS && YMU765_OPL2_ADAPTIVE_CY
    uint8_t cy_envelope[3];
    bool cy_envelope_valid, cy_has_companion_phase;
#endif
} opl;

static uint8_t operator_offset(unsigned ch, bool carrier)
{
    return (uint8_t)((ch / 3u) * 8u + ch % 3u + (carrier ? 3u : 0u));
}

static void dirty_operator(uint8_t address)
{
    unsigned offset = address & 0x1Fu;
    unsigned bank = offset / 8u;
    unsigned index = offset % 8u;
    if (bank < 3u && index < 6u) {
        opl.dirty |= (uint16_t)(1u << (bank * 3u + index % 3u));
    }
}

static uint16_t fm_pitch(unsigned ch)
{
    uint8_t high = opl.regs[0xB0u + ch];
    uint16_t fnum = (uint16_t)(((high & 3u) << 8) | opl.regs[0xA0u + ch]);
    unsigned block = (high >> 2) & 7u;
    const uint32_t divider = 72u * 48000u;
    uint32_t scaled = (uint32_t)(((uint64_t)fnum * opl.clock_hz + divider / 2u) / divider);
    while (scaled > 1023u && block < 7u) {
        scaled = (scaled + 1u) >> 1;
        block++;
    }
    if (scaled > 1023u) { scaled = 1023u; }
    return (uint16_t)((block << 10) | scaled);
}

static void build_operator(uint8_t *dst, unsigned offset, uint8_t feedback)
{
    uint8_t control = opl.regs[0x20u + offset];
    uint8_t level = opl.regs[0x40u + offset];
    uint8_t attack_decay = opl.regs[0x60u + offset];
    uint8_t sustain_release = opl.regs[0x80u + offset];
    uint8_t release = sustain_release & 15u;
    uint8_t sustain_rate = (control & 0x20u) ? 0u : release;
    uint8_t waveform = (opl.regs[1] & 0x20u) ? opl.regs[0xE0u + offset] & 3u : 0u;
    dst[0] = (uint8_t)((sustain_rate << 4) | 2u | ((control >> 4) & 1u));
    dst[1] = (uint8_t)((release << 4) | (attack_decay & 15u));
    dst[2] = (uint8_t)((attack_decay & 0xF0u) | (sustain_release >> 4));
    dst[3] = (uint8_t)(((level & 0x3Fu) << 2) | (level >> 6));
    dst[4] = (uint8_t)(((control & 0x80u) ? 0x10u : 0u) | ((control >> 6) & 1u));
    dst[5] = (uint8_t)((control & 15u) << 4);
    dst[6] = (uint8_t)((waveform << 3) | feedback);
}

static ymu_status_t write_fm_patch(uint16_t address, unsigned ch, bool tom, bool bass)
{
    /* Op3/Op4 disabled, and the unused carrier on TOM stays silent. */
    uint8_t patch[30] = {0};
    uint8_t connection = opl.regs[0xC0u + ch];
    uint8_t feedback = (connection >> 1) & 7u;
    patch[0] = 0x79u;
    patch[1] = tom ? 1u : connection & 1u;
    patch[12] = patch[19] = patch[26] = 0xFCu;
    if (!(bass && (connection & 1u))) {
        build_operator(&patch[2], operator_offset(ch, false), tom ? 0u : feedback);
    } else {
        patch[5] = 0xFCu; /* Additive OPL2 bass drum outputs only the carrier. */
    }
    if (!tom) { build_operator(&patch[9], operator_offset(ch, true), 0u); }
    if (tom || bass) {
        /* OPL drum key-off uses RR. Keep EAM/EVB from the source operators. */
        patch[2] &= (uint8_t)~0x02u;
        patch[9] &= (uint8_t)~0x02u;
    }
    return ymu_ram_write(address, patch, sizeof patch);
}

static uint16_t melodic_address(unsigned ch)
{
    return (uint16_t)(FM_RAM + ch * PATCH_STRIDE);
}

static ymu_status_t start_melodic(unsigned ch)
{
    uint16_t mask = (uint16_t)(1u << ch);
    if (opl.dirty & mask) {
        ymu_status_t rc = write_fm_patch(melodic_address(ch), ch, false, false);
        if (rc != YMU_OK) { return rc; }
        opl.dirty &= (uint16_t)~mask;
    }
    opl.pitch[ch] = fm_pitch(ch);
    ymu_note_on_pitch((uint8_t)ch, (uint8_t)ch, melodic_address(ch) >> 1, opl.pitch[ch], OPL_VOLUME);
    opl.playing |= mask;
    return YMU_OK;
}

static void stop_melodic(unsigned ch)
{
    uint16_t mask = (uint16_t)(1u << ch);
    if (opl.playing & mask) {
        ymu_note_off((uint8_t)ch, (uint8_t)ch);
        opl.playing &= (uint16_t)~mask;
    }
}

#if YMU765_OPL2_PCM_DRUMS
static ymu_status_t write_and_verify(uint16_t address, const uint8_t *data, uint16_t size)
{
    ymu_status_t rc = ymu_ram_write(address, data, size);
    if (rc != YMU_OK) { return rc; }

    uint8_t check[32];
    for (uint16_t offset = 0u; offset < size; ) {
        uint16_t chunk = (uint16_t)(size - offset);
        if (chunk > sizeof check) { chunk = sizeof check; }
        rc = ymu_ram_read((uint16_t)(address + offset), check, chunk);
        if (rc != YMU_OK) { return rc; }
        if (memcmp(check, data + offset, chunk) != 0) { return YMU_ERR_VERIFY; }
        offset += chunk;
    }
    return YMU_OK;
}

static ymu_status_t write_pcm_descriptor(uint16_t address, uint16_t sample_address,
                                         uint16_t samples, uint16_t loop_start)
{
    bool one_shot = loop_start == samples;
    /* HH/SD keep their recorded decay. The looped CY releases at OPL key-off. */
    uint8_t descriptor[13] = {
        0x80u, 0x03u, one_shot ? 0x08u : 0x40u, one_shot ? 0xF0u : 0x49u,
        0xF0u, 0u, 0u,
        (uint8_t)(sample_address >> 8), (uint8_t)sample_address,
        (uint8_t)(loop_start >> 8), (uint8_t)loop_start,
        (uint8_t)(samples >> 8), (uint8_t)samples
    };
    return write_and_verify(address, descriptor, sizeof descriptor);
}

static ymu_status_t load_reference_drums(void)
{
    static const uint8_t sd_guard[SD_GUARD_BYTES] = {0};
#if YMU765_OPL2_ADAPTIVE_CY
    const unsigned cy_low_ratio_pcm = SD_PCM_END + sizeof sd_guard;
    const unsigned wave_end = cy_low_ratio_pcm + sizeof opl2_cy_low_ratio_pcm;
#else
    const unsigned wave_end = SD_PCM_END + sizeof sd_guard;
#endif
    if (CY_PCM + sizeof opl2_cy_pcm > FM_RAM || wave_end > 0x6000u) {
        return YMU_ERR_PARAM;
    }
    ymu_status_t rc = write_and_verify(CY_PCM, opl2_cy_pcm, sizeof opl2_cy_pcm);
    if (rc != YMU_OK) { return rc; }
    rc = write_and_verify(HH_PCM, opl2_hh_pcm, sizeof opl2_hh_pcm);
    if (rc != YMU_OK) { return rc; }
    rc = write_and_verify(SD_PCM, opl2_sd_pcm, sizeof opl2_sd_pcm);
    if (rc != YMU_OK) { return rc; }
    /* MA-5 reads the byte at the one-shot endpoint. Keep that byte silent
       and the following cymbal waveform word-aligned. */
    rc = write_and_verify(SD_PCM_END, sd_guard, sizeof sd_guard);
    if (rc != YMU_OK) { return rc; }
    rc = write_pcm_descriptor(CY_DESC, CY_PCM, sizeof opl2_cy_pcm, OPL2_CY_LOOP_START);
    if (rc != YMU_OK) { return rc; }
    rc = write_pcm_descriptor(HH_DESC, HH_PCM, sizeof opl2_hh_pcm, sizeof opl2_hh_pcm);
    if (rc != YMU_OK) { return rc; }
    rc = write_pcm_descriptor(SD_DESC, SD_PCM, sizeof opl2_sd_pcm, sizeof opl2_sd_pcm);
#if YMU765_OPL2_ADAPTIVE_CY
    if (rc != YMU_OK) { return rc; }
    rc = write_and_verify(cy_low_ratio_pcm, opl2_cy_low_ratio_pcm, sizeof opl2_cy_low_ratio_pcm);
    if (rc != YMU_OK) { return rc; }
    rc = write_pcm_descriptor(CY_LOW_RATIO_DESC, cy_low_ratio_pcm, sizeof opl2_cy_low_ratio_pcm, 0u);
#endif
    return rc;
}
#endif

#if !YMU765_OPL2_PCM_DRUMS
static uint8_t drum_volume(uint8_t offset)
{
    unsigned tl = opl.regs[0x40u + offset] & 63u;
    /* Keep weak OPL TL accents audible on MA-5 by compressing their range. */
    uint32_t volume = OPL_VOLUME << 16;
    while (tl-- != 0u) { volume = (volume * 245u) >> 8; }
    return (uint8_t)((volume + 0x8000u) >> 16) & 0x7Cu;
}
#endif

#if YMU765_OPL2_PCM_DRUMS
static uint8_t reference_drum_volume(uint8_t offset, int reference_tl, unsigned reference_volume)
{
    int tl = opl.regs[0x40u + offset] & 63u;
    int delta = tl - reference_tl;
    const uint32_t maximum = 0x7Cu << 16;
    uint32_t gain = (uint32_t)reference_volume << 16;
    /* Reference samples already include the seed TL. Apply relative changes once. */
    while (delta > 0) {
        gain = (gain * 235u) >> 8;
        delta--;
    }
    while (delta < 0 && gain < maximum) {
        gain = gain * 256u / 235u;
        delta++;
    }
    if (gain > maximum) { gain = maximum; }
    return (uint8_t)((gain + 0x8000u) >> 16) & 0x7Cu;
}

static uint8_t hi_hat_volume(uint8_t offset)
{
    const unsigned tl = opl.regs[0x40u + offset] & 63u;
    if (tl >= HH_REFERENCE_TL) {
        return reference_drum_volume(offset, HH_REFERENCE_TL, PCM_REFERENCE_VOLUME);
    }

    /* Spread louder hits over the remaining four-unit MA-5 volume steps.
       The reference TL keeps its recorded level, and only TL 0 reaches full gain. */
    const unsigned headroom = 0x7Cu - PCM_REFERENCE_VOLUME;
    const unsigned boost = headroom * (HH_REFERENCE_TL - tl) / HH_REFERENCE_TL;
    return (uint8_t)(PCM_REFERENCE_VOLUME + boost) & 0x7Cu;
}

#if YMU765_OPL2_ADAPTIVE_CY
static uint32_t phase_step(unsigned channel, unsigned op)
{
    static const uint8_t multipliers_x2[16] = {1, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 20, 24, 24, 30, 30};
    const uint8_t high = opl.regs[0xB0u + channel];
    const unsigned fnum = ((high & 3u) << 8) | opl.regs[0xA0u + channel];
    return (fnum << ((high >> 2) & 7u)) * multipliers_x2[opl.regs[0x20u + op] & 15u];
}

static uint16_t low_ratio_cymbal_pitch(uint32_t cy_step)
{
    /* Undo the FM clock calibration. ymu_wt_note_on applies WT's correction. */
    const uint32_t opl2_clock = 3579545u;
    const uint64_t raw_clock = ((uint64_t)opl.clock_hz * ymu_sample_rate_hz() + 24000u) / 48000u;
    const uint64_t scaled_step = (cy_step * raw_clock + opl2_clock / 2u) / opl2_clock;
    uint32_t rate = (uint32_t)((scaled_step * 24000u + CY_LOW_RATIO_SEED_STEP / 2u) / CY_LOW_RATIO_SEED_STEP);
    if (rate < 12000u) { rate = 12000u; }
    if (rate > 48000u) { rate = 48000u; }
    uint32_t mantissa = (rate * 1024u + 6000u) / 12000u;
    unsigned block = 3;
    while (mantissa >= 2048u) {
        mantissa = (mantissa + 1u) >> 1;
        ++block;
    }
    return (uint16_t)((block << 10) | (mantissa - 1024u));
}

static ymu_status_t start_cymbal(unsigned op)
{
    const unsigned hh = phase_step(7u, operator_offset(7u, false));
    const unsigned cy = phase_step(8u, op);
    const unsigned wave = (opl.regs[1] & 0x20u) ? opl.regs[0xE0u + op] & 7u : 0u;
    if (hh) { opl.cy_has_companion_phase = true; }
    const bool low_ratio = hh && 2u * cy >= 3u * hh && 2u * cy <= 5u * hh;
    /* Some logs key CY before setting the companion phase. Use the nearby CY
     * profile for those startup hits, then use the actual pair of phase steps.
     */
    const bool near_seed_at_start = !opl.cy_has_companion_phase &&
                                   4u * cy >= 3u * CY_LOW_RATIO_SEED_STEP &&
                                   4u * cy <= 5u * CY_LOW_RATIO_SEED_STEP;
    /* Near 2:1 the sine and half-sine have the same AC shape at the two CY phases. */
    if (wave <= 1u && (low_ratio || near_seed_at_start)) {
        const uint8_t ad = opl.regs[0x60u + op];
        const uint8_t sl_rr = opl.regs[0x80u + op];
        const uint8_t rr = sl_rr & 15u;
        const uint8_t envelope[] = {
            (opl.regs[0x20u + op] & 0x20u) ? 0u : (uint8_t)(rr << 4),
            (uint8_t)((rr << 4) | (ad & 15u)),
            (uint8_t)((ad & 0xF0u) | (sl_rr >> 4))
        };
        if (!opl.cy_envelope_valid || memcmp(envelope, opl.cy_envelope, sizeof envelope) != 0) {
            const ymu_status_t rc = ymu_ram_write(CY_LOW_RATIO_DESC + 2u, envelope, sizeof envelope);
            if (rc != YMU_OK) { return rc; }
            memcpy(opl.cy_envelope, envelope, sizeof envelope);
            opl.cy_envelope_valid = true;
        }
        ymu_wt_note_on(TC_WT_SLOT, DRUM_CHANNEL, CY_LOW_RATIO_DESC >> 1, low_ratio_cymbal_pitch(cy),
                       reference_drum_volume((uint8_t)op, 16, 0x44u));
    } else {
        ymu_wt_note_on(TC_WT_SLOT, DRUM_CHANNEL, CY_DESC >> 1, CY_PCM_PITCH,
                       reference_drum_volume((uint8_t)op, CY_REFERENCE_TL, OPL2_CY_REFERENCE_VOLUME));
    }
    return YMU_OK;
}
#endif
#endif

static ymu_status_t start_drum(unsigned drum)
{
    if (drum == HH || drum == SD) {
        bool snare = drum == SD;
#if YMU765_OPL2_PCM_DRUMS
        uint16_t address = snare ? SD_DESC : HH_DESC;
        uint16_t pitch = snare ? SD_PCM_PITCH : HH_PCM_PITCH;
        const uint8_t offset = operator_offset(7u, snare);
        const uint8_t volume = snare ? reference_drum_volume(offset, SD_REFERENCE_TL, PCM_REFERENCE_VOLUME)
                                     : hi_hat_volume(offset);
        ymu_wt_note_on(snare ? SD_WT_SLOT : HH_WT_SLOT, DRUM_CHANNEL, address >> 1, pitch, volume);
        return YMU_OK;
#else
        /* MA-3 ROM kit choices, with native WT rates encoded for MA-5. */
        uint16_t voice = ymu_drum_voice(snare ? 38u : 42u);
        uint16_t pitch = snare ? 0x0E54u : 0x0D00u;
        ymu_wt_note_on(snare ? SD_WT_SLOT : HH_WT_SLOT, DRUM_CHANNEL, voice, pitch,
                       drum_volume(operator_offset(7u, snare)));
        return YMU_OK;
#endif
    }
    if (drum == TC) {
        uint8_t offset = operator_offset(8u, true);
#if YMU765_OPL2_PCM_DRUMS
#if YMU765_OPL2_ADAPTIVE_CY
        return start_cymbal(offset);
#else
        ymu_wt_note_on(TC_WT_SLOT, DRUM_CHANNEL, CY_DESC >> 1, CY_PCM_PITCH,
                       reference_drum_volume(offset, CY_REFERENCE_TL, OPL2_CY_REFERENCE_VOLUME));
#endif
#else
        ymu_wt_note_on(TC_WT_SLOT, DRUM_CHANNEL, ymu_drum_voice(51u), 0x0D54u, drum_volume(offset));
#endif
        return YMU_OK;
    }

    bool bass = drum == BD;
    unsigned ch = bass ? 6u : 8u;
    uint16_t address = (uint16_t)(DRUM_FM_RAM + (bass ? 0u : PATCH_STRIDE));
    ymu_status_t rc = write_fm_patch(address, ch, !bass, bass);
    if (rc != YMU_OK) { return rc; }
    uint16_t pitch = fm_pitch(ch);
    ymu_note_on_pitch((uint8_t)(OPL_CHANNELS + drum), DRUM_CHANNEL, address >> 1, pitch, OPL_VOLUME);
    return YMU_OK;
}

static void stop_drum(unsigned drum)
{
    switch (drum) {
    case HH: ymu_wt_note_off(HH_WT_SLOT, DRUM_CHANNEL); break;
    case TC: ymu_wt_note_off(TC_WT_SLOT, DRUM_CHANNEL); break;
    case SD: ymu_wt_note_off(SD_WT_SLOT, DRUM_CHANNEL); break;
    default: ymu_note_off((uint8_t)(OPL_CHANNELS + drum), DRUM_CHANNEL); break;
    }
}

static ymu_status_t write_rhythm(uint8_t before, uint8_t value)
{
    if (!(before & RHYTHM) && (value & RHYTHM)) {
        for (unsigned ch = 6u; ch < OPL_CHANNELS; ch++) { stop_melodic(ch); }
    }

    uint8_t active = (value & RHYTHM) ? value & 0x1Fu : 0u;
    for (unsigned drum = HH; drum <= BD; drum++) {
        uint8_t mask = (uint8_t)(1u << drum);
        if ((active & mask) && !(opl.drums & mask)) {
            ymu_status_t rc = start_drum(drum);
            if (rc != YMU_OK) { return rc; }
            opl.drums |= mask;
        } else if ((opl.drums & mask) && !(active & mask)) {
            stop_drum(drum);
            opl.drums &= (uint8_t)~mask;
        }
    }
    if ((before & RHYTHM) && !(value & RHYTHM)) {
        for (unsigned ch = 6u; ch < OPL_CHANNELS; ch++) {
            if (opl.regs[0xB0u + ch] & KEY_ON) {
                ymu_status_t rc = start_melodic(ch);
                if (rc != YMU_OK) { return rc; }
            }
        }
    }
    return YMU_OK;
}

static void reset_registers(uint32_t clock_hz)
{
    memset(&opl, 0, sizeof opl);
    opl.clock_hz = clock_hz;
    opl.dirty = (1u << OPL_CHANNELS) - 1u;
}

ymu_status_t opl2ma5_next_track(uint32_t clock_hz)
{
    if (clock_hz == 0u) { return YMU_ERR_PARAM; }
    uint32_t errors = ymu_err_count;

    /* Clear envelope tails too, including voices that already received key-off. */
    for (uint8_t ch = 0u; ch < OPL_CHANNELS; ch++) {
        ymu_ctl_write((uint16_t)(YMU_FM_VOICE(ch) + 5u), (uint8_t)(0x30u | ch));
    }
    ymu_ctl_write((uint16_t)(YMU_FM_VOICE(OPL_CHANNELS + TOM) + 5u), 0x30u | DRUM_CHANNEL);
    ymu_ctl_write((uint16_t)(YMU_FM_VOICE(OPL_CHANNELS + BD) + 5u), 0x30u | DRUM_CHANNEL);
    for (uint8_t slot = HH_WT_SLOT; slot <= SD_WT_SLOT; slot++) {
        ymu_ctl_write((uint16_t)(YMU_WT_VOICE(32u + slot) + 5u), 0x30u | DRUM_CHANNEL);
    }

    reset_registers(clock_hz);
    return ymu_err_count == errors ? YMU_OK : YMU_ERR_TIMEOUT;
}

ymu_status_t opl2ma5_init(uint32_t clock_hz)
{
    if (clock_hz == 0u) { return YMU_ERR_PARAM; }
    reset_registers(clock_hz);
    ymu_ireg_write(YMU_IMD_SYNTH_MODE, YMU_SYNTH_FM16_WT);
    ymu_ireg_write(YMU_IMD_WT_VOL, 0x78u);
    if (ymu_ireg_read(YMU_IMD_SYNTH_MODE) != YMU_SYNTH_FM16_WT ||
        ymu_ireg_read(YMU_IMD_WT_VOL) != 0x78u) { return YMU_ERR_VERIFY; }
#if YMU765_OPL2_PCM_DRUMS
    return load_reference_drums();
#else
    return YMU_OK;
#endif
}

ymu_status_t opl2ma5_write(uint8_t address, uint8_t value)
{
    uint8_t before = opl.regs[address];
    if (before == value) { return YMU_OK; }
    opl.regs[address] = value;
    if (address == 0xBDu) { return write_rhythm(before, value); }

    if (address >= 0xB0u && address <= 0xB8u) {
        unsigned ch = address - 0xB0u;
        if (ch >= 6u && (opl.regs[0xBDu] & RHYTHM)) { return YMU_OK; }
        if (!(before & KEY_ON) && (value & KEY_ON)) { return start_melodic(ch); }
        if ((before & KEY_ON) && !(value & KEY_ON)) { stop_melodic(ch); }
    } else if (address >= 0xC0u && address <= 0xC8u) {
        opl.dirty |= (uint16_t)(1u << (address - 0xC0u));
    } else if (address == 1u && ((before ^ value) & 0x20u)) {
        opl.dirty = (1u << OPL_CHANNELS) - 1u;
    } else if ((address >= 0x20u && address <= 0x95u) || address >= 0xE0u) {
        dirty_operator(address);
    }
    return YMU_OK;
}

ymu_status_t opl2ma5_flush(void)
{
    for (unsigned ch = 0u; ch < OPL_CHANNELS; ch++) {
        uint16_t mask = (uint16_t)(1u << ch);
        if (!(opl.playing & mask)) { continue; }
        if (opl.dirty & mask) {
            ymu_status_t rc = write_fm_patch(melodic_address(ch), ch, false, false);
            if (rc != YMU_OK) { return rc; }
            opl.dirty &= (uint16_t)~mask;
        }
        uint16_t pitch = fm_pitch(ch);
        if (pitch != opl.pitch[ch]) {
            ymu_note_pitch((uint8_t)ch, (uint8_t)ch, pitch);
            opl.pitch[ch] = pitch;
        }
    }
    return YMU_OK;
}

void opl2ma5_stop(void)
{
    for (unsigned ch = 0u; ch < OPL_CHANNELS; ch++) { stop_melodic(ch); }
    for (unsigned drum = HH; drum <= BD; drum++) {
        if (opl.drums & (1u << drum)) { stop_drum(drum); }
    }
    opl.drums = 0u;
}
