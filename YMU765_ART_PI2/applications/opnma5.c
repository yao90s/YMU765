#include "opnma5.h"
#include "opnma5_rim_pcm.h"
#include "opna_adpcm.h"
#include <string.h>

enum {
    FM_CHANNELS = 6, CH3 = 2, OPERATORS = 4, CH3_SLOT = FM_CHANNELS,
    DEFEATED_PAIR_SLOT = CH3_SLOT + 3,
    FAN_SLOT = CH3_SLOT + OPERATORS, FM_SLOTS = FAN_SLOT + FM_CHANNELS,
    SSG_CHANNELS = 3, SSG_CHANNEL = 6, RHYTHM_CHANNEL = 9, RHYTHM_SLOT = 6, RHYTHM_PARTS = 6,
    RIM_PART = 5,
    PATCH_BYTES = 30, PATCH_STRIDE = 32, WAVE_DESC = YMU_RAM_BASE + FM_SLOTS * PATCH_STRIDE,
    NOISE_DESC = WAVE_DESC + 4 * 16, MIXED_DESC = NOISE_DESC + SSG_CHANNELS * 16,
    RIM_DESC = MIXED_DESC + SSG_CHANNELS * 16, WAVE_START = RIM_DESC + 16,
    NOISE_START = WAVE_START + 4 + 16 + 64 + 256, NOISE_LENGTH = 2048,
    MIXED_START = NOISE_START + NOISE_LENGTH * 2, MIXED_LENGTH = 512,
    RIM_START = MIXED_START + SSG_CHANNELS * MIXED_LENGTH,
    NOISE_SLOT = SSG_CHANNELS, NOISE_SEED = 0x12291,
    WT_MAX_RATE = 48000, VGM_HZ = 44100, SSG_PCM_LEVEL = 81, SSG_MAX_GAIN = 0x7C,
    FM_SETUP_TICKS = 24
};

_Static_assert(RIM_START + sizeof opn_rim_pcm <= 0x6000u, "OPNA wavetable exceeds verified MA-5 RAM");
_Static_assert(RIM_START - NOISE_LENGTH + sizeof opn_rim_pcm <= OPNA_ADPCM_DESC_BASE,
               "OPNA wavetable overlaps ADPCM stream");
_Static_assert(OPNA_ADPCM_PCM_BASE + 2u * OPNA_ADPCM_RING_FRAMES * sizeof(int16_t) <= 0x6000u,
               "ADPCM stream exceeds verified MA-5 RAM");

typedef struct {
    uint8_t patch[PATCH_BYTES], keys, gain;
    uint16_t pitch;
} fm_voice_t;

typedef struct {
    uint16_t desc, pitch;
    uint8_t gain;
} wt_voice_t;

static struct {
    uint8_t regs[2][256], high[2];
    uint16_t frequency[FM_CHANNELS], special_frequency[3];
    uint8_t keys[FM_CHANNELS], retrigger[FM_CHANNELS], fm_pan[FM_CHANNELS], dirty;
    uint64_t key_start[FM_CHANNELS];
    fm_voice_t fm[FM_SLOTS];
    wt_voice_t wt[SSG_CHANNELS + 1];
    uint16_t mixed_period[SSG_CHANNELS];
    uint16_t mixed_start, noise_length;
    uint8_t mixed_noise[SSG_CHANNELS], mixed_cycle[SSG_CHANNELS];
    uint8_t rhythm_keys, rhythm_gain[RHYTHM_PARTS];
    uint32_t clock, ssg_clock, fm_divisor;
    uint64_t envelope_start;
    uint8_t prescale, channels;
    bool opna, adpcm, ssg_dirty, defeated_fm6, defeated_pair_active;
} opn;

static const uint16_t wave_lengths[] = {4, 16, 64, 256};
static const uint8_t carrier_masks[] = {8u, 8u, 8u, 8u, 10u, 14u, 14u, 15u};
static const uint8_t operator_offsets[] = {0u, 8u, 4u, 12u};
static const uint8_t ma5_multiples[] = {1u, 2u, 4u, 6u, 8u, 10u, 12u, 14u,
                                       16u, 18u, 20u, 20u, 24u, 24u, 30u, 30u};
static uint8_t wave[MIXED_LENGTH];

static unsigned positive(unsigned value)
{
    return value ? value : 1u;
}

static void pan_voice(uint8_t channel, uint8_t pan)
{
    ymu_set_channel_panpot(channel, pan == 0x80u ? 0u : pan == 0x40u ? 0x7Cu : 0x3Cu);
    ymu_set_channel_volume(channel, pan ? 0x7Cu : 0u);
}

static void update_clock(void)
{
    static const uint8_t ssg_divisor[] = {0, 0, 1, 2, 0, 0, 4};
    opn.ssg_clock = opn.clock * (opn.opna ? 1u : 2u) / ssg_divisor[opn.prescale];
    opn.fm_divisor = 2u * opn.prescale * (opn.opna ? 24u : 12u) * ymu_sample_rate_hz();
    opn.dirty = (uint8_t)((1u << opn.channels) - 1u);
    opn.ssg_dirty = true;
}

static uint16_t fm_scaled_pitch(uint16_t frequency, unsigned numerator, unsigned denominator)
{
    unsigned block = frequency >> 11;
    const uint64_t phase = (uint64_t)(frequency & 2047u) * opn.clock * numerator;
    uint64_t divisor = (uint64_t)opn.fm_divisor * denominator;
    unsigned fnum = (unsigned)((phase + divisor / 2u) / divisor);
    while (fnum > 1023u && block < 7u) {
        ++block;
        divisor *= 2u;
        fnum = (unsigned)((phase + divisor / 2u) / divisor);
    }
    return (uint16_t)((block << 10) | (fnum > 1023u ? 1023u : fnum));
}

