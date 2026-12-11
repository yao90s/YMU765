#include "music_score.h"
#include "ymu765.h"
#include <string.h>

enum { ENGINE_VOICES = SCORE_VOICES / 2, PATCH_STRIDE = 32, PATCH_BYTES = 30 };
enum { DRUM_FIRST_KEY = 24, DRUM_LAST_KEY = 84 };

/* MA-5 ROM kit from Yamaha's M5_EmuSmw5. WT entries are sample rates in Hz.
 * FM entries are the fixed MIDI pitches of the percussion patches. */
static const uint16_t drum_tuning[] = {
       88,    29,    60,    36,    24,    18,    87, 16000, /* 24-31 */
       94,  9000,    39, 10000, 12000,    74, 19000,    99, /* 32-39 */
    23000,  8000, 15000, 10000, 14000, 12500, 15500, 15000, /* 40-47 */
    18000, 13200, 21000, 16000,  9000,   111,   109, 21000, /* 48-55 */
       84, 14000,    26, 18000,    43,    33,    76,    19, /* 56-63 */
       57,    51,    46,    77,    72,   100,   109,    50, /* 64-71 */
       48,    49,    48,    69,    73,    68,    80,    16, /* 72-79 */
       88,    88,    94,    76,    62                       /* 80-84 */
};

static uint16_t drum_wt_pitch(uint16_t rate)
{
    /* At the nominal score clock, BLOCK=5 and FNUM=0 play at 48 kHz. */
    const uint32_t phase = (rate * 32768u + YMU765_SCORE_RATE_HZ / 2u) / YMU765_SCORE_RATE_HZ;
    unsigned block = 0;
    while ((phase >> block) >= 2048u) { ++block; }
    return (uint16_t)((block << 10) | ((phase >> block) - 1024u));
}

static uint16_t mmf_drum_pitch(uint8_t key)
{
    static const uint16_t rate[] = {
        0x100u, 0, 0, 0, 0x1EAu, 0x0AAu, 0, 0x0D5u, 0x12Au, 0,
        0x14Au, 0x140u, 0x180u, 0x119u, 0, 0, 0, 0, 0, 0x1C0u
    };
    if (key < 36u || key > 55u || !rate[key - 36u]) { return 0x1400u; }
    uint16_t scale = rate[key - 36u];
    uint16_t block = 5;
    while (scale < 0x400u) { scale <<= 1; --block; }
    return (uint16_t)((block << 10) | (scale - 0x400u));
}

static void volume(const music_score_t *score, uint8_t channel)
{
    const score_channel_t *ch = &score->channels[channel];
    ymu_set_channel_volume(channel, (uint8_t)((ch->volume * ch->expression + 63) / 127));
}

void score_init(music_score_t *score)
{
    memset(score, 0, sizeof(*score));
    for (uint8_t channel = 0; channel < SCORE_CHANNELS; ++channel) {
        score->channels[channel].volume = 100;
        score->channels[channel].expression = 127;
        score->channels[channel].drum = channel == 9;
        volume(score, channel);
    }
}

static void release(music_score_t *score, unsigned slot)
{
    score_voice_t *voice = &score->voices[slot];
    if (slot < ENGINE_VOICES) { ymu_note_off((uint8_t)slot, voice->channel); }
    else { ymu_wt_note_off((uint8_t)(slot - ENGINE_VOICES), voice->channel); }
    voice->active = false;
}

static void end_note(music_score_t *score, unsigned slot)
{
    score_voice_t *voice = &score->voices[slot];
    if (score->channels[voice->channel].sustain) {
        voice->held = true;
        voice->off_us = UINT64_MAX;
    } else {
        release(score, slot);
    }
}

void score_stop(music_score_t *score)
{
    for (unsigned slot = 0; slot < SCORE_VOICES; ++slot) {
        if (score->voices[slot].active) { release(score, slot); }
    }
}

bool score_wait(music_score_t *score, music_player_t *player, uint64_t until)
{
    for (;;) {
        uint64_t earliest = UINT64_MAX;
        for (unsigned slot = 0; slot < SCORE_VOICES; ++slot) {
            const score_voice_t *voice = &score->voices[slot];
            if (voice->active && voice->off_us < earliest) { earliest = voice->off_us; }
        }
        if (earliest > until || earliest == UINT64_MAX) { break; }
        if (!music_wait(player, earliest)) { return false; }
        for (unsigned slot = 0; slot < SCORE_VOICES; ++slot) {
            if (score->voices[slot].active && score->voices[slot].off_us == earliest) { end_note(score, slot); }
        }
    }
    return music_wait(player, until);
}

static uint16_t patch_address(unsigned index)
{
    return (uint16_t)(YMU_RAM_BASE + index * PATCH_STRIDE);
}

static unsigned patch_index(const music_score_t *score, uint8_t msb, uint8_t lsb, uint8_t program)
{
    for (unsigned i = 0; i < score->patch_count; ++i) {
        const score_patch_t *patch = &score->patches[i];
        if (patch->bank_msb == msb && patch->bank_lsb == lsb && patch->program == program) { return i; }
    }
    return score->patch_count;
}

music_result_t score_patch(music_score_t *score, uint8_t msb, uint8_t lsb, uint8_t program,
                           const uint8_t *data)
{
    const unsigned index = patch_index(score, msb, lsb, program);
    if (index == SCORE_PATCHES) { return MUSIC_UNSUPPORTED; }
    const uint16_t addr = patch_address(index);
    uint8_t verify[PATCH_BYTES];
    if (ymu_ram_write(addr, data, PATCH_BYTES) != YMU_OK ||
        ymu_ram_read(addr, verify, PATCH_BYTES) != YMU_OK || memcmp(verify, data, PATCH_BYTES) != 0) {
        return MUSIC_CHIP_ERROR;
    }
    if (index == score->patch_count) { score->patches[score->patch_count++] = (score_patch_t){msb, lsb, program}; }
    return MUSIC_OK;
}

