#include "opl3ma5.h"
#include "opl2ma5.h"
#include <string.h>

enum {
    CHANNELS_PER_BANK = 9, CHANNELS = 18, ALL_CHANNELS = (1u << CHANNELS) - 1u,
    NEW_MODE = 0x105, PAIR_MODE = 0x104, RHYTHM_REG = 0xBD,
    KEY_ON = 0x20, RHYTHM = 0x20, UNUSED_SLOT = 0xFF,
    FM16_SLOTS = 16, FM32_SLOTS = 32, FM_DRUM_SLOTS = (1u << 11) | (1u << 13),
    ROUTE_CENTER = 0, ROUTE_LEFT = 1, ROUTE_RIGHT = 2, ROUTE_MUTED = 3,
    OPL2_DRUM_CHANNEL = 9,
    PATCH_START = 0x43C0, PATCH_LAST_BANK = 0x4560,
    VOLUME = 0x48, YMF262_DIVIDER = 288
};

typedef struct {
    uint8_t slot, route;
    uint16_t pitch;
    bool paired;
} voice_t;

static struct {
    uint8_t regs[2][256];
    voice_t voices[CHANNELS];
    uint32_t used_slots, dirty, clock, pitch_divisor;
    uint8_t mode;
    bool dual_opl2, split_opl2;
} opl;

static bool extended_mode(void)
{
    return !opl.dual_opl2 && (opl.regs[1][NEW_MODE & 0xFFu] & 1u) != 0;
}

static uint8_t pairs(void)
{
    return extended_mode() ? opl.regs[1][PAIR_MODE & 0xFFu] & 0x3Fu : 0u;
}

static bool paired(unsigned bank, unsigned local)
{
    return local < 6u && (pairs() & (1u << (bank * 3u + local % 3u)));
}

static uint16_t patch_address(unsigned ch)
{
    /* Leave the OPL2 kit's FM patches, descriptors and waveforms intact. */
    if (ch >= 16u) { return (uint16_t)(PATCH_LAST_BANK + (ch - 16u) * 16u); }
    const unsigned bank = ch / CHANNELS_PER_BANK;
    const unsigned local = ch % CHANNELS_PER_BANK;
    const unsigned extra = bank * 3u + (local < 3u ? local : 3u);
    return (uint16_t)(PATCH_START + (ch + extra) * 16u);
}

static void build_operator(uint8_t *dst, const uint8_t *regs, unsigned offset, uint8_t feedback)
{
    const uint8_t control = regs[0x20u + offset];
    const uint8_t level = regs[0x40u + offset];
    const uint8_t attack_decay = regs[0x60u + offset];
    const uint8_t sustain_release = regs[0x80u + offset];
    const uint8_t release = sustain_release & 15u;
    const uint8_t sustain_rate = (control & 0x20u) ? 0u : release;
    const uint8_t wave_mask = extended_mode() ? 7u : (regs[1] & 0x20u) ? 3u : 0u;
    dst[0] = (uint8_t)((sustain_rate << 4) | 2u | ((control >> 4) & 1u));
    dst[1] = (uint8_t)((release << 4) | (attack_decay & 15u));
    dst[2] = (uint8_t)((attack_decay & 0xF0u) | (sustain_release >> 4));
    dst[3] = (uint8_t)(((level & 63u) << 2) | (level >> 6));
    dst[4] = (uint8_t)(((control & 0x80u) ? 0x10u : 0u) | ((control >> 6) & 1u));
    dst[5] = (uint8_t)((control & 15u) << 4);
    dst[6] = (uint8_t)(((regs[0xE0u + offset] & wave_mask) << 3) | feedback);
}

