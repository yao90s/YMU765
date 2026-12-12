#ifndef YMU_MUSIC_H
#define YMU_MUSIC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    MUSIC_OK, MUSIC_STOPPED, MUSIC_INVALID, MUSIC_UNSUPPORTED, MUSIC_NO_MEMORY, MUSIC_CHIP_ERROR,
    MUSIC_IO_ERROR, MUSIC_UNDERRUN
} music_result_t;

typedef enum {
    MUSIC_AUDIO_NONE, MUSIC_AUDIO_WAV, MUSIC_AUDIO_MP3, MUSIC_AUDIO_M4A, MUSIC_AUDIO_FLAC, MUSIC_AUDIO_VGM,
    MUSIC_AUDIO_S98
} music_audio_format_t;

typedef struct {
    bool (*wait)(void *context, uint64_t elapsed_us);
    void *context;
    uint32_t events;
    uint32_t notes;
    uint64_t elapsed_us;
    uint32_t sample_rate_hz;
    uint32_t source_rate_hz;
    uint16_t source_channels;
    uint8_t (*volume)(void);
    uint8_t applied_volume;
    bool output_enabled;
} music_player_t;

music_result_t music_play(const uint8_t *data, size_t size, music_player_t *player);
music_result_t music_play_wav(int fd, uint32_t size, music_player_t *player);
music_result_t music_play_vgm(const uint8_t *data, size_t size, music_player_t *player);
music_result_t music_play_vgm_file(int fd, uint32_t size, music_player_t *player);
music_result_t music_play_defeated_vgm_file(int fd, uint32_t size, music_player_t *player);
music_result_t music_play_s98(const uint8_t *data, size_t size, music_player_t *player);
music_result_t music_play_s98_file(int fd, uint32_t size, music_player_t *player);
music_result_t music_play_audio(int fd, uint32_t size, music_audio_format_t format, music_player_t *player);
void music_output_enable(music_player_t *player);
void music_output_update(music_player_t *player);
void music_output_disable(music_player_t *player);

#endif