static uint16_t fm_pitch(uint16_t frequency)
{
    return fm_scaled_pitch(frequency, 1u, 1u);
}

static uint8_t envelope_rate(uint8_t reg)
{
    return reg == 0u ? 0u : reg < 4u ? 1u : reg / 2u - 1u;
}

static uint8_t attack_rate(uint8_t reg)
{
    /* Match the measured rise times near A4 with rate scaling disabled. */
    static const uint8_t rates[32] = {
         0,  1,  1,  1,  1,  1,  2,  2,
         3,  3,  4,  4,  5,  5,  5,  6,
         6,  7,  8,  9, 10, 11, 11, 12,
        12, 13, 13, 14, 14, 15, 15, 15
    };
    return rates[reg & 31u];
}

static uint16_t ch3_frequency(unsigned op);

static unsigned scaled_rate(unsigned rate, int adjustment, int step, unsigned maximum)
{
    const int adjusted = ((int)rate * step + adjustment + step / 2) / step;
    return adjusted < 1 ? 1u : (unsigned)adjusted > maximum ? maximum : (unsigned)adjusted;
}

static void operator_patch(uint8_t *dst, const uint8_t *regs, unsigned ch, unsigned op,
                           unsigned feedback, bool keyed)
{
    const unsigned slot = ch + operator_offsets[op];
    const uint8_t attack = regs[0x50u + slot];
    const uint8_t level = regs[0x40u + slot] & 127u;
    const uint8_t sl_rr = regs[0x80u + slot];
    const unsigned channel = regs == opn.regs[1] ? ch + 3u : ch;
    const uint16_t frequency = channel == CH3 && (opn.regs[0][0x27] & 0xC0u) ?
                               ch3_frequency(op) : opn.frequency[channel];
    const unsigned keycode = (((frequency >> 10) & 15u) << 1) |
                             ((0xFE80u >> ((frequency >> 7) & 15u)) & 1u);
    /* The rate tables were measured at A4 with native KS=0. Apply the
       OPN key code here because MA-5 only has an on/off rate scale. */
    const int adjustment = (int)(keycode >> (3u - (attack >> 6))) - 2;
    const unsigned attack_value = attack & 31u;
    const unsigned decay = regs[0x60u + slot] & 31u;
    const unsigned sustain = regs[0x70u + slot] & 31u;
    const unsigned release = (sl_rr & 15u) || adjustment >= 2 ?
                             scaled_rate(sl_rr & 15u, adjustment, 4, 15u) : 0u;
    dst[0] = sustain ? (uint8_t)(envelope_rate(scaled_rate(sustain, adjustment, 2, 31u)) << 4) : 0u;
    dst[1] = (uint8_t)(((release > 1u ? release - 1u : release) << 4) |
                      (decay ? envelope_rate(scaled_rate(decay, adjustment, 2, 31u)) : 0u));
    dst[2] = (uint8_t)((attack_value ? attack_rate(scaled_rate(attack_value, adjustment, 2, 31u)) << 4 : 0u) |
                      (sl_rr >> 4));
    /* Both chips have 0.75 dB TL steps. MA-5 has only six TL bits. */
    dst[3] = keyed && level < 63u ? (uint8_t)(level << 2) : 0xFCu;
    const uint8_t dt_mul = regs[0x30u + slot];
    dst[5] = (uint8_t)((dt_mul << 4) | ((dt_mul >> 4) & 7u));
    dst[6] = op == 0u ? (uint8_t)feedback : 0u;
}

static uint8_t live_fm_gain(const uint8_t *latched, const uint8_t *patch, uint8_t base)
{
    static const uint8_t carriers[] = {2u, 3u, 15u, 8u, 8u, 10u, 9u, 13u};
    /* Linear amplitude for the 64 TL values, in 0.75 dB steps. */
    static const uint16_t amplitude[] = {
        65535, 60114, 55141, 50579, 46395, 42557, 39037, 35807,
        32845, 30128, 27636, 25350, 23253, 21329, 19565, 17946,
        16462, 15100, 13851, 12705, 11654, 10690, 9806, 8994,
        8250, 7568, 6942, 6368, 5841, 5358, 4914, 4508,
        4135, 3793, 3479, 3191, 2927, 2685, 2463, 2259,
        2072, 1901, 1744, 1599, 1467, 1346, 1234, 1132,
        1039, 953, 874, 802, 735, 674, 619, 568,
        521, 477, 438, 402, 369, 338, 310, 284
    };
    const unsigned algorithm = patch[1] & 7u;
    unsigned before = 0, after = 0;
    for (unsigned i = 0; i < OPERATORS; ++i) {
        if (!(carriers[algorithm] & (1u << i))) { continue; }
        const unsigned tl = 5u + i * 7u;
        before += amplitude[latched[tl] >> 2];
        after += amplitude[patch[tl] >> 2];
    }
    if (before == after) { return base; }
    /* Hardware latches the patch at key-on. Follow the combined carrier
       level with the live slot volume and leave the current envelopes running. */
    const unsigned target = after * base * base;
    unsigned gain = 0;
    while (gain < 0x7Cu && before * (gain + 2u) * (gain + 2u) < target) {
        gain += 4u;
    }
    return (uint8_t)gain;
}

