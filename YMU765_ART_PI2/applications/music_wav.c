#include "music_pcm.h"
#include <rtthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

enum {
    WAV_PCM = 1, WAV_FLOAT = 3, WAV_EXTENSIBLE = 0xFFFE,
    WAV_READ_BYTES = 16384, WAV_MAX_HZ = 384000, TF_SECTOR_BYTES = 512, MAX_FRAME_BYTES = 8
};

typedef struct {
    uint32_t rate, data_offset, data_bytes;
    uint16_t format, channels, bytes_per_sample, frame_bytes;
} wav_format_t;

typedef struct {
    int fd;
    wav_format_t format;
    uint32_t unread_bytes;
    size_t read_pos, read_end;
    uint8_t read_buffer[WAV_READ_BYTES + MAX_FRAME_BYTES - 1];
} wav_stream_t;

static uint16_t le16(const uint8_t *bytes)
{
    return (uint16_t)(bytes[0] | ((uint16_t)bytes[1] << 8));
}

static uint32_t le32(const uint8_t *bytes)
{
    return le16(bytes) | ((uint32_t)le16(bytes + 2) << 16);
}

static bool read_exact(int fd, uint8_t *dest, size_t size)
{
    while (size) {
        const ssize_t got = read(fd, dest, size);
        if (got <= 0) { return false; }
        dest += (size_t)got;
        size -= (size_t)got;
    }
    return true;
}

static music_result_t parse_format(wav_format_t *wav, const uint8_t *bytes, uint32_t length)
{
    wav->format = le16(bytes);
    wav->channels = le16(bytes + 2);
    wav->rate = le32(bytes + 4);
    wav->frame_bytes = le16(bytes + 12);
    const uint16_t bits = le16(bytes + 14);
    if (wav->format == WAV_EXTENSIBLE) {
        static const uint8_t subtype_tail[] = {0,0,0,0,0x10,0,0x80,0,0,0xAA,0,0x38,0x9B,0x71};
        if (length < 40 || le16(bytes + 16) < 22 || le16(bytes + 16) > length - 18u ||
            memcmp(bytes + 26, subtype_tail, sizeof subtype_tail) != 0) { return MUSIC_UNSUPPORTED; }
        wav->format = le16(bytes + 24);
        const uint16_t valid = le16(bytes + 18);
        if (valid == 0 || valid > bits || (wav->format == WAV_FLOAT && valid != 32)) { return MUSIC_INVALID; }
    }
    if (wav->channels < 1 || wav->channels > 2 || wav->rate == 0 || wav->rate > WAV_MAX_HZ) {
        return MUSIC_UNSUPPORTED;
    }
    if (wav->format == WAV_PCM) {
        if (bits != 8 && bits != 16 && bits != 24 && bits != 32) { return MUSIC_UNSUPPORTED; }
    } else if (wav->format != WAV_FLOAT || bits != 32) {
        return MUSIC_UNSUPPORTED;
    }
    wav->bytes_per_sample = bits / 8u;
    return wav->frame_bytes == wav->channels * wav->bytes_per_sample ? MUSIC_OK : MUSIC_INVALID;
}

static music_result_t parse_wav(int fd, uint32_t size, wav_format_t *wav)
{
    uint8_t bytes[40];
    if (size < 12 || size > INT32_MAX) { return MUSIC_INVALID; }
    if (!read_exact(fd, bytes, 12)) { return MUSIC_IO_ERROR; }
    if (memcmp(bytes, "RIFF", 4) != 0 || memcmp(bytes + 8, "WAVE", 4) != 0) { return MUSIC_UNSUPPORTED; }
    const uint32_t riff_length = le32(bytes + 4);
    if (riff_length < 4 || riff_length > size - 8u) { return MUSIC_INVALID; }
    const uint32_t end = riff_length + 8u;
    bool have_format = false;
    for (uint32_t offset = 12; end - offset >= 8u;) {
        if (lseek(fd, (off_t)offset, SEEK_SET) < 0 || !read_exact(fd, bytes, 8)) { return MUSIC_IO_ERROR; }
        const uint32_t length = le32(bytes + 4);
        offset += 8u;
        if (length > end - offset) { return MUSIC_INVALID; }
        if (!have_format && memcmp(bytes, "fmt ", 4) == 0) {
            if (length < 16) { return MUSIC_INVALID; }
            if (!read_exact(fd, bytes, length < sizeof bytes ? length : sizeof bytes)) { return MUSIC_IO_ERROR; }
            const music_result_t result = parse_format(wav, bytes, length);
            if (result != MUSIC_OK) { return result; }
            have_format = true;
        } else if (wav->data_offset == 0 && memcmp(bytes, "data", 4) == 0) {
            wav->data_offset = offset;
            wav->data_bytes = length;
        }
        if (have_format && wav->data_offset != 0) {
            return wav->data_bytes > 0 && wav->data_bytes % wav->frame_bytes == 0 ? MUSIC_OK : MUSIC_INVALID;
        }
        offset += length;
        if ((length & 1u) && offset < end) { ++offset; }
    }
    return MUSIC_INVALID;
}