static ymu_status_t write_patch(unsigned ch, bool four_ops)
{
    const unsigned local = ch % CHANNELS_PER_BANK;
    const uint8_t *regs = opl.regs[ch / CHANNELS_PER_BANK];
    const unsigned offset = (local / 3u) * 8u + local % 3u;
    const uint8_t conn = regs[0xC0u + local];
    uint8_t patch[30] = {0x79u, conn & 1u};
    build_operator(patch + 2, regs, offset, (conn >> 1) & 7u);
    build_operator(patch + 9, regs, offset + 3u, 0u);
    if (four_ops) {
        patch[1] = (uint8_t)(4u + 2u * (conn & 1u) + (regs[0xC3u + local] & 1u));
        build_operator(patch + 16, regs, offset + 8u, 0u);
        build_operator(patch + 23, regs, offset + 11u, 0u);
    }
    return ymu_ram_write(patch_address(ch), patch, four_ops ? sizeof patch : 16u);
}

static uint16_t voice_pitch(const uint8_t *regs, unsigned local)
{
    const uint8_t high = regs[0xB0u + local];
    const uint16_t fnum = (uint16_t)(((high & 3u) << 8) | regs[0xA0u + local]);
    unsigned block = (high >> 2) & 7u;
    uint32_t scaled = (uint32_t)(((uint64_t)fnum * opl.clock + opl.pitch_divisor / 2u) / opl.pitch_divisor);
    while (scaled > 1023u && block < 7u) {
        scaled = (scaled + 1u) >> 1;
        ++block;
    }
    if (scaled > 1023u) { scaled = 1023u; }
    return (uint16_t)((block << 10) | scaled);
}

static uint8_t voice_route(unsigned bank, uint8_t connection)
{
    if (opl.split_opl2) { return bank ? ROUTE_RIGHT : ROUTE_LEFT; }
    if (!extended_mode()) { return ROUTE_CENTER; }
    /* Fold the YMF262's A/C outputs to left and B/D outputs to right. */
    const bool left = (connection & 0x50u) != 0;
    const bool right = (connection & 0xA0u) != 0;
    return left ? (right ? ROUTE_CENTER : ROUTE_LEFT) : (right ? ROUTE_RIGHT : ROUTE_MUTED);
}

static void release(unsigned ch, bool mute)
{
    voice_t *voice = &opl.voices[ch];
    if (voice->slot == UNUSED_SLOT) { return; }
    if (mute) {
        ymu_ctl_write((uint16_t)(YMU_FM_VOICE(voice->slot) + 5u), (uint8_t)(0x30u | voice->route));
    } else {
        ymu_note_off(voice->slot, voice->route);
    }
    opl.used_slots &= ~(1u << voice->slot);
    voice->slot = UNUSED_SLOT;
}

static ymu_status_t update_mode(void)
{
    const uint8_t mode = (opl.dual_opl2 || extended_mode()) && !pairs() ? YMU_SYNTH_FM32_WT : YMU_SYNTH_FM16_WT;
    if (opl.mode == mode) { return YMU_OK; }

    /* Switching MA-5 synthesis modes also invalidates any releasing envelopes. */
    for (unsigned ch = 0; ch < CHANNELS; ++ch) { release(ch, true); }
    ymu_status_t result = opl2ma5_write(RHYTHM_REG, 0);
    if (result != YMU_OK) { return result; }
    const unsigned slots = opl.mode == YMU_SYNTH_FM32_WT ? FM32_SLOTS : FM16_SLOTS;
    for (unsigned slot = 0; slot < slots; ++slot) {
        ymu_ctl_write((uint16_t)(YMU_FM_VOICE(slot) + 5u), 0x30u);
    }
    ymu_ireg_write(YMU_IMD_SYNTH_MODE, mode);
    if (ymu_ireg_read(YMU_IMD_SYNTH_MODE) != mode) { return YMU_ERR_VERIFY; }
    opl.mode = mode;
    return opl2ma5_write(RHYTHM_REG, opl.regs[0][RHYTHM_REG]);
}

static bool enabled(unsigned bank, unsigned local)
{
    if (bank) { return opl.dual_opl2 || extended_mode(); }
    return local < 6u || !(opl.regs[0][RHYTHM_REG] & RHYTHM);
}