static ymu_status_t apply_fm(unsigned slot, unsigned channel, uint8_t keys, uint16_t pitch,
                            const uint8_t *patch, bool retrigger)
{
    fm_voice_t *voice = &opn.fm[slot];
    if (!keys) {
        if (voice->keys) { ymu_note_off((uint8_t)slot, (uint8_t)channel); }
        voice->keys = 0u;
        return YMU_OK;
    }
    const uint8_t base = opn.opna ? 0x48u : 0x70u;
    const bool changed = memcmp(voice->patch, patch, PATCH_BYTES) != 0;
    uint8_t gain = base;
    const bool start = !voice->keys || retrigger || (keys & ~voice->keys) ||
                       voice->patch[1] != patch[1];
    const uint16_t address = (uint16_t)(YMU_RAM_BASE + slot * PATCH_STRIDE);
    if (start && changed) {
        const ymu_status_t rc = ymu_ram_write(address, patch, PATCH_BYTES);
        if (rc != YMU_OK) { return rc; }
        memcpy(voice->patch, patch, PATCH_BYTES);
    }
    if (start) {
        ymu_note_on_pitch((uint8_t)slot, (uint8_t)channel, address >> 1, pitch, base);
        gain = base;
    } else {
        if (changed) { gain = live_fm_gain(voice->patch, patch, base); }
        if (pitch != voice->pitch) { ymu_note_pitch((uint8_t)slot, (uint8_t)channel, pitch); }
        if (gain != voice->gain) { ymu_ctl_write(YMU_FM_VOICE(slot) + 2u, gain); }
    }
    voice->keys = keys;
    voice->pitch = pitch;
    voice->gain = gain;
    return YMU_OK;
}

static uint16_t ch3_frequency(unsigned op)
{
    static const uint8_t special_index[] = {1, 2, 0};
    return op == 3u ? opn.frequency[CH3] : opn.special_frequency[special_index[op]];
}

static unsigned native_multiple(unsigned code)
{
    return code ? 2u * code : 1u;
}

static unsigned phase_increment(uint16_t frequency)
{
    return (frequency & 2047u) << (frequency >> 11);
}

static void tune_ch3_modulator(uint8_t *patch, unsigned op, uint16_t base,
                               unsigned base_native, unsigned base_ma5)
{
    const unsigned freq = phase_increment(ch3_frequency(op));
    const unsigned carrier = phase_increment(base) * base_native;
    if (!freq || !carrier) {
        patch[3] = 0xFCu;
        return;
    }
    const unsigned target = freq * native_multiple(patch[5] >> 4) * base_ma5;
    unsigned best = 0u, error = UINT32_MAX;
    for (unsigned i = 0; i < sizeof ma5_multiples; ++i) {
        const unsigned actual = carrier * ma5_multiples[i];
        const unsigned delta = actual > target ? actual - target : target - actual;
        if (delta < error) { best = i; error = delta; }
    }
    patch[5] = (uint8_t)((best << 4) | (patch[5] & 7u));
}

void opnma5_enable_defeated_fm6(void)
{
    opn.defeated_fm6 = true;
}

