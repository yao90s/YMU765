#include "music_pcm.h"
#include "../third_party/helix/libhelix-aac/aacdec.h"
#include <rtthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

enum { AAC_PACKET_BYTES = 4096, TABLE_BYTES = 512 };
#define MP4_TAG(a,b,c,d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

typedef struct {
    uint32_t type, data, end;
} mp4_box_t;

typedef struct {
    uint32_t offset, count, first, cached;
    uint8_t width, bytes[TABLE_BYTES];
} mp4_table_t;

typedef struct {
    int fd;
    uint32_t file_size, rate;
    uint16_t channels;
    bool io_error;
    HAACDecoder decoder;
    mp4_table_t sizes, chunks, groups;
    uint32_t frame, chunk, group, chunk_frames, fixed_size, sample_offset;
    uint32_t cache_start, cache_length;
    uint8_t cache[8192];
    uint8_t packet[AAC_PACKET_BYTES];
    int16_t samples[AAC_MAX_NSAMPS * AAC_MAX_NCHANS];
    unsigned output_pos, output_count;
} m4a_stream_t;

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static bool read_at(m4a_stream_t *stream, uint32_t offset, uint8_t *data, size_t size)
{
    if (offset > stream->file_size || size > stream->file_size - offset) { return false; }
    if (lseek(stream->fd, (off_t)offset, SEEK_SET) < 0) { stream->io_error = true; return false; }
    while (size) {
        const ssize_t count = read(stream->fd, data, size);
        if (count <= 0) { stream->io_error = true; return false; }
        size -= (size_t)count;
        data += count;
    }
    return true;
}

static bool next_box(m4a_stream_t *stream, uint32_t *position, uint32_t end, mp4_box_t *box)
{
    uint8_t header[8];
    const uint32_t start = *position;
    if (start > end || end - start < 8 || !read_at(stream, start, header, sizeof header)) { return false; }
    uint32_t size = be32(header);
    const uint32_t type = be32(header + 4);
    uint32_t head = 8;
    if (size == 1) {
        if (end - start < 16 || !read_at(stream, start + 8u, header, sizeof header) || be32(header) != 0) {
            return false;
        }
        size = be32(header + 4);
        head = 16;
    } else if (size == 0) {
        size = end - start;
    }
    if (size < head || size > end - start) { return false; }
    *position = start + size;
    *box = (mp4_box_t){type, start + head, *position};
    return true;
}

static bool find_box(m4a_stream_t *stream, mp4_box_t parent, uint32_t type, mp4_box_t *child)
{
    for (uint32_t offset = parent.data; next_box(stream, &offset, parent.end, child);) {
        if (child->type == type) { return true; }
    }
    return false;
}

static const uint8_t *find_descriptor(const uint8_t *p, const uint8_t *end, unsigned tag, size_t *length)
{
    while (p < end) {
        const unsigned id = *p++;
        uint32_t bytes = 0;
        uint8_t next;
        unsigned octets = 0;
        do {
            if (p == end || octets++ == 4u) { return NULL; }
            next = *p++;
            bytes = (bytes << 7) | (next & 0x7Fu);
        } while (next & 0x80u);
        if (bytes > (size_t)(end - p)) { return NULL; }
        if (id == tag) { *length = bytes; return p; }
        p += bytes;
    }
    return NULL;
}

static bool parse_config(m4a_stream_t *stream, mp4_box_t esds)
{
    uint8_t buffer[256];
    const uint32_t length = esds.end - esds.data;
    if (length < 4 || length > sizeof buffer || !read_at(stream, esds.data, buffer, length)) { return false; }
    size_t size;
    const uint8_t *es = find_descriptor(buffer + 4, buffer + length, 3, &size);
    if (!es || size < 3) { return false; }
    const unsigned flags = es[2];
    unsigned skip = 3u + ((flags & 0x80u) ? 2u : 0u);
    if (flags & 0x40u) {
        if (skip >= size) { return false; }
        skip += 1u + es[skip];
    }
    if (flags & 0x20u) { skip += 2u; }
    if (skip > size) { return false; }
    const uint8_t *config = find_descriptor(es + skip, es + size, 4, &size);
    if (!config || size < 13 || config[0] != 0x40u) { return false; }
    const uint8_t *asc = find_descriptor(config + 13, config + size, 5, &size);
    if (!asc || size < 2 || asc[0] >> 3 != 2u || (asc[1] & 6u)) { return false; }
    static const uint32_t rates[] = {96000,88200,64000,48000,44100,32000,24000,22050,16000,12000,11025,8000,7350};
    const unsigned index = ((asc[0] & 7u) << 1) | (asc[1] >> 7);
    stream->channels = (asc[1] >> 3) & 15u;
    if (index >= sizeof rates / sizeof rates[0] || stream->channels < 1 || stream->channels > 2) { return false; }
    stream->rate = rates[index];
    return true;
}

