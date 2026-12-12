#include "music_score.h"
#include "ymu765.h"
#include <string.h>

bool music_vlq(music_reader_t *reader, uint32_t *value)
{
    *value = 0;
    for (unsigned i = 0; i < 4; ++i) {
        int byte = music_byte(reader);
        if (byte < 0) { return false; }
        *value = (*value << 7) | (uint32_t)(byte & 127);
        if (byte < 128) { return true; }
    }
    return false;
}

bool music_wait(music_player_t *player, uint64_t elapsed_us)
{
    if (!player->wait(player->context, elapsed_us)) { return false; }
    player->elapsed_us = elapsed_us;
    return true;
}

void music_output_update(music_player_t *player)
{
    if (!player->output_enabled) { return; }
    const uint8_t level = player->volume ? player->volume() : 22u;
    if (level != player->applied_volume) {
        ymu_set_volume(level, level);
        player->applied_volume = level;
    }
}

void music_output_enable(music_player_t *player)
{
    player->applied_volume = UINT8_MAX;
    player->output_enabled = true;
    music_output_update(player);
}

void music_output_disable(music_player_t *player)
{
    player->output_enabled = false;
    ymu_set_volume(0, 0);
}

typedef struct {
    music_reader_t reader;
    uint64_t tick;
    uint8_t running;
} midi_track_t;

static bool midi_next(midi_track_t *track)
{
    uint32_t delta;
    if (!track->reader.left) { track->tick = UINT64_MAX; return true; }
    if (!music_vlq(&track->reader, &delta) || !track->reader.left) { return false; }
    track->tick += delta;
    return true;
}

static bool midi_event(midi_track_t *track, music_score_t *score, music_player_t *player, uint32_t *tempo)
{
    music_reader_t *reader = &track->reader;
    int status = *reader->next;
    if (status >= 0x80) { music_byte(reader); }
    else { status = track->running; }

    if (status >= 0x80 && status <= 0xEF) {
        track->running = (uint8_t)status;
        const int type = status & 0xF0;
        const int a = music_byte(reader);
        const int b = type == 0xC0 || type == 0xD0 ? 0 : music_byte(reader);
        if (a < 0 || a > 127 || b < 0 || b > 127) { return false; }
        score_message(score, player, (uint8_t)status, (uint8_t)a, (uint8_t)b, UINT64_MAX);
    } else {
        const int meta = status == 0xFF ? music_byte(reader) : -1;
        if (meta < 0 && status != 0xF0 && status != 0xF7) { return false; }
        uint32_t length;
        if (!music_vlq(reader, &length)) { return false; }
        const uint8_t *payload = music_take(reader, length);
        if (!payload) { return false; }
        if (meta == 0x2F) {
            if (length != 0) { return false; }
            reader->left = 0;
        } else if (meta == 0x51) {
            if (length != 3) { return false; }
            const uint32_t next = ((uint32_t)payload[0] << 16) | ((uint32_t)payload[1] << 8) | payload[2];
            if (next == 0) { return false; }
            *tempo = next;
        }
        if (meta < 0) { track->running = 0; }
    }
    return midi_next(track);
}

static music_result_t play_midi(music_reader_t file, music_player_t *player)
{
    enum { MAX_TRACKS = 64 };
    midi_track_t tracks[MAX_TRACKS] = {0};
    const uint8_t *chunk = music_take(&file, 8);
    if (!chunk) { return MUSIC_INVALID; }
    const uint32_t header_size = music_be32(chunk + 4);
    const uint8_t *head = music_take(&file, header_size);
    if (!head || header_size < 6) { return MUSIC_INVALID; }
    const unsigned type = (head[0] << 8) | head[1];
    const unsigned count = (head[2] << 8) | head[3];
    const unsigned division = (head[4] << 8) | head[5];
    if (type > 1 || count > MAX_TRACKS || (division & 0x8000)) { return MUSIC_UNSUPPORTED; }
    if (!count || !division || (type == 0 && count != 1)) { return MUSIC_INVALID; }
    for (unsigned i = 0; i < count;) {
        chunk = music_take(&file, 8);
        if (!chunk) { return MUSIC_INVALID; }
        const uint32_t length = music_be32(chunk + 4);
        const uint8_t *data = music_take(&file, length);
        if (!data) { return MUSIC_INVALID; }
        if (memcmp(chunk, "MTrk", 4) != 0) { continue; }
        tracks[i].reader = (music_reader_t){data, length};
        if (!midi_next(&tracks[i++])) { return MUSIC_INVALID; }
    }

    music_score_t score;
    score_init(&score);
    score.gm_drums = true;
    uint64_t prev_tick = 0, elapsed = 0, remainder = 0;
    uint32_t tempo = 500000;
    music_result_t result = MUSIC_OK;
    for (;;) {
        midi_track_t *next = &tracks[0];
        for (unsigned i = 1; i < count; ++i) {
            if (tracks[i].tick < next->tick) { next = &tracks[i]; }
        }
        if (next->tick == UINT64_MAX) { break; }
        const uint64_t scaled = (next->tick - prev_tick) * tempo + remainder;
        elapsed += scaled / division;
        remainder = scaled % division;
        prev_tick = next->tick;
        if (!score_wait(&score, player, elapsed)) { result = MUSIC_STOPPED; break; }
        if (!midi_event(next, &score, player, &tempo)) { result = MUSIC_INVALID; break; }
        ++player->events;
    }
    score_stop(&score);
    if (result == MUSIC_OK && !music_wait(player, elapsed + 180000u)) { result = MUSIC_STOPPED; }
    return result;
}

music_result_t music_play(const uint8_t *data, size_t size, music_player_t *player)
{
    if (size < 8) { return MUSIC_INVALID; }
    if (memcmp(data, "Vgm ", 4) == 0) { return music_play_vgm(data, size, player); }
    if (memcmp(data, "S98", 3) == 0) { return music_play_s98(data, size, player); }
    const bool midi = memcmp(data, "MThd", 4) == 0;
    const bool mmf = memcmp(data, "MMMD", 4) == 0;
    if (!midi && !mmf) { return MUSIC_UNSUPPORTED; }
    const uint32_t errors = ymu_err_count;
    if (ymu_init(YMU765_SCORE_RATE_HZ) != YMU_OK) { return MUSIC_CHIP_ERROR; }
    player->sample_rate_hz = ymu_sample_rate_hz();
    /* Scores use both engines for the built-in percussion kit. */
    ymu_ireg_write(YMU_IMD_SYNTH_MODE, YMU_SYNTH_FM16_WT);
    ymu_ireg_write(YMU_IMD_WT_VOL, 0x78u);
    if (ymu_ireg_read(YMU_IMD_SYNTH_MODE) != YMU_SYNTH_FM16_WT ||
        ymu_ireg_read(YMU_IMD_WT_VOL) != 0x78u) { return MUSIC_CHIP_ERROR; }
    music_output_enable(player);
    music_reader_t file = {data, size};
    const music_result_t result = midi ? play_midi(file, player) : music_mmf(file, player);
    music_output_disable(player);
    return result == MUSIC_OK && ymu_err_count != errors ? MUSIC_CHIP_ERROR : result;
}