static ymu_status_t flush_fm(unsigned channel)
{
    /* MA-5 cannot sum two modulators directly at the final carrier.
       For OPN ALG 2 and 3 their sum is moved one stage earlier. */
    static const uint8_t algorithm[] = {4, 3, 3, 3, 5, 5, 7, 2};
    static const uint8_t algorithm5[] = {0, 1, 0, 2};
    static const uint8_t rotate[] = {2, 0, 1, 3};
    const unsigned local = channel % 3u;
    const uint8_t *regs = opn.regs[channel / 3u];
    const uint8_t keys = channel < 3u || (opn.regs[0][0x29] & 128u) ? opn.keys[channel] : 0u;
    const uint8_t restart = opn.retrigger[channel];
    const uint8_t connection = regs[0xB0u + local];
    const unsigned feedback = (connection >> 3) & 7u;
    const bool split = channel == CH3 && (opn.regs[0][0x27] & 0xC0u);
    const uint8_t pan = opn.opna ? regs[0xB4u + local] & 0xC0u : 0xC0u;
    if (pan != opn.fm_pan[channel]) {
        pan_voice((uint8_t)channel, pan);
        opn.fm_pan[channel] = pan;
    }

    const unsigned alg = connection & 7u;
    const uint16_t frequency = opn.frequency[channel];
    const bool separate_carriers = split && alg >= 4u;
    /* MA-5 aliases MULT 11 to 10. In OPNA ALG 6 the OP1->OP2 pair
       can use its own pitch without retuning the two direct carriers. */
    const bool tune_pair = opn.opna && alg == 6u && !split && (keys & 3u) == 3u &&
                           (regs[0x30u + local] & 15u) == 10u &&
                           (regs[0x38u + local] & 15u) == 11u;
    /* MULT 13 shares the MA-5 MULT 12 setting. OP3 is a direct
       carrier in ALG 6, so it can use the spare slot at 13/12 pitch. */
    const bool tune_third = opn.opna && alg == 6u && !split && !tune_pair && (keys & 4u) &&
                            (regs[0x34u + local] & 15u) == 13u;
    /* Match the FM6 snare patch in We Mustn't Be Defeated!.
       ALG 6 OP4 is a direct carrier. MULT 11 aliases to MULT 10 on MA-5. */
    const bool tune_fourth = opn.defeated_fm6 && opn.opna && channel == 5u &&
                             connection == 0x3Eu && frequency == 0x02B6u && (keys & 8u) &&
                             regs[0x32u] == 0x39u && regs[0x3Au] == 0x31u &&
                             regs[0x36u] == 0x7Au && regs[0x3Eu] == 0x0Bu;

    /* This score never selects CH3 special mode. If it does, its native FM
       channel retains its slot; the snare falls back to the normal mapping. */
    const bool separate_snare = tune_fourth && (keys & 3u) == 3u &&
                                !(opn.regs[0][0x27] & 0xC0u) &&
                                (regs[0x42] & 127u) == 12u && (regs[0x4A] & 127u) == 21u;
    if (opn.defeated_pair_active && ((channel == 5u && !separate_snare) || split)) {
        (void)apply_fm(DEFEATED_PAIR_SLOT, 5u, 0u, 0u, NULL, false);
        opn.defeated_pair_active = false;
    }
    const uint8_t main_keys = separate_carriers ? 0u : alg == 5u ? keys & 6u :
                              tune_pair ? keys & 3u : tune_third ? keys & 11u : separate_snare ? keys & 4u : tune_fourth ? keys & 7u : keys;
    ymu_status_t rc;
    if (tune_pair) {
        uint8_t patch[PATCH_BYTES] = {0x79u, 0u};
        operator_patch(patch + 2u, regs, local, 0u, feedback, true);
        operator_patch(patch + 9u, regs, local, 1u, feedback, true);
        /* At 11/10 of the base pitch, MULT 9 gives 9.9 for the modulator. */
        patch[7] = (uint8_t)((9u << 4) | (patch[7] & 7u));
        const uint16_t pitch = fm_scaled_pitch(frequency, 11u, 10u);
        rc = apply_fm(channel, channel, main_keys, pitch, patch, (restart & main_keys) != 0u);
    } else if (main_keys) {
        const uint8_t *order = alg == 3u || alg == 6u ? rotate : alg == 5u ? algorithm5 : NULL;
        uint8_t patch[PATCH_BYTES] = {0x79u, algorithm[alg]};
        const unsigned multiple = regs[0x3Cu + local] & 15u;
        const unsigned base_native = native_multiple(multiple), base_ma5 = ma5_multiples[multiple];
        for (unsigned i = 0; i < OPERATORS; ++i) {
            const unsigned op = order ? order[i] : i;
            uint8_t *dst = patch + 2u + i * 7u;
            operator_patch(dst, regs, local, op, feedback, (keys & (1u << op)) &&
                           !(tune_third && op == 2u) && !(tune_fourth && op == 3u) && !(separate_snare && op < 2u));
            if (split && op != 3u && (ch3_frequency(op) != frequency || base_native != base_ma5)) {
                tune_ch3_modulator(dst, op, frequency, base_native, base_ma5);
            }
        }
        const uint16_t pitch = split ? fm_scaled_pitch(frequency, base_native, base_ma5) : fm_pitch(frequency);
        rc = apply_fm(channel, channel, main_keys, pitch, patch, (restart & main_keys) != 0u);
    } else {
        rc = apply_fm(channel, channel, 0u, 0u, NULL, false);
    }
    if (rc != YMU_OK) { return rc; }

    const uint8_t fan_key = tune_fourth ? keys & 8u : tune_third ? keys & 4u : tune_pair ? keys & 12u :
                            !split && alg == 5u ? keys & 8u : 0u;
    if (tune_fourth) {
        uint8_t patch[PATCH_BYTES] = {0x79u, 0u};
        patch[5] = 0xFCu;
        operator_patch(patch + 9u, regs, local, 3u, feedback, true);
        const uint16_t pitch = fm_scaled_pitch(frequency, 11u, 10u);
        rc = apply_fm(FAN_SLOT + channel, channel, fan_key, pitch, patch, (restart & fan_key) != 0u);
    } else if (tune_third) {
        uint8_t patch[PATCH_BYTES] = {0x79u, 0u};
        patch[5] = 0xFCu;
        operator_patch(patch + 9u, regs, local, 2u, feedback, true);
        const uint16_t pitch = fm_scaled_pitch(frequency, 13u, 12u);
        rc = apply_fm(FAN_SLOT + channel, channel, fan_key, pitch, patch, (restart & fan_key) != 0u);
    } else if (tune_pair && fan_key) {
        uint8_t patch[PATCH_BYTES] = {0x79u, 1u};
        operator_patch(patch + 2u, regs, local, 2u, feedback, keys & 4u);
        operator_patch(patch + 9u, regs, local, 3u, feedback, keys & 8u);
        rc = apply_fm(FAN_SLOT + channel, channel, fan_key, fm_pitch(frequency), patch, (restart & fan_key) != 0u);
    } else if (fan_key) {
        /* Two branches in the main slot and one more here preserve the
           three modulated carriers of OPN ALG 5. */
        uint8_t patch[PATCH_BYTES] = {0x79u, 5u};
        operator_patch(patch + 2u, regs, local, 0u, feedback, keys & 1u);
        operator_patch(patch + 9u, regs, local, 3u, feedback, true);
        patch[19] = patch[26] = 0xFCu;
        rc = apply_fm(FAN_SLOT + channel, channel, fan_key, fm_pitch(frequency), patch, (restart & fan_key) != 0u);
    } else {
        rc = apply_fm(FAN_SLOT + channel, channel, 0u, 0u, NULL, false);
    }

    if (rc != YMU_OK) { return rc; }
    if (separate_snare) {
        uint8_t pair[PATCH_BYTES] = {0x79u, 0u};
        operator_patch(pair + 2u, regs, local, 0u, 7u, true);
        operator_patch(pair + 9u, regs, local, 1u, 0u, true);
        pair[5] = 0u;
        pair[19] = pair[26] = 0xFCu;
        rc = apply_fm(DEFEATED_PAIR_SLOT, channel, keys & 3u, fm_pitch(frequency), pair, (restart & 3u) != 0u);
        if (rc == YMU_OK) { opn.defeated_pair_active = true; }
    }
    if (rc != YMU_OK || channel != CH3) { return rc; }

    const unsigned carriers = separate_carriers ? carrier_masks[alg] & keys : 0u;
    for (unsigned op = 0; op < OPERATORS; ++op) {
        if (opn.defeated_pair_active && CH3_SLOT + op == DEFEATED_PAIR_SLOT) { continue; }
        const uint8_t key = (uint8_t)(carriers & (1u << op));
        if (!key) {
            (void)apply_fm(CH3_SLOT + op, channel, 0u, 0u, NULL, false);
            continue;
        }
        const uint16_t note = ch3_frequency(op);
        const unsigned multiple = regs[0x30u + local + operator_offsets[op]] & 15u;
        uint8_t pair[PATCH_BYTES] = {0x79u, 0u};
        pair[5] = 0xFCu;
        operator_patch(pair + 9u, regs, local, op, feedback, true);
        if (alg == 5u || (alg == 6u && op == 1u) || alg == 4u) {
            const unsigned mod = alg == 4u && op == 3u ? 2u : 0u;
            operator_patch(pair + 2u, regs, local, mod, feedback, keys & (1u << mod));
            if (ch3_frequency(mod) != note || native_multiple(multiple) != ma5_multiples[multiple]) {
                tune_ch3_modulator(pair + 2u, mod, note, native_multiple(multiple), ma5_multiples[multiple]);
            }
        } else if (op == 0u) {
            /* A feedback-only carrier needs the additive two-operator graph. */
            pair[1] = 1u;
            memcpy(pair + 2u, pair + 9u, 7u);
            pair[12] = 0xFCu;
        }
        const uint16_t pitch = fm_scaled_pitch(note, native_multiple(multiple), ma5_multiples[multiple]);
        rc = apply_fm(CH3_SLOT + op, channel, key, pitch, pair, (restart & key) != 0u);
        if (rc != YMU_OK) { return rc; }
    }
    return YMU_OK;
}

