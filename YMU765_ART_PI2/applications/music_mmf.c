#include "music_score.h"
#include <stdlib.h>
#include <string.h>

enum { MAX_MMF_TRACKS = 8, MAX_EXPANDED = 192 * 1024, HUFFMAN_NODES = 511 };

typedef struct {
    music_reader_t bytes;
    unsigned cached, available;
    unsigned count;
    uint16_t children[HUFFMAN_NODES][2];
} huffman_t;

static int get_bit(huffman_t *source)
{
    if (!source->available) {
        const int byte = music_byte(&source->bytes);
        if (byte < 0) { return -1; }
        source->cached = (unsigned)byte;
        source->available = 8;
    }
    return (int)((source->cached >> --source->available) & 1u);
}

/* SMAF stores the Huffman tree in preorder: one bit distinguishes a branch
   from a leaf, followed by either its two children or an eight-bit symbol. */
static int get_node(huffman_t *source, unsigned depth)
{
    const int branch = get_bit(source);
    if (branch < 0 || depth > 64 || source->count >= HUFFMAN_NODES) { return -1; }
    const unsigned index = source->count++;
    if (branch == 0) {
        unsigned symbol = 0;
        for (unsigned i = 0; i < 8; ++i) {
            const int bit = get_bit(source);
            if (bit < 0) { return -1; }
            symbol = (symbol << 1) | (unsigned)bit;
        }
        source->children[index][0] = UINT16_MAX;
        source->children[index][1] = (uint16_t)symbol;
    } else {
        for (unsigned side = 0; side < 2; ++side) {
            const int child = get_node(source, depth + 1);
            if (child < 0) { return -1; }
            source->children[index][side] = (uint16_t)child;
        }
    }
    return (int)index;
}

static bool huffman_expand(music_reader_t compressed, uint8_t *output, size_t count)
{
    huffman_t source;
    source.bytes = compressed;
    source.available = 0;
    source.count = 0;
    if (get_node(&source, 0) < 0) { return false; }
    for (size_t i = 0; i < count; ++i) {
        unsigned node = 0;
        while (source.children[node][0] != UINT16_MAX) {
            const int bit = get_bit(&source);
            if (bit < 0) { return false; }
            node = source.children[node][bit];
        }
        output[i] = (uint8_t)source.children[node][1];
    }
    return true;
}

typedef struct {
    music_reader_t reader;
    uint8_t *expanded;
    uint64_t next_us;
    uint8_t format, duration_ms, gate_ms, channel_base;
    uint8_t velocity[SCORE_CHANNELS];
    int8_t octave[4];
} mmf_track_t;

static unsigned timebase(uint8_t code)
{
    static const unsigned short_times[] = {1, 2, 4, 5};
    static const unsigned long_times[] = {10, 20, 40, 50};
    if (code < 4) { return short_times[code]; }
    if (code >= 0x10 && code <= 0x13) { return long_times[code - 0x10]; }
    return 0;
}

static bool mmf_vlq(mmf_track_t *track, uint32_t *value)
{
    if (track->format != 0) { return music_vlq(&track->reader, value); }
    const int high = music_byte(&track->reader);
    if (high < 0) { return false; }
    if (high < 128) { *value = (uint32_t)high; return true; }
    const int low = music_byte(&track->reader);
    if (low < 0 || low >= 128) { return false; }
    *value = (uint32_t)(((high & 127) << 7) + low + 128);
    return true;
}

static bool mmf_next(mmf_track_t *track)
{
    if (!track->reader.left || (track->format == 0 && track->reader.left >= 4 &&
                                music_be32(track->reader.next) == 0)) {
        track->next_us = UINT64_MAX;
        return true;
    }
    uint32_t delta;
    if (!mmf_vlq(track, &delta) || !track->reader.left) { return false; }
    track->next_us += (uint64_t)delta * track->duration_ms * 1000u;
    return true;
}

static music_result_t read_setup(music_reader_t setup, unsigned format, music_score_t *score)
{
    while (setup.left) {
        int type = music_byte(&setup);
        if (format == 0 && type == 0xFF) { type = music_byte(&setup); }
        if (type != 0xF0) { return MUSIC_INVALID; }
        uint32_t size;
        if (format == 0) {
            int byte = music_byte(&setup);
            if (byte < 0) { return MUSIC_INVALID; }
            size = (uint32_t)byte;
        } else if (!music_vlq(&setup, &size)) { return MUSIC_INVALID; }
        const uint8_t *msg = music_take(&setup, size);
        if (!msg) { return MUSIC_INVALID; }
        /* MA-5 VM35 FM definitions contain 30 raw voice bytes after the bank,
           program and three descriptor bytes. Only this voice layout goes to RAM. */
        if (size == 42 && memcmp(msg, "\x43\x79\x07\x7f\x01", 5) == 0 && msg[41] == 0xF7) {
            const music_result_t result = score_patch(score, msg[5], msg[6], msg[7], msg + 11);
            if (result != MUSIC_OK) { return result; }
        }
    }
    return MUSIC_OK;
}