static bool set_table(mp4_table_t *table, mp4_box_t box, uint32_t head, uint32_t count, uint8_t width)
{
    if (box.end - box.data < head || count == 0 || count > (box.end - box.data - head) / width) { return false; }
    table->offset = box.data + head;
    table->count = count;
    table->width = width;
    return true;
}

static bool parse_tables(m4a_stream_t *stream, mp4_box_t stbl)
{
    mp4_box_t box;
    uint8_t data[12];
    if (!find_box(stream, stbl, MP4_TAG('s','t','s','z'), &box) || box.end - box.data < 12 ||
        !read_at(stream, box.data, data, 12)) { return false; }
    stream->fixed_size = be32(data + 4);
    if (stream->fixed_size) {
        stream->sizes.count = be32(data + 8);
        if (!stream->sizes.count || stream->fixed_size > AAC_PACKET_BYTES) { return false; }
    } else if (!set_table(&stream->sizes, box, 12, be32(data + 8), 4)) { return false; }

    if (!find_box(stream, stbl, MP4_TAG('s','t','s','c'), &box) || box.end - box.data < 8 ||
        !read_at(stream, box.data, data, 8) || !set_table(&stream->groups, box, 8, be32(data + 4), 12)) {
        return false;
    }
    uint8_t width = 4;
    if (!find_box(stream, stbl, MP4_TAG('s','t','c','o'), &box)) {
        if (!find_box(stream, stbl, MP4_TAG('c','o','6','4'), &box)) { return false; }
        width = 8;
    }
    return box.end - box.data >= 8 && read_at(stream, box.data, data, 8) &&
           set_table(&stream->chunks, box, 8, be32(data + 4), width);
}

static bool parse_m4a(m4a_stream_t *stream)
{
    const mp4_box_t file = {.end = stream->file_size};
    mp4_box_t moov;
    if (!find_box(stream, file, MP4_TAG('m','o','o','v'), &moov)) { return false; }
    mp4_box_t track;
    for (uint32_t offset = moov.data; next_box(stream, &offset, moov.end, &track);) {
        mp4_box_t mdia, minf, stbl, stsd, entry, esds;
        if (track.type != MP4_TAG('t','r','a','k') || !find_box(stream, track, MP4_TAG('m','d','i','a'), &mdia) ||
            !find_box(stream, mdia, MP4_TAG('m','i','n','f'), &minf) || !find_box(stream, minf, MP4_TAG('s','t','b','l'), &stbl) ||
            !find_box(stream, stbl, MP4_TAG('s','t','s','d'), &stsd) || stsd.end - stsd.data < 8) { continue; }
        uint32_t first = stsd.data + 8u;
        if (!next_box(stream, &first, stsd.end, &entry) || entry.type != MP4_TAG('m','p','4','a') || entry.end - entry.data < 28) {
            continue;
        }
        uint8_t version[2];
        if (!read_at(stream, entry.data + 8u, version, sizeof version) || version[0] || version[1] > 1) { continue; }
        const uint32_t sample_entry = 28u + version[1] * 16u;
        if (entry.end - entry.data < sample_entry) { continue; }
        entry.data += sample_entry;
        if (!find_box(stream, entry, MP4_TAG('e','s','d','s'), &esds)) {
            mp4_box_t wave;
            if (!find_box(stream, entry, MP4_TAG('w','a','v','e'), &wave) ||
                !find_box(stream, wave, MP4_TAG('e','s','d','s'), &esds)) { continue; }
        }
        if (parse_config(stream, esds)) { return parse_tables(stream, stbl); }
    }
    return false;
}

static const uint8_t *table_entry(m4a_stream_t *stream, mp4_table_t *table, uint32_t index)
{
    if (index >= table->count) { return NULL; }
    if (index < table->first || index - table->first >= table->cached) {
        const uint32_t available = table->count - index;
        const uint32_t capacity = TABLE_BYTES / table->width;
        table->cached = available < capacity ? available : capacity;
        if (!read_at(stream, table->offset + index * table->width, table->bytes, table->cached * table->width)) { return NULL; }
        table->first = index;
    }
    return table->bytes + (index - table->first) * table->width;
}