static uint16_t wt_rate(unsigned rate)
{
    if (rate < 1500u) { rate = 1500u; }
    if (rate > WT_MAX_RATE) { rate = WT_MAX_RATE; }
    const unsigned phase = (rate * 32768u + WT_MAX_RATE / 2u) / WT_MAX_RATE;
    unsigned block = 0;
    while ((phase >> block) >= 2048u) { ++block; }
    return (uint16_t)((block << 10) | ((phase >> block) - 1024u));
}

static unsigned ssg_wave_rate(unsigned divisor, unsigned frames)
{
    const uint64_t rate = ((uint64_t)opn.ssg_clock * frames + divisor / 2u) / divisor;
    return rate > WT_MAX_RATE ? WT_MAX_RATE + 1u : (unsigned)rate;
}

static ymu_status_t wave_descriptor(uint16_t desc, uint16_t start, uint16_t count, uint16_t loop)
{
    const uint8_t patch[] = {0x80u, 3u, (uint8_t)(loop == count ? 0x08u : 0u), 0xF0u, 0xF0u, 0u, 0u,
                             (uint8_t)(start >> 8), (uint8_t)start, (uint8_t)(loop >> 8), (uint8_t)loop,
                             (uint8_t)(count >> 8), (uint8_t)count};
    return ymu_ram_write(desc, patch, sizeof patch);
}

static uint32_t ssg_noise_step(uint32_t lfsr)
{
    return (lfsr >> 1) | (((lfsr ^ (lfsr >> 3)) & 1u) << 16);
}

static ymu_status_t load_noise_waves(void)
{
    uint16_t address = NOISE_START;
    for (unsigned steps = 1; steps <= 3u; ++steps) {
        const unsigned length = steps == 1u ? opn.noise_length : opn.noise_length / 2u;
        uint32_t lfsr = NOISE_SEED;
        const ymu_status_t setup = wave_descriptor(NOISE_DESC + (steps - 1u) * 16u, address, length, 0u);
        if (setup != YMU_OK) { return setup; }
        for (unsigned offset = 0; offset < length; offset += sizeof wave) {
            for (unsigned i = 0; i < sizeof wave; ++i) {
                int sum = 0;
                for (unsigned n = 0; n < steps; ++n) {
                    sum += lfsr & 1u ? SSG_PCM_LEVEL : -SSG_PCM_LEVEL;
                    lfsr = ssg_noise_step(lfsr);
                }
                wave[i] = (uint8_t)(sum / (int)steps);
            }
            const ymu_status_t rc = ymu_ram_write(address, wave, sizeof wave);
            if (rc != YMU_OK) { return rc; }
            address += sizeof wave;
        }
    }
    return YMU_OK;
}

static ymu_status_t load_mixed_wave(unsigned ch, unsigned period, unsigned noise_period,
                                    unsigned cycle)
{
    /* Advance the common LFSR sequence through both halves of the square.
       Integrate the high intervals so fast noise retains its bandwidth. */
    uint32_t lfsr = NOISE_SEED;
    const unsigned noise_step = noise_period * cycle;
    unsigned remaining = noise_step;
    for (unsigned i = 0; i < sizeof wave; ++i) {
        const bool tone_high = i % cycle < cycle / 2u;
        unsigned span = period, high = 0;
        while (span) {
            const unsigned part = span < remaining ? span : remaining;
            if (tone_high && (lfsr & 1u)) { high += part; }
            span -= part;
            remaining -= part;
            if (!remaining) {
                lfsr = ssg_noise_step(lfsr);
                remaining = noise_step;
            }
        }
        wave[i] = (uint8_t)((int)(2u * SSG_PCM_LEVEL * high / period) - SSG_PCM_LEVEL);
    }
    return ymu_ram_write(opn.mixed_start + ch * MIXED_LENGTH, wave, sizeof wave);
}