static music_result_t parse_track(music_reader_t track, mmf_track_t *sequence, unsigned index,
                                  music_score_t *score, size_t *expanded)
{
    const uint8_t *head = music_take(&track, 4);
    if (!head) { return MUSIC_INVALID; }
    sequence->format = head[0];
    if (head[0] > 2 || head[1] != 0 || (head[0] == 0 && index >= 4)) { return MUSIC_UNSUPPORTED; }
    sequence->duration_ms = (uint8_t)timebase(head[2]);
    sequence->gate_ms = (uint8_t)timebase(head[3]);
    sequence->channel_base = head[0] == 0 ? (uint8_t)(index * 4) : 0;
    const uint8_t *status = music_take(&track, head[0] == 0 ? 2 : 16);
    if (!status || !sequence->duration_ms || !sequence->gate_ms) { return MUSIC_INVALID; }
    memset(sequence->velocity, 64, sizeof(sequence->velocity));
    memset(sequence->octave, 4, sizeof(sequence->octave));
    if (head[0] == 0) {
        for (unsigned ch = 0; ch < 4; ++ch) { score->channels[sequence->channel_base + ch].drum = false; }
    }

    while (track.left) {
        const uint8_t *chunk = music_take(&track, 8);
        if (!chunk) { return MUSIC_INVALID; }
        const uint32_t size = music_be32(chunk + 4);
        const uint8_t *data = music_take(&track, size);
        if (!data) { return MUSIC_INVALID; }
        if (memcmp(chunk, "Mtsu", 4) == 0) {
            const music_result_t result = read_setup((music_reader_t){data, size}, head[0], score);
            if (result != MUSIC_OK) { return result; }
        } else if (memcmp(chunk, "Mtsq", 4) == 0) {
            if (sequence->reader.next) { return MUSIC_INVALID; }
            sequence->reader = (music_reader_t){data, size};
            if (head[0] == 1) {
                if (size < 5) { return MUSIC_INVALID; }
                const uint32_t length = music_be32(data);
                if (!length || length > MAX_EXPANDED - *expanded) { return MUSIC_UNSUPPORTED; }
                sequence->expanded = malloc(length);
                if (!sequence->expanded) { return MUSIC_NO_MEMORY; }
                if (!huffman_expand((music_reader_t){data + 4, size - 4}, sequence->expanded, length)) {
                    return MUSIC_INVALID;
                }
                sequence->reader = (music_reader_t){sequence->expanded, length};
                *expanded += length;
            }
        } else if (memcmp(chunk, "Mtsp", 4) == 0 || memcmp(chunk, "Mwa", 3) == 0) {
            return MUSIC_UNSUPPORTED;
        }
    }
    return sequence->reader.left && mmf_next(sequence) ? MUSIC_OK : MUSIC_INVALID;
}

static bool handy_event(mmf_track_t *track, music_score_t *score, music_player_t *player, int status)
{
    if (status == 0xFF) {
        const int message = music_byte(&track->reader);
        if (message == 0xF0) {
            const int size = music_byte(&track->reader);
            return size >= 0 && music_take(&track->reader, (size_t)size) != NULL;
        }
        return message >= 0;
    }
    if (status == 0) {
        const int command = music_byte(&track->reader);
        if (command < 0) { return false; }
        const uint8_t local = (uint8_t)(command >> 6);
        const uint8_t channel = track->channel_base + local;
        const uint8_t code = (uint8_t)(command & 15);
        if ((command & 0x30) == 0x30) {
            const int value = music_byte(&track->reader);
            if (value < 0) { return false; }
            if (code == 2) {
                if (value <= 4) { track->octave[local] = (int8_t)(4 + value); }
                else if (value >= 0x81 && value <= 0x84) { track->octave[local] = (int8_t)(0x84 - value); }
            } else if (value <= 127) {
                if (code == 0) { score_message(score, player, 0xC0 | channel, (uint8_t)value, 0, 0); }
                else if (code == 1 || code == 7 || code == 10 || code == 11) {
                    score_message(score, player, 0xB0 | channel, code == 1 ? 0 : code, (uint8_t)value, 0);
                }
            }
        } else if ((command & 0x30) == 0 && code >= 1 && code <= 14) {
            const uint8_t expression = code == 1 ? 0u : (uint8_t)(15 + code * 8);
            score_message(score, player, 0xB0 | channel, 11, expression, 0);
        }
        return true;
    }
    uint32_t gate;
    if (!mmf_vlq(track, &gate)) { return false; }
    const uint8_t local = (uint8_t)(status >> 6);
    const uint8_t channel = track->channel_base + local;
    int key = (((status >> 4) & 3) + track->octave[local] - 1) * 12 + (status & 15);
    if (key < 0) { key = 0; }
    if (key > 127) { key = 127; }
    if (gate) {
        score_message(score, player, 0x90 | channel, (uint8_t)key, 100,
                      track->next_us + (uint64_t)gate * track->gate_ms * 1000u);
    }
    return true;
}