static bool next_chunk(m4a_stream_t *stream)
{
    if (stream->chunk >= stream->chunks.count) { return false; }
    const uint8_t *next = table_entry(stream, &stream->groups, stream->group);
    if (!next || be32(next) > stream->chunk + 1u) { return false; }
    if (stream->group + 1u < stream->groups.count) {
        next = table_entry(stream, &stream->groups, stream->group + 1u);
        if (!next || be32(next) < stream->chunk + 1u) { return false; }
        if (be32(next) == stream->chunk + 1u) { ++stream->group; }
    }
    next = table_entry(stream, &stream->groups, stream->group);
    if (!next || be32(next + 8) != 1) { return false; }
    stream->chunk_frames = be32(next + 4);
    if (stream->chunk_frames == 0) { return false; }
    next = table_entry(stream, &stream->chunks, stream->chunk++);
    if (!next || (stream->chunks.width == 8 && be32(next) != 0)) { return false; }
    stream->sample_offset = be32(next + stream->chunks.width - 4u);
    return true;
}

static bool decode_aac(m4a_stream_t *stream)
{
    if (stream->chunk_frames == 0 && !next_chunk(stream)) { return false; }
    uint32_t size = stream->fixed_size;
    if (!size) {
        const uint8_t *entry = table_entry(stream, &stream->sizes, stream->frame);
        if (!entry) { return false; }
        size = be32(entry);
    }
    const uint32_t offset = stream->sample_offset;
    if (size == 0 || size > sizeof stream->packet || offset > stream->file_size || size > stream->file_size - offset) {
        return false;
    }
    if (offset < stream->cache_start || offset - stream->cache_start > stream->cache_length ||
        size > stream->cache_length - (offset - stream->cache_start)) {
        stream->cache_start = offset;
        const uint32_t left = stream->file_size - offset;
        stream->cache_length = left < sizeof stream->cache ? left : sizeof stream->cache;
        if (!read_at(stream, offset, stream->cache, stream->cache_length)) { return false; }
    }
    memcpy(stream->packet, stream->cache + (offset - stream->cache_start), size);
    uint8_t *bytes = stream->packet;
    int left = (int)size;
    if (AACDecode(stream->decoder, &bytes, &left, stream->samples) != ERR_AAC_NONE) { return false; }
    AACFrameInfo info;
    AACGetLastFrameInfo(stream->decoder, &info);
    if (info.nChans != stream->channels || info.sampRateOut != (int)stream->rate ||
        info.outputSamps != AAC_MAX_NSAMPS * stream->channels) { return false; }
    stream->output_pos = 0;
    stream->output_count = AAC_MAX_NSAMPS;
    stream->sample_offset += size;
    --stream->chunk_frames;
    ++stream->frame;
    return true;
}

static music_result_t read_m4a(void *context, int16_t *pcm, unsigned frames, unsigned *decoded)
{
    m4a_stream_t *stream = context;
    *decoded = 0;
    while (*decoded < frames) {
        if (stream->output_pos == stream->output_count) {
            if (stream->frame >= stream->sizes.count) { break; }
            if (!decode_aac(stream)) { return stream->io_error ? MUSIC_IO_ERROR : MUSIC_INVALID; }
        }
        const unsigned available = stream->output_count - stream->output_pos;
        const unsigned take = available < frames - *decoded ? available : frames - *decoded;
        memcpy(pcm + *decoded * stream->channels, stream->samples + stream->output_pos * stream->channels,
               take * stream->channels * sizeof *pcm);
        *decoded += take;
        stream->output_pos += take;
    }
    return MUSIC_OK;
}

void *helix_malloc(int size)
{
    return size > 0 ? rt_malloc((size_t)size) : NULL;
}

void helix_free(void *ptr)
{
    rt_free(ptr);
}

music_result_t music_play_m4a(int fd, uint32_t size, music_player_t *player)
{
    m4a_stream_t *stream = rt_calloc(1, sizeof *stream);
    if (!stream) { return MUSIC_NO_MEMORY; }
    stream->fd = fd;
    stream->file_size = size;
    music_result_t result = MUSIC_UNSUPPORTED;
    if (parse_m4a(stream)) {
        stream->decoder = AACInitDecoder();
        if (stream->decoder) {
            AACFrameInfo config = {.nChans = stream->channels, .sampRateCore = (int)stream->rate, .profile = AAC_PROFILE_LC};
            if (AACSetRawBlockParams(stream->decoder, 0, &config) == ERR_AAC_NONE) {
                const music_pcm_source_t source = {stream, stream->rate, stream->channels, read_m4a};
                result = music_play_pcm(&source, player);
            }
            AACFreeDecoder(stream->decoder);
        } else {
            result = MUSIC_NO_MEMORY;
        }
    }
    if (stream->io_error) { result = MUSIC_IO_ERROR; }
    rt_free(stream);
    return result;
}