static uint8_t ssg_channel(uint8_t slot)
{
    /* OPNA SSG is mono. Share its mixer channel when the PCM streams need
       their own hard-panned channels. The WT slots keep independent gains. */
    return SSG_CHANNEL + (opn.adpcm ? 0u : slot % SSG_CHANNELS);
}

static void apply_wt(uint8_t slot, uint16_t desc, uint16_t pitch, uint8_t gain)
{
    wt_voice_t *voice = &opn.wt[slot];
    const uint8_t ch = ssg_channel(slot);
    if (!gain) {
        if (voice->gain) { ymu_wt_note_off(slot, ch); }
    } else if (!voice->gain || desc != voice->desc) {
        ymu_wt_note_on(slot, ch, desc >> 1, pitch, gain);
    } else {
        if (pitch != voice->pitch) { ymu_wt_note_pitch(slot, pitch); }
        if (gain != voice->gain) { ymu_ctl_write(YMU_WT_VOICE(32u + slot) + 2u, gain); }
    }
    *voice = (wt_voice_t){desc, pitch, gain};
}

static unsigned ssg_envelope(const uint8_t *regs, uint64_t ticks)
{
    const unsigned period = positive((unsigned)regs[11] | ((unsigned)regs[12] << 8));
    const uint64_t elapsed = ticks - opn.envelope_start;
    const uint64_t step = elapsed * opn.ssg_clock / (8ull * VGM_HZ * period);
    const unsigned shape = regs[13] & 15u;
    bool rising = (shape & 4u) != 0;
    if (step >= 32u) {
        if (!(shape & 8u)) { return 0u; }
        if (shape & 1u) { return rising != ((shape & 2u) != 0) ? 31u : 0u; }
        if ((shape & 2u) && (step & 32u)) { rising = !rising; }
    }
    return rising ? (unsigned)step & 31u : 31u - ((unsigned)step & 31u);
}

static ymu_status_t flush_ssg(uint64_t ticks)
{
    const uint8_t *regs = opn.regs[0];
    const bool envelope = ((regs[8] | regs[9] | regs[10]) & 16u) != 0;
    if (!opn.ssg_dirty && !envelope) { return YMU_OK; }
    const unsigned env = envelope ? ssg_envelope(regs, ticks) : 0u;
    /* Inverse of the measured MA-5 slot gain, following the YM2149
       amplitude curve. Keep level 10 at the previous mix reference. */
    static const uint8_t levels[32] = {
         0,  4,  4,  4,  4,  4,  4,  4,
         4,  8,  8,  8,  8, 12, 12, 12,
        16, 16, 20, 20, 24, 24, 28, 28,
        32, 36, 36, 40, 44, 48, 56, 60
    };
    const unsigned noise_period = positive(regs[6] & 31u);
    unsigned noise_amplitude = 0;
    for (uint8_t ch = 0; ch < SSG_CHANNELS; ++ch) {
        const bool tone = !(regs[7] & (1u << ch)), noise = !(regs[7] & (8u << ch));
        const unsigned amp = regs[8u + ch] & 15u;
        const uint8_t gain = levels[regs[8u + ch] & 16u ? env : amp ? 2u * amp + 1u : 0u];
        if (!tone || !gain) {
            apply_wt(ch, 0, 0, 0);
            if (noise) { noise_amplitude += (unsigned)gain * gain; }
            continue;
        }
        const unsigned period = positive((regs[2u * ch + 1u] & 15u) * 256u + regs[2u * ch]);
        const unsigned divisor = 16u * period;
        if (noise) {
            unsigned cycle = 128u;
            while (cycle > 4u && ssg_wave_rate(divisor, cycle) > WT_MAX_RATE) { cycle /= 2u; }
            const uint16_t desc = MIXED_DESC + ch * 16u;
            if (opn.mixed_period[ch] != period || opn.mixed_noise[ch] != noise_period ||
                opn.mixed_cycle[ch] != cycle) {
                if (opn.wt[ch].desc == desc) { apply_wt(ch, 0, 0, 0); }
                const ymu_status_t rc = load_mixed_wave(ch, period, noise_period, cycle);
                if (rc != YMU_OK) { return rc; }
                opn.mixed_period[ch] = period;
                opn.mixed_noise[ch] = noise_period;
                opn.mixed_cycle[ch] = cycle;
            }
            apply_wt(ch, desc, wt_rate(ssg_wave_rate(divisor, cycle)), gain);
        } else {
            unsigned index = sizeof wave_lengths / sizeof wave_lengths[0] - 1u;
            while (index && ssg_wave_rate(divisor, wave_lengths[index]) > WT_MAX_RATE) { --index; }
            apply_wt(ch, WAVE_DESC + index * 16u,
                     wt_rate(ssg_wave_rate(divisor, wave_lengths[index])), gain);
        }
    }
    /* The three noise-only inputs hear the same generator. Average multiple
       LFSR steps per sample at rates above the wavetable's playback limit. */
    const unsigned rate = opn.ssg_clock / (16u * noise_period);
    const unsigned steps = rate <= WT_MAX_RATE ? 1u : rate <= 2u * WT_MAX_RATE ? 2u : 3u;
    unsigned noise_gain = 0;
    while (noise_gain < SSG_MAX_GAIN && (noise_gain + 2u) * (noise_gain + 2u) < noise_amplitude) {
        noise_gain += 4u;
    }
    apply_wt(NOISE_SLOT, NOISE_DESC + (steps - 1u) * 16u, wt_rate(rate / steps),
             (uint8_t)noise_gain);
    opn.ssg_dirty = false;
    return YMU_OK;
}

