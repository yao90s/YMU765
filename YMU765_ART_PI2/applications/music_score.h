#ifndef YMU_MUSIC_SCORE_H
#define YMU_MUSIC_SCORE_H

#include "music.h"

typedef struct {
    const uint8_t *next;
    size_t left;
} music_reader_t;

static inline const uint8_t *music_take(music_reader_t *reader, size_t size)
{
    if (size > reader->left) { return NULL; }
    const uint8_t *start = reader->next;
    reader->next += size;
    reader->left -= size;
    return start;
}

static inline int music_byte(music_reader_t *reader)
{
    const uint8_t *byte = music_take(reader, 1u);
    return byte ? *byte : -1;
}

static inline uint32_t music_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

bool music_vlq(music_reader_t *reader, uint32_t *value);
bool music_wait(music_player_t *player, uint64_t elapsed_us);

enum { SCORE_CHANNELS = 16, SCORE_VOICES = 32, SCORE_PATCHES = 64 };

typedef struct {
    uint8_t program, bank_msb, bank_lsb, volume, expression;
    bool sustain, drum;
} score_channel_t;

typedef struct {
    uint64_t off_us;
    uint32_t age;
    uint8_t channel, key;
    bool active, held;
} score_voice_t;

typedef struct {
    uint8_t bank_msb, bank_lsb, program;
} score_patch_t;

typedef struct {
    score_channel_t channels[SCORE_CHANNELS];
    score_voice_t voices[SCORE_VOICES];
    score_patch_t patches[SCORE_PATCHES];
    unsigned patch_count;
    uint32_t age;
    bool gm_drums;
} music_score_t;

void score_init(music_score_t *score);
void score_stop(music_score_t *score);
bool score_wait(music_score_t *score, music_player_t *player, uint64_t until);
void score_message(music_score_t *score, music_player_t *player,
                   uint8_t status, uint8_t a, uint8_t b, uint64_t off_us);
music_result_t score_patch(music_score_t *score, uint8_t msb, uint8_t lsb, uint8_t program,
                           const uint8_t *data);
music_result_t music_mmf(music_reader_t file, music_player_t *player);

#endif
