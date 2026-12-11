#ifndef MUSIC_PCM_H
#define MUSIC_PCM_H

#include "music.h"

typedef struct {
    void *context;
    uint32_t rate;
    uint16_t channels;
    /* Return interleaved PCM16. A successful short read marks the end of the stream. */
    music_result_t (*read)(void *context, int16_t *pcm, unsigned frames, unsigned *decoded);
} music_pcm_source_t;

music_result_t music_play_pcm(const music_pcm_source_t *source, music_player_t *player);

#endif