static uint8_t rhythm_volume(unsigned part)
{
    /* OPNA scales the sample by (15 - (TL & 7)) / (15 * 2^(TL >> 3)).
       The MA-5 WT slot gain is approximately quadratic, so use the
       square root and round to the nearest supported slot volume. */
    static const uint8_t volume[64] = {
        100, 96, 92, 88, 84, 80, 76, 72,
         72, 68, 64, 64, 60, 56, 56, 52,
         52, 48, 48, 44, 44, 40, 40, 36,
         36, 36, 32, 32, 32, 28, 28, 24,
         24, 24, 24, 24, 20, 20, 20, 20,
         16, 16, 16, 16, 16, 16, 12, 12,
         12, 12, 12, 12, 12, 12,  8,  8,
          8,  8,  8,  8,  8,  8,  8,  0
    };
    const unsigned attenuation = 94u - (opn.regs[0][0x11] & 63u) -
                                 (opn.regs[0][0x18u + part] & 31u);
    /* Bring the ROM kit forward in the FM/SSG mix. The ride and closed
       hi-hat have less acoustic output than the other kit samples. */
    static const uint8_t kit_gain_twice[] = {3u, 3u, 4u, 4u, 3u, 3u};
    unsigned gain = attenuation < sizeof volume ? volume[attenuation] : 0u;
    gain = (gain * kit_gain_twice[part] / 2u + 2u) & ~3u;
    return gain < 0x7Cu ? (uint8_t)gain : 0x7Cu;
}

static void update_rhythm_level(unsigned part, bool pan_changed)
{
    if (!(opn.rhythm_keys & (1u << part))) { return; }
    if (pan_changed) {
        pan_voice(RHYTHM_CHANNEL + part, opn.regs[0][0x18u + part] & 0xC0u);
    }
    const uint8_t volume = rhythm_volume(part);
    if (volume != opn.rhythm_gain[part]) {
        ymu_ctl_write(YMU_WT_VOICE(32u + RHYTHM_SLOT + part) + 2u, volume);
        opn.rhythm_gain[part] = volume;
    }
}

static void rhythm(unsigned mask)
{
    static const struct {
        uint8_t key;
        uint16_t rate;
    } kit[RHYTHM_PARTS] = {
        {36u, 12000u}, {38u, 19000u}, {51u, 16000u},
        {42u, 15000u}, {45u, 12500u}, {0u, OPN_RIM_RATE} /* RIM uses the RAM descriptor */
    };
    for (uint8_t i = 0; i < RHYTHM_PARTS; ++i) {
        if (!(mask & (1u << i))) { continue; }
        const uint8_t ch = RHYTHM_CHANNEL + i, slot = RHYTHM_SLOT + i;
        if (mask & 0x80u) {
            ymu_ctl_write(YMU_WT_VOICE(32u + slot) + 5u, 0x30u | ch);
            opn.rhythm_keys &= (uint8_t)~(1u << i);
            continue;
        }
        const uint8_t volume = rhythm_volume(i);
        pan_voice(ch, opn.regs[0][0x18u + i] & 0xC0u);
        /* Key-on advances the sample even when its gain or pan is muted. */
        const uint16_t voice = i == RIM_PART ? RIM_DESC >> 1 : ymu_drum_voice(kit[i].key);
        ymu_wt_note_on(slot, ch, voice, wt_rate(kit[i].rate), volume);
        opn.rhythm_gain[i] = volume;
        opn.rhythm_keys |= (uint8_t)(1u << i);
    }
}

ymu_status_t opnma5_init(uint32_t clock_hz, bool opna, bool adpcm)
{
    memset(&opn, 0, sizeof opn);
    opn.clock = clock_hz;
    opn.opna = opna;
    opn.adpcm = adpcm;
    opn.channels = opna ? FM_CHANNELS : 3u;
    /* Reserve 2 KiB for the two PCM rings. Their short noise tables use the
       same LFSR and playback rates as the full-size OPN tables. */
    opn.noise_length = adpcm ? NOISE_LENGTH / 2u : NOISE_LENGTH;
    opn.mixed_start = NOISE_START + 2u * opn.noise_length;
    opn.prescale = 6u;
    update_clock();
    memset(opn.fm_pan, 0xFF, sizeof opn.fm_pan);
    for (unsigned bank = 0; bank < 2u; ++bank) { memset(opn.regs[bank] + 0xB4u, 0xC0, 3u); }
    if (opna) { memset(opn.regs[0] + 0x18u, 0xDF, RHYTHM_PARTS); }
    const uint8_t mode = adpcm ? YMU_SYNTH_STREAM : YMU_SYNTH_FM16_WT;
    ymu_ireg_write(YMU_IMD_SYNTH_MODE, mode);
    ymu_ireg_write(YMU_IMD_WT_VOL, 0x78u);
    if (ymu_ireg_read(YMU_IMD_SYNTH_MODE) != mode || ymu_ireg_read(YMU_IMD_WT_VOL) != 0x78u) {
        return YMU_ERR_VERIFY;
    }
    uint16_t address = WAVE_START;
    for (unsigned i = 0; i < sizeof wave_lengths / sizeof wave_lengths[0]; ++i) {
        const uint16_t length = wave_lengths[i];
        memset(wave, SSG_PCM_LEVEL, length / 2u);
        memset(wave + length / 2u, (uint8_t)-SSG_PCM_LEVEL, length / 2u);
        ymu_status_t rc = ymu_ram_write(address, wave, length);
        if (rc != YMU_OK) { return rc; }
        rc = wave_descriptor(WAVE_DESC + i * 16u, address, length, 0u);
        if (rc != YMU_OK) { return rc; }
        address += length;
    }
    for (unsigned ch = 0; ch < SSG_CHANNELS; ++ch) {
        const ymu_status_t rc = wave_descriptor(MIXED_DESC + ch * 16u,
                                                opn.mixed_start + ch * MIXED_LENGTH, MIXED_LENGTH, 0u);
        if (rc != YMU_OK) { return rc; }
    }
    ymu_status_t rc = load_noise_waves();
    if (rc != YMU_OK || !opna) { return rc; }
    const uint16_t rim_start = opn.mixed_start + SSG_CHANNELS * MIXED_LENGTH;
    rc = ymu_ram_write(rim_start, opn_rim_pcm, sizeof opn_rim_pcm);
    if (rc != YMU_OK) { return rc; }
    return wave_descriptor(RIM_DESC, rim_start, OPN_RIM_SAMPLES, OPN_RIM_SAMPLES);
}