static unsigned oldest_voice(const music_score_t *score, uint8_t channel, uint8_t key)
{
    unsigned oldest = SCORE_VOICES;
    for (unsigned slot = 0; slot < SCORE_VOICES; ++slot) {
        const score_voice_t *voice = &score->voices[slot];
        if (voice->active && !voice->held && voice->channel == channel && voice->key == key &&
            (oldest == SCORE_VOICES || voice->age < score->voices[oldest].age)) { oldest = slot; }
    }
    return oldest;
}

static void start_note(music_score_t *score, uint8_t channel, uint8_t key, uint8_t velocity, uint64_t end)
{
    const score_channel_t *ch = &score->channels[channel];
    const bool gm_drum = ch->drum && score->gm_drums;
    uint16_t tuning = 0;
    if (gm_drum) {
        const unsigned drum_key = key < DRUM_FIRST_KEY ? DRUM_FIRST_KEY :
                                  key > DRUM_LAST_KEY ? DRUM_LAST_KEY : key;
        tuning = drum_tuning[drum_key - DRUM_FIRST_KEY];
    }
    const bool wavetable = ch->drum && (!gm_drum || tuning > 127u);
    const unsigned first = wavetable ? ENGINE_VOICES : 0;
    unsigned slot = first;
    for (unsigned i = first; i < first + ENGINE_VOICES; ++i) {
        if (!score->voices[i].active) { slot = i; break; }
        if (score->voices[i].age < score->voices[slot].age) { slot = i; }
    }
    if (score->voices[slot].active) { release(score, slot); }
    score->voices[slot] = (score_voice_t){end, ++score->age, channel, key, true, false};
    /* Keep the GM kit's velocity independent of the melodic voices' headroom. */
    const uint8_t gain = gm_drum ? velocity : (uint8_t)((velocity * 80u + 63u) / 127u);
    if (wavetable) {
        const uint16_t pitch = gm_drum ? drum_wt_pitch(tuning) : mmf_drum_pitch(key);
        ymu_wt_note_on((uint8_t)(slot - first), channel, ymu_drum_voice(key), pitch, gain);
    } else if (ch->drum) {
        ymu_note_on((uint8_t)slot, channel, ymu_drum_voice(key), (uint8_t)tuning, gain);
    } else {
        const unsigned patch = patch_index(score, ch->bank_msb, ch->bank_lsb, ch->program);
        const uint16_t voice = patch == score->patch_count ? ymu_melody_voice(ch->program) : (uint16_t)(patch_address(patch) >> 1);
        ymu_note_on((uint8_t)slot, channel, voice, key, gain);
    }
}

static void sustain(music_score_t *score, uint8_t channel, bool enabled)
{
    score->channels[channel].sustain = enabled;
    if (enabled) { return; }
    for (unsigned slot = 0; slot < SCORE_VOICES; ++slot) {
        const score_voice_t *voice = &score->voices[slot];
        if (voice->active && voice->held && voice->channel == channel) { release(score, slot); }
    }
}

static void control(music_score_t *score, uint8_t channel, uint8_t code, uint8_t value)
{
    score_channel_t *ch = &score->channels[channel];
    switch (code) {
    case 0: ch->bank_msb = value; break;
    case 7: ch->volume = value; volume(score, channel); break;
    case 10: ymu_set_channel_panpot(channel, value); break;
    case 11: ch->expression = value; volume(score, channel); break;
    case 32: ch->bank_lsb = value; break;
    case 64: sustain(score, channel, value >= 64); break;
    case 120:
    case 123:
        for (unsigned slot = 0; slot < SCORE_VOICES; ++slot) {
            const score_voice_t *voice = &score->voices[slot];
            if (voice->active && voice->channel == channel) {
                if (code == 120) { release(score, slot); }
                else { end_note(score, slot); }
            }
        }
        break;
    case 121:
        sustain(score, channel, false);
        ch->expression = 127;
        volume(score, channel);
        ymu_set_channel_bend(channel, YMU_BEND_UNITY);
        break;
    default: break;
    }
}

void score_message(music_score_t *score, music_player_t *player, uint8_t status,
                   uint8_t a, uint8_t b, uint64_t off_us)
{
    const uint8_t channel = status & 15;
    score_channel_t *ch = &score->channels[channel];
    const unsigned type = status & 0xF0;
    if (type == 0x80 || (type == 0x90 && b == 0)) {
        const unsigned slot = oldest_voice(score, channel, a);
        if (slot != SCORE_VOICES) { end_note(score, slot); }
        return;
    }
    switch (type) {
    case 0x90: start_note(score, channel, a, b, off_us); ++player->notes; break;
    case 0xB0: control(score, channel, a, b); break;
    case 0xC0:
        ch->program = a;
        ch->drum = ch->bank_msb == 0x7D || (channel == 9 && ch->bank_msb != 0x7C);
        break;
    case 0xE0: {
        const int bend = ((b << 7) | a) - 8192;
        const int slope = bend < 0 ? 112 : 125; /* Default MIDI range: two semitones. */
        ymu_set_channel_bend(channel, (uint16_t)(YMU_BEND_UNITY + bend * slope / 8192));
        break;
    }
    default: break;
    }
}
