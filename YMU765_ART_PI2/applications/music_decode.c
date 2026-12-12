#include "music_pcm.h"
#include <rtthread.h>
#include <stdio.h>
#include <unistd.h>

#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#define DR_MP3_NO_SIMD
#define DR_MP3_ONLY_MP3
/* Use one decoder refill block instead of the desktop default of four. */
#define DRMP3_DATA_CHUNK_SIZE 16384
#define DRMP3_ASSERT(condition) ((void)0)
#define DRMP3_MALLOC(size) rt_malloc(size)
#define DRMP3_REALLOC(ptr, size) rt_realloc(ptr, size)
#define DRMP3_FREE(ptr) rt_free(ptr)
#include "../third_party/dr_libs/dr_mp3.h"

#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_OGG
#define DR_FLAC_NO_SIMD
#define DRFLAC_ASSERT(condition) ((void)0)
#define DRFLAC_MALLOC(size) rt_malloc(size)
#define DRFLAC_REALLOC(ptr, size) rt_realloc(ptr, size)
#define DRFLAC_FREE(ptr) rt_free(ptr)
#include "../third_party/dr_libs/dr_flac.h"

music_result_t music_play_m4a(int fd, uint32_t size, music_player_t *player);

typedef struct {
    int fd;
    bool io_error;
} decoder_file_t;

static size_t decoder_read(void *context, void *buffer, size_t size)
{
    decoder_file_t *file = context;
    size_t total = 0;
    while (total < size) {
        const ssize_t count = read(file->fd, (uint8_t *)buffer + total, size - total);
        if (count < 0) { file->io_error = true; break; }
        if (count == 0) { break; }
        total += (size_t)count;
    }
    return total;
}

static drmp3_bool32 mp3_seek(void *context, int offset, drmp3_seek_origin origin)
{
    decoder_file_t *file = context;
    const int basis = origin == DRMP3_SEEK_SET ? SEEK_SET : origin == DRMP3_SEEK_CUR ? SEEK_CUR : SEEK_END;
    return lseek(file->fd, offset, basis) >= 0;
}

static drflac_bool32 flac_seek(void *context, int offset, drflac_seek_origin origin)
{
    decoder_file_t *file = context;
    const int basis = origin == DRFLAC_SEEK_SET ? SEEK_SET : origin == DRFLAC_SEEK_CUR ? SEEK_CUR : SEEK_END;
    return lseek(file->fd, offset, basis) >= 0;
}

static drmp3_bool32 mp3_tell(void *context, drmp3_int64 *position)
{
    decoder_file_t *file = context;
    const off_t offset = lseek(file->fd, 0, SEEK_CUR);
    if (offset < 0) { return false; }
    *position = offset;
    return true;
}

static music_result_t read_mp3(void *context, int16_t *pcm, unsigned frames, unsigned *decoded)
{
    drmp3 *mp3 = context;
    const decoder_file_t *file = mp3->pUserData;
    *decoded = (unsigned)drmp3_read_pcm_frames_s16(mp3, frames, pcm);
    if (file->io_error) { return MUSIC_IO_ERROR; }
    return mp3->mp3FrameChannels == mp3->channels && mp3->mp3FrameSampleRate == mp3->sampleRate ? MUSIC_OK : MUSIC_INVALID;
}

static music_result_t play_mp3(decoder_file_t *file, music_player_t *player)
{
    drmp3 *mp3 = rt_malloc(sizeof *mp3);
    if (!mp3) { return MUSIC_NO_MEMORY; }
    music_result_t result = MUSIC_INVALID;
    if (drmp3_init(mp3, decoder_read, mp3_seek, mp3_tell, NULL, file, NULL)) {
        const music_pcm_source_t source = {mp3, mp3->sampleRate, (uint16_t)mp3->channels, read_mp3};
        result = music_play_pcm(&source, player);
        drmp3_uninit(mp3);
    }
    rt_free(mp3);
    return file->io_error ? MUSIC_IO_ERROR : result;
}

typedef struct {
    decoder_file_t *file;
    drflac *decoder;
    uint64_t frames;
} flac_source_t;

static music_result_t read_flac(void *context, int16_t *pcm, unsigned frames, unsigned *decoded)
{
    flac_source_t *flac = context;
    *decoded = (unsigned)drflac_read_pcm_frames_s16(flac->decoder, frames, pcm);
    flac->frames += *decoded;
    if (flac->file->io_error) { return MUSIC_IO_ERROR; }
    if (*decoded < frames && flac->decoder->totalPCMFrameCount && flac->frames != flac->decoder->totalPCMFrameCount) {
        return MUSIC_INVALID;
    }
    return MUSIC_OK;
}

static music_result_t play_flac(decoder_file_t *file, music_player_t *player)
{
    /* Check STREAMINFO before allocating a decoder for a multichannel file. */
    uint8_t header[22];
    if (decoder_read(file, header, sizeof header) != sizeof header ||
        memcmp(header, "fLaC", 4) != 0 || (header[4] & 0x7Fu) != 0) {
        return file->io_error ? MUSIC_IO_ERROR : MUSIC_INVALID;
    }
    if (((header[20] >> 1) & 7u) > 1) { return MUSIC_UNSUPPORTED; }
    if (lseek(file->fd, 0, SEEK_SET) < 0) { return MUSIC_IO_ERROR; }
    drflac *decoder = drflac_open(decoder_read, flac_seek, NULL, file, NULL);
    if (!decoder) { return file->io_error ? MUSIC_IO_ERROR : MUSIC_INVALID; }
    flac_source_t flac = {.file = file, .decoder = decoder};
    const music_pcm_source_t source = {&flac, decoder->sampleRate, (uint16_t)decoder->channels, read_flac};
    const music_result_t result = music_play_pcm(&source, player);
    drflac_close(decoder);
    return result;
}

music_result_t music_play_audio(int fd, uint32_t size, music_audio_format_t format, music_player_t *player)
{
    decoder_file_t file = {.fd = fd};
    switch (format) {
    case MUSIC_AUDIO_WAV: return music_play_wav(fd, size, player);
    case MUSIC_AUDIO_MP3: return play_mp3(&file, player);
    case MUSIC_AUDIO_FLAC: return play_flac(&file, player);
    case MUSIC_AUDIO_M4A: return music_play_m4a(fd, size, player);
    case MUSIC_AUDIO_VGM: return music_play_vgm_file(fd, size, player);
    case MUSIC_AUDIO_S98: return music_play_s98_file(fd, size, player);
    default: return MUSIC_UNSUPPORTED;
    }
}