static int16_t decode_sample(const wav_format_t *wav, const uint8_t *bytes)
{
    if (wav->format == WAV_FLOAT) {
        const uint32_t raw = le32(bytes);
        float value;
        memcpy(&value, &raw, sizeof value);
        if (value != value) { return 0; }
        if (value <= -1.0f) { return INT16_MIN; }
        if (value >= 1.0f) { return INT16_MAX; }
        return (int16_t)(value * INT16_MAX);
    }
    if (wav->bytes_per_sample == 1) { return (int16_t)(((int)bytes[0] - 128) * 256); }
    return (int16_t)le16(bytes + wav->bytes_per_sample - 2u);
}

static bool refill_input(wav_stream_t *stream)
{
    const size_t tail = stream->read_end - stream->read_pos;
    memmove(stream->read_buffer, stream->read_buffer + stream->read_pos, tail);
    /* End the first read at a sector boundary. Preserve split sample frames so
       all following full transfers can use aligned multi-sector reads. */
    const uint32_t offset = stream->format.data_offset + stream->format.data_bytes - stream->unread_bytes;
    const size_t aligned = WAV_READ_BYTES - offset % TF_SECTOR_BYTES;
    const size_t count = stream->unread_bytes < aligned ? stream->unread_bytes : aligned;
    if (count == 0 || !read_exact(stream->fd, stream->read_buffer + tail, count)) { return false; }
    stream->unread_bytes -= (uint32_t)count;
    stream->read_pos = 0;
    stream->read_end = tail + count;
    return true;
}

static music_result_t read_wav(void *context, int16_t *output, unsigned frames, unsigned *decoded)
{
    wav_stream_t *stream = context;
    const wav_format_t *wav = &stream->format;
    *decoded = 0;
    while (*decoded < frames) {
        unsigned available = (unsigned)((stream->read_end - stream->read_pos) / wav->frame_bytes);
        if (available == 0) {
            if (stream->unread_bytes == 0) { break; }
            if (!refill_input(stream)) { return MUSIC_IO_ERROR; }
            available = (unsigned)((stream->read_end - stream->read_pos) / wav->frame_bytes);
        }
        const unsigned take = available < frames - *decoded ? available : frames - *decoded;
        const uint8_t *sample = stream->read_buffer + stream->read_pos;
        for (unsigned i = 0; i < take * wav->channels; ++i) {
            *output++ = decode_sample(wav, sample);
            sample += wav->bytes_per_sample;
        }
        stream->read_pos += take * wav->frame_bytes;
        *decoded += take;
    }
    return MUSIC_OK;
}

music_result_t music_play_wav(int fd, uint32_t size, music_player_t *player)
{
    wav_format_t wav = {0};
    music_result_t result = parse_wav(fd, size, &wav);
    if (result != MUSIC_OK) { return result; }
    if (lseek(fd, (off_t)wav.data_offset, SEEK_SET) < 0) { return MUSIC_IO_ERROR; }
    wav_stream_t *stream = rt_calloc(1, sizeof *stream);
    if (!stream) { return MUSIC_NO_MEMORY; }
    stream->fd = fd;
    stream->format = wav;
    stream->unread_bytes = wav.data_bytes;
    const music_pcm_source_t source = {stream, wav.rate, wav.channels, read_wav};
    result = music_play_pcm(&source, player);
    rt_free(stream);
    return result;
}
