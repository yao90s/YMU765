#ifndef OPNA_ADPCM_H
#define OPNA_ADPCM_H

#include "music.h"
#include "ymu765.h"

enum {
    OPNA_ADPCM_RAM_BYTES = 256 * 1024,
    OPNA_ADPCM_RING_FRAMES = 512,
    OPNA_ADPCM_BLOCK_FRAMES = 128,
    OPNA_ADPCM_MIXER_CHANNEL = 7,
    OPNA_ADPCM_DESC_BASE = 0x57E0,
    OPNA_ADPCM_PCM_BASE = 0x5800
};

typedef struct opna_adpcm opna_adpcm_t;

opna_adpcm_t *opna_adpcm_create(uint32_t clock, uint32_t output_rate);
void opna_adpcm_destroy(opna_adpcm_t *adpcm);
music_result_t opna_adpcm_load(opna_adpcm_t *adpcm, uint32_t offset, const uint8_t *data, unsigned size);
music_result_t opna_adpcm_write(opna_adpcm_t *adpcm, uint16_t address, uint8_t value);
void opna_adpcm_render(opna_adpcm_t *adpcm, int16_t *left, int16_t *right, unsigned frames);

#endif