void opnma5_write(uint16_t address, uint8_t value, uint64_t ticks)
{
    const unsigned bank = address >> 8, reg = address & 255u, local = reg & 3u;
    uint8_t *regs = opn.regs[bank];
    if (!bank && reg == 0x28u) {
        const unsigned ch = (value & 3u) + ((value & 4u) ? 3u : 0u);
        if ((value & 3u) == 3u || ch >= opn.channels) { return; }
        const uint8_t keys = value >> 4;
        const uint8_t new_keys = keys & (uint8_t)~opn.keys[ch];
        if (new_keys && !opn.retrigger[ch]) { opn.key_start[ch] = ticks; }
        opn.retrigger[ch] |= new_keys;
        opn.keys[ch] = keys;
        opn.dirty |= (uint8_t)(1u << ch);
        return;
    }
    if (!bank && reg >= 0x2Du && reg <= 0x2Fu) {
        if (reg != 0x2Eu || opn.prescale == 6u) {
            opn.prescale = reg == 0x2Du ? 6u : reg == 0x2Eu ? 3u : 2u;
            update_clock();
        }
        return;
    }
    if ((reg & 0xF0u) == 0xA0u && local < 3u) {
        const unsigned group = (reg >> 3) & 1u;
        if (reg & 4u) { opn.high[group] = value & 63u; return; }
        const uint16_t frequency = (uint16_t)((opn.high[group] << 8) | value);
        if (!group) {
            const unsigned ch = 3u * bank + local;
            opn.frequency[ch] = frequency;
            opn.dirty |= (uint8_t)(1u << ch);
        } else if (!bank) {
            opn.special_frequency[local] = frequency;
            opn.dirty |= 1u << CH3;
        }
        return;
    }
    if (!bank && reg == 0x10u && opn.opna) { rhythm(value); return; }
    const uint8_t previous = regs[reg];
    if (!bank && reg == 13u) { opn.envelope_start = ticks; }
    else if (previous == value) { return; }
    if (reg >= 0xB0u && reg <= 0xB2u && ((regs[reg] ^ value) & 7u)) {
        const unsigned ch = 3u * bank + local;
        opn.retrigger[ch] |= opn.keys[ch];
    }
    regs[reg] = value;
    if (!bank && opn.opna) {
        if (reg == 0x11u) {
            for (unsigned i = 0; i < RHYTHM_PARTS; ++i) { update_rhythm_level(i, false); }
        } else if (reg >= 0x18u && reg < 0x18u + RHYTHM_PARTS) {
            update_rhythm_level(reg - 0x18u, ((previous ^ value) & 0xC0u) != 0u);
        }
    }
    if (!bank && reg <= 13u) { opn.ssg_dirty = true; }
    if (!bank && reg == 0x27u) { opn.dirty |= 1u << CH3; }
    if (!bank && reg == 0x29u) { opn.dirty |= 0x38u; }
    if (reg >= 0x30u && reg < 0xB8u && local < 3u) { opn.dirty |= (uint8_t)(1u << (3u * bank + local)); }
}

ymu_status_t opnma5_flush(uint64_t ticks, uint32_t wait_ticks)
{
    for (unsigned ch = 0; ch < opn.channels; ++ch) {
        if (!(opn.dirty & (1u << ch))) { continue; }
        /* VGM loggers can put a few ticks between key-on and the last
           patch writes. Gather that burst before latching the MA-5 patch. */
        if ((opn.keys[ch] & opn.retrigger[ch]) && wait_ticks &&
            ticks - opn.key_start[ch] + wait_ticks <= FM_SETUP_TICKS) { continue; }
        const ymu_status_t rc = flush_fm(ch);
        if (rc != YMU_OK) { return rc; }
        opn.retrigger[ch] = 0u;
        opn.dirty &= (uint8_t)~(1u << ch);
    }
    return flush_ssg(ticks);
}

void opnma5_stop(void)
{
    for (uint8_t slot = 0; slot < sizeof opn.fm / sizeof opn.fm[0]; ++slot) {
        if (opn.fm[slot].keys) {
            const uint8_t channel = slot == DEFEATED_PAIR_SLOT && opn.defeated_pair_active ? 5u :
                                    slot < FM_CHANNELS ? slot : slot < FAN_SLOT ? CH3 : slot - FAN_SLOT;
            ymu_note_off(slot, channel);
        }
    }
    for (uint8_t slot = 0; slot < sizeof opn.wt / sizeof opn.wt[0]; ++slot) {
        if (opn.wt[slot].gain) { ymu_wt_note_off(slot, ssg_channel(slot)); }
    }
    if (opn.opna) { rhythm(0xBFu); }
}