static bool mobile_event(mmf_track_t *track, music_score_t *score, music_player_t *player, int status)
{
    const unsigned type = (unsigned)status & 0xF0;
    const unsigned channel = (unsigned)status & 15;
    if (status == 0xFF) {
        const int code = music_byte(&track->reader);
        if (code == 0x2F) { track->reader.left = 0; }
        return code >= 0;
    }
    if (status == 0xF0) {
        uint32_t size;
        return mmf_vlq(track, &size) && music_take(&track->reader, size) != NULL;
    }
    if (type < 0x80 || type > 0xE0) { return false; }
    const int a = music_byte(&track->reader);
    if (a < 0 || a >= 128) { return false; }
    if (type == 0x80 || type == 0x90) {
        if (type == 0x90) {
            const int velocity = music_byte(&track->reader);
            if (velocity < 0 || velocity >= 128) { return false; }
            track->velocity[channel] = (uint8_t)velocity;
        }
        uint32_t gate;
        if (!mmf_vlq(track, &gate)) { return false; }
        if (!gate) { return true; }
        score_message(score, player, (uint8_t)(0x90 | channel), (uint8_t)a, track->velocity[channel],
                      track->next_us + (uint64_t)gate * track->gate_ms * 1000u);
        return true;
    }
    const int b = type == 0xC0 || type == 0xD0 ? 0 : music_byte(&track->reader);
    if (b < 0 || b >= 128) { return false; }
    score_message(score, player, (uint8_t)status, (uint8_t)a, (uint8_t)b, UINT64_MAX);
    return true;
}

static music_result_t schedule(mmf_track_t *tracks, unsigned count, music_score_t *score, music_player_t *player)
{
    if (!count) { return MUSIC_UNSUPPORTED; }
    for (;;) {
        mmf_track_t *track = &tracks[0];
        for (unsigned i = 1; i < count; ++i) {
            if (tracks[i].next_us < track->next_us) { track = &tracks[i]; }
        }
        if (track->next_us == UINT64_MAX) { break; }
        if (!score_wait(score, player, track->next_us)) { return MUSIC_STOPPED; }
        const int status = music_byte(&track->reader);
        if (status < 0) { return MUSIC_INVALID; }
        const bool valid = track->format == 0 ? handy_event(track, score, player, status)
                                              : mobile_event(track, score, player, status);
        if (!valid || !mmf_next(track)) { return MUSIC_INVALID; }
        ++player->events;
    }
    uint64_t finish = player->elapsed_us;
    for (unsigned i = 0; i < SCORE_VOICES; ++i) {
        const score_voice_t *voice = &score->voices[i];
        if (voice->active && voice->off_us != UINT64_MAX && voice->off_us > finish) { finish = voice->off_us; }
    }
    return score_wait(score, player, finish + 180000u) ? MUSIC_OK : MUSIC_STOPPED;
}

music_result_t music_mmf(music_reader_t file, music_player_t *player)
{
    const uint8_t *head = music_take(&file, 8);
    const uint32_t size = music_be32(head + 4);
    if (size < 2 || size > file.left) { return MUSIC_INVALID; }
    file.left = size - 2; /* The top-level size includes the two-byte CRC. */
    mmf_track_t tracks[MAX_MMF_TRACKS] = {0};
    music_score_t score;
    score_init(&score);
    unsigned count = 0;
    size_t expanded = 0;
    music_result_t result = MUSIC_OK;
    while (file.left && result == MUSIC_OK) {
        const uint8_t *chunk = music_take(&file, 8);
        if (!chunk) { result = MUSIC_INVALID; break; }
        const uint32_t length = music_be32(chunk + 4);
        const uint8_t *data = music_take(&file, length);
        if (!data) { result = MUSIC_INVALID; break; }
        if (memcmp(chunk, "ATR", 3) == 0) { result = MUSIC_UNSUPPORTED; }
        else if (memcmp(chunk, "MTR", 3) == 0) {
            if (count == MAX_MMF_TRACKS) { result = MUSIC_UNSUPPORTED; break; }
            result = parse_track((music_reader_t){data, length}, &tracks[count], count, &score, &expanded);
            ++count;
        }
    }
    if (result == MUSIC_OK) { result = schedule(tracks, count, &score, player); }
    score_stop(&score);
    for (unsigned i = 0; i < count; ++i) { free(tracks[i].expanded); }
    return result;
}