static bool drum_slot(unsigned slot)
{
    return (opl.regs[0][RHYTHM_REG] & RHYTHM) && (FM_DRUM_SLOTS & (1u << slot));
}

static void release_changed_voices(void)
{
    for (unsigned ch = 0; ch < CHANNELS; ++ch) {
        const voice_t *voice = &opl.voices[ch];
        if (voice->slot == UNUSED_SLOT) { continue; }
        const unsigned bank = ch / CHANNELS_PER_BANK;
        const unsigned local = ch % CHANNELS_PER_BANK;
        if (!enabled(bank, local) || drum_slot(voice->slot) ||
            paired(bank, local) != voice->paired || (voice->paired && local >= 3u)) {
            release(ch, true);
        } else if (!(opl.regs[bank][0xB0u + local] & KEY_ON)) {
            release(ch, false);
        }
    }
}

static ymu_status_t refresh_voice(unsigned ch)
{
    const unsigned bank = ch / CHANNELS_PER_BANK;
    const unsigned local = ch % CHANNELS_PER_BANK;
    const uint8_t *regs = opl.regs[bank];
    const bool four_ops = paired(bank, local);
    if (!enabled(bank, local) || (four_ops && local >= 3u) || !(regs[0xB0u + local] & KEY_ON)) {
        return YMU_OK;
    }

    voice_t *voice = &opl.voices[ch];
    const bool start = voice->slot == UNUSED_SLOT;
    unsigned slot = voice->slot;
    if (start) {
        const unsigned count = opl.mode == YMU_SYNTH_FM32_WT ? FM32_SLOTS : FM16_SLOTS;
        for (slot = 0; slot < count; ++slot) {
            if (!(opl.used_slots & (1u << slot)) && !drum_slot(slot)) { break; }
        }
        if (slot == count) { return YMU_OK; } /* Retain held notes when all FM slots are in use. */
    }
    const uint32_t mask = 1u << ch;
    if (opl.dirty & mask) {
        const ymu_status_t result = write_patch(ch, four_ops);
        if (result != YMU_OK) { return result; }
        opl.dirty &= ~mask;
    }

    const uint16_t pitch = voice_pitch(regs, local);
    const uint8_t route = voice_route(bank, regs[0xC0u + local + (four_ops ? 3u : 0u)]);
    if (start) {
        ymu_note_on_pitch((uint8_t)slot, route, patch_address(ch) >> 1, pitch, VOLUME);
        opl.used_slots |= 1u << slot;
        voice->slot = (uint8_t)slot;
        voice->paired = four_ops;
    } else {
        if (pitch != voice->pitch) { ymu_note_pitch((uint8_t)slot, route, pitch); }
        if (route != voice->route) {
            ymu_ctl_write((uint16_t)(YMU_FM_VOICE(slot) + 5u), (uint8_t)(0x40u | route));
        }
    }
    voice->route = route;
    voice->pitch = pitch;
    return YMU_OK;
}

static ymu_status_t init(uint32_t clock_hz, bool dual_opl2, bool stereo)
{
    const uint32_t rate = ymu_sample_rate_hz();
    if (!rate || !clock_hz) { return YMU_ERR_PARAM; }
    memset(&opl, 0, sizeof opl);
    for (unsigned ch = 0; ch < CHANNELS; ++ch) { opl.voices[ch].slot = UNUSED_SLOT; }
    opl.clock = clock_hz;
    const unsigned divisor = dual_opl2 ? 1u : 4u;
    opl.pitch_divisor = (YMF262_DIVIDER / 4u) * divisor * rate;
    opl.dirty = ALL_CHANNELS;
    opl.mode = YMU_SYNTH_FM16_WT;
    opl.dual_opl2 = dual_opl2;
    opl.split_opl2 = stereo;
    const uint64_t drum_clock = (uint64_t)clock_hz * YMU765_SCORE_RATE_HZ;
    const uint32_t drum_divisor = rate * divisor;
    const ymu_status_t result = opl2ma5_init((uint32_t)((drum_clock + drum_divisor / 2u) / drum_divisor));
    if (result != YMU_OK) { return result; }
    ymu_set_channel_panpot(ROUTE_CENTER, 0x3Cu);
    ymu_set_channel_panpot(ROUTE_LEFT, 0u);
    ymu_set_channel_panpot(ROUTE_RIGHT, 0x7Cu);
    ymu_set_channel_volume(ROUTE_MUTED, 0u);
    if (stereo) { ymu_set_channel_panpot(OPL2_DRUM_CHANNEL, 0u); }
    return YMU_OK;
}

ymu_status_t opl3ma5_init(uint32_t clock_hz)
{
    return init(clock_hz, false, false);
}

ymu_status_t opl3ma5_init_dual_opl2(uint32_t clock_hz, bool stereo)
{
    return init(clock_hz, true, stereo);
}

ymu_status_t opl3ma5_write(uint16_t address, uint8_t value)
{
    if (address > 0x1FFu) { return YMU_ERR_PARAM; }
    const unsigned bank = address >> 8;
    const uint8_t reg = (uint8_t)address;
    const uint8_t before = opl.regs[bank][reg];
    if (before == value) { return YMU_OK; }
    opl.regs[bank][reg] = value;

    if ((!opl.dual_opl2 && (address == PAIR_MODE || address == NEW_MODE)) || reg == 1u) {
        opl.dirty = ALL_CHANNELS;
        if (address == NEW_MODE || address == 1u) {
            return opl2ma5_write(1u, (uint8_t)(opl.regs[0][1] | (extended_mode() ? 0x20u : 0u)));
        }
    }
    if (!bank && reg == RHYTHM_REG) {
        ymu_status_t result = update_mode();
        if (result != YMU_OK) { return result; }
        release_changed_voices();
        return opl2ma5_write(reg, value);
    }
    if (!bank && reg != 1u) {
        /* Preserve the OPL2 kit's FM/WT rhythm path without keying its melodic voices. */
        const uint8_t drum_value = reg >= 0xB0u && reg <= 0xB8u ? value & (uint8_t)~KEY_ON : value;
        const ymu_status_t result = opl2ma5_write(reg, drum_value);
        if (result != YMU_OK) { return result; }
    }

    const unsigned group = reg & 0xE0u;
    unsigned local;
    if (reg >= 0xC0u && reg <= 0xC8u) {
        local = reg - 0xC0u;
    } else if ((group >= 0x20u && group <= 0x80u) || group == 0xE0u) {
        const unsigned offset = reg & 31u;
        if (offset / 8u >= 3u || offset % 8u >= 6u) { return YMU_OK; }
        local = offset / 8u * 3u + (offset % 8u) % 3u;
    } else {
        if (reg >= 0xB0u && reg <= 0xB8u && (before & KEY_ON) && !(value & KEY_ON)) {
            release(bank * CHANNELS_PER_BANK + reg - 0xB0u, false);
        }
        /* Key on at the next wait, after all same-timestamp patch writes have arrived. */
        return YMU_OK;
    }
    opl.dirty |= 1u << (bank * CHANNELS_PER_BANK + local);
    if (local >= 3u && paired(bank, local)) {
        opl.dirty |= 1u << (bank * CHANNELS_PER_BANK + local - 3u);
    }
    return YMU_OK;
}

ymu_status_t opl3ma5_flush(void)
{
    ymu_status_t result = update_mode();
    if (result != YMU_OK) { return result; }
    release_changed_voices();
    for (unsigned ch = 0; ch < CHANNELS; ++ch) {
        result = refresh_voice(ch);
        if (result != YMU_OK) { return result; }
    }
    return YMU_OK;
}

void opl3ma5_stop(void)
{
    for (unsigned ch = 0; ch < CHANNELS; ++ch) { release(ch, false); }
    opl2ma5_stop();
}
