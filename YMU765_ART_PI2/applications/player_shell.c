#include <rtthread.h>
#include <rtdevice.h>
#include <rtatomic.h>
#include <finsh.h>
#include <dfs.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include "music.h"

enum { MAX_FILE_BYTES = 256 * 1024, PATH_BYTES = 280, READ_BYTES = 4096, KEY_SAMPLE_MS = 10, KEY_STABLE_SAMPLES = 3 };
enum { PLAYER_IDLE, PLAYER_PLAYING, PLAYER_NEXT, PLAYER_STOP };

typedef struct {
    char path[PATH_BYTES];
    unsigned long first;
    bool directory;
} play_request_t;

static const char card[] = "/sdcard";
static struct rt_semaphore request;
static struct rt_timer key_timer;
static rt_base_t key_pin;
static bool key_last, key_stable;
static unsigned key_samples;
static rt_atomic_t state;
static rt_atomic_t volume_percent = 71;
static bool ready;
static play_request_t pending;

typedef struct {
    rt_tick_t start;
    bool started;
    music_player_t *player;
} playback_clock_t;

static bool card_mounted(void)
{
    struct statfs fs;
    return statfs(card, &fs) == 0;
}

static bool wait_for_event(void *context, uint64_t elapsed_us)
{
    playback_clock_t *clock = context;
    if (!clock->started) { clock->start = rt_tick_get(); clock->started = true; }
    const uint64_t ticks = (elapsed_us * RT_TICK_PER_SECOND + 999999u) / 1000000u;
    if (ticks > INT32_MAX) { return false; }
    while (rt_atomic_load(&state) == PLAYER_PLAYING) {
        music_output_update(clock->player);
        const rt_tick_t now = rt_tick_get() - clock->start;
        if (now >= ticks) { return true; }
        const rt_tick_t gap = (rt_tick_t)ticks - now;
        const rt_tick_t slice = (RT_TICK_PER_SECOND + 49u) / 50u;
        rt_thread_delay(gap < slice ? gap : slice);
    }
    return false;
}

static uint8_t playback_volume(void)
{
    return (uint8_t)((rt_atomic_load(&volume_percent) * 31u + 50u) / 100u);
}

static music_audio_format_t audio_format(const char *extension)
{
    if (!extension) { return MUSIC_AUDIO_NONE; }
    if (rt_strcasecmp(extension, ".wav") == 0) { return MUSIC_AUDIO_WAV; }
    if (rt_strcasecmp(extension, ".mp3") == 0) { return MUSIC_AUDIO_MP3; }
    if (rt_strcasecmp(extension, ".m4a") == 0) { return MUSIC_AUDIO_M4A; }
    if (rt_strcasecmp(extension, ".flac") == 0) { return MUSIC_AUDIO_FLAC; }
    if (rt_strcasecmp(extension, ".vgm") == 0) { return MUSIC_AUDIO_VGM; }
    if (rt_strcasecmp(extension, ".s98") == 0) { return MUSIC_AUDIO_S98; }
    return MUSIC_AUDIO_NONE;
}

static void playback_result(music_result_t result, const music_player_t *player)
{
    static const char *const results[] = {
        "Finished", "Stopped", "Invalid music data", "Unsupported music format or feature",
        "Insufficient memory", "YMU765 communication error", "TF read error", "PCM playback buffer underrun"
    };
    if (player->source_rate_hz) {
        rt_kprintf("%s. %u Hz -> %u Hz PCM16, %u ch, %u ms\n", results[result],
                   (unsigned)player->source_rate_hz, (unsigned)player->sample_rate_hz,
                   (unsigned)player->source_channels, (unsigned)(player->elapsed_us / 1000u));
    } else {
        rt_kprintf("%s. %u events, %u notes, %u ms, Fs=%u Hz\n", results[result], (unsigned)player->events,
                   (unsigned)player->notes, (unsigned)(player->elapsed_us / 1000u), (unsigned)player->sample_rate_hz);
    }
}

static bool play_file(const char *path)
{
    if (rt_atomic_load(&state) != PLAYER_PLAYING) { return true; }
    if (!card_mounted()) { rt_kprintf("TF card is not mounted at %s.\n", card); return false; }
    struct stat meta;
    if (stat(path, &meta) < 0 || !S_ISREG(meta.st_mode)) {
        rt_kprintf("Cannot open %s. Check the TF card and path.\n", path);
        return true;
    }
    const music_audio_format_t format = audio_format(strrchr(path, '.'));
    if (format && (meta.st_size < 8 || (uint64_t)meta.st_size > INT32_MAX)) {
        rt_kprintf("Invalid audio file size.\n");
        return true;
    }
    if (!format && (meta.st_size < 8 || meta.st_size > MAX_FILE_BYTES)) {
        rt_kprintf("Invalid file size (limit %u KiB).\n", (unsigned)(MAX_FILE_BYTES / 1024));
        return true;
    }
    const int fd = open(path, O_RDONLY, 0);
    if (fd < 0) { rt_kprintf("Cannot open %s.\n", path); return true; }
    playback_clock_t clock = {0};
    music_player_t player = {.wait = wait_for_event, .context = &clock, .volume = playback_volume};
    clock.player = &player;
    if (format) {
        rt_kprintf("Playing %s\n", path);
        const bool defeated = format == MUSIC_AUDIO_VGM &&
            rt_strcasecmp(path, "/sdcard/opna/ed4/10 We Mustn't Be Defeated!.vgm") == 0;
        const music_result_t result = defeated ? music_play_defeated_vgm_file(fd, (uint32_t)meta.st_size, &player)
                                               : music_play_audio(fd, (uint32_t)meta.st_size, format, &player);
        close(fd);
        playback_result(result, &player);
        return result != MUSIC_CHIP_ERROR;
    }
    const size_t size = (size_t)meta.st_size;
    uint8_t *data = rt_malloc(size);
    if (!data) {
        close(fd);
        rt_kprintf("Insufficient RAM for %u bytes.\n", (unsigned)size);
        return true;
    }
    size_t loaded = 0;
    while (loaded < size && rt_atomic_load(&state) == PLAYER_PLAYING) {
        const size_t remaining = size - loaded;
        const ssize_t count = read(fd, data + loaded, remaining < READ_BYTES ? remaining : READ_BYTES);
        if (count <= 0) { break; }
        loaded += (size_t)count;
    }
    close(fd);

    bool can_continue = true;
    if (rt_atomic_load(&state) != PLAYER_PLAYING) {
        rt_kprintf("Stopped.\n");
    } else if (loaded != size) {
        rt_kprintf("TF read failed at byte %u.\n", (unsigned)loaded);
    } else {
        rt_kprintf("Playing %s\n", path);
        const music_result_t result = music_play(data, size, &player);
        can_continue = result != MUSIC_CHIP_ERROR;
        playback_result(result, &player);
    }
    rt_free(data);
    return can_continue;
}

static bool song_entry(const struct dirent *entry);

static bool consume_next(void)
{
    rt_atomic_t expected = PLAYER_NEXT;
    return rt_atomic_compare_exchange_strong(&state, &expected, PLAYER_PLAYING);
}

static void play_directory(const char *directory, unsigned long first, const char *after)
{
    DIR *dir = opendir(directory);
    if (!dir) { rt_kprintf("Cannot open directory %s.\n", directory); return; }
    unsigned long number = 0;
    bool played = false;
    bool completed = true;
    struct dirent *entry;
    while (rt_atomic_load(&state) != PLAYER_STOP && (entry = readdir(dir)) != NULL) {
        if (!song_entry(entry)) { continue; }
        ++number;
        if (after) {
            if (rt_strcasecmp(after, entry->d_name) == 0) { after = NULL; }
            continue;
        }
        if (number < first) { continue; }
        char path[PATH_BYTES];
        if (rt_snprintf(path, sizeof path, "%s/%s", directory, entry->d_name) >= (int)sizeof path) {
            rt_kprintf("Skipping a path that is too long in %s.\n", directory);
            continue;
        }
        played = true;
        if (!play_file(path)) { completed = false; break; }
        if (consume_next()) { rt_kprintf("Next track.\n"); }
    }
    closedir(dir);
    if (completed && rt_atomic_load(&state) != PLAYER_STOP) {
        if (played) { rt_kprintf("End of directory %s.\n", directory); }
        else { rt_kprintf("No track available in %s at the requested position.\n", directory); }
    }
}

static void worker(void *parameter)
{
    (void)parameter;
    for (;;) {
        if (rt_sem_take(&request, RT_WAITING_FOREVER) != RT_EOK) { continue; }
        if (pending.directory) {
            play_directory(pending.path, pending.first, NULL);
        } else if (play_file(pending.path) && consume_next()) {
            const char *name = strrchr(pending.path, '/');
            char directory[PATH_BYTES];
            const size_t length = (size_t)(name - pending.path);
            memcpy(directory, pending.path, length);
            directory[length] = '\0';
            rt_kprintf("Next track.\n");
            play_directory(directory, 1, name + 1);
        }
        rt_atomic_store(&state, PLAYER_IDLE);
    }
}

static void request_next(void)
{
    rt_atomic_t expected = PLAYER_PLAYING;
    rt_atomic_compare_exchange_strong(&state, &expected, PLAYER_NEXT);
}

static void poll_key(void *parameter)
{
    (void)parameter;
    const bool pressed = rt_pin_read(key_pin) == PIN_LOW;
    if (pressed != key_last) { key_last = pressed; key_samples = 0; }
    if (key_samples < KEY_STABLE_SAMPLES && ++key_samples == KEY_STABLE_SAMPLES && pressed != key_stable) {
        key_stable = pressed;
        if (pressed) { request_next(); }
    }
}

void music_shell_init(void)
{
    if (rt_sem_init(&request, "song", 0, RT_IPC_FLAG_PRIO) != RT_EOK) { return; }
    rt_thread_t thread = rt_thread_create("player", worker, RT_NULL, 12 * 1024, 18, 10);
    if (!thread) { rt_sem_detach(&request); return; }
    ready = rt_thread_startup(thread) == RT_EOK;
    if (!ready) { rt_thread_delete(thread); rt_sem_detach(&request); return; }

    key_pin = rt_pin_get("PC.13");
    if (key_pin >= 0) {
        rt_pin_mode(key_pin, PIN_MODE_INPUT_PULLUP);
        key_last = key_stable = rt_pin_read(key_pin) == PIN_LOW;
        rt_timer_init(&key_timer, "next", poll_key, RT_NULL, rt_tick_from_millisecond(KEY_SAMPLE_MS),
                      RT_TIMER_FLAG_PERIODIC | RT_TIMER_FLAG_SOFT_TIMER);
        if (rt_timer_start(&key_timer) != RT_EOK) { rt_kprintf("Cannot start PC13 key timer.\n"); }
    } else {
        rt_kprintf("PC13 user key is unavailable.\n");
    }
    rt_kprintf("TF player ready: music_list, music_play, music_next, music_stop, music_volume\n");
}

static bool make_path(const char *name, char *output)
{
    char cwd[PATH_BYTES];
    if (strchr(name, '\\') || !getcwd(cwd, sizeof cwd)) { return false; }
    cwd[sizeof cwd - 1] = '\0';
    const char *base = strcmp(cwd, "/") == 0 ? card : cwd;
    char *path = dfs_normalize_path(base, name);
    if (!path) { return false; }
    const size_t prefix = sizeof(card) - 1;
    const size_t length = strlen(path);
    const bool valid = length >= prefix && length < PATH_BYTES && strncmp(path, card, prefix) == 0 &&
                       (path[prefix] == '\0' || path[prefix] == '/');
    if (valid) { memcpy(output, path, length + 1); }
    rt_free(path);
    return valid;
}

static int play_command(int argc, char **argv)
{
    if (argc > 2) {
        rt_kprintf("Usage: music_play [file | directory | @number]\n");
        return -1;
    }
    if (!ready) { rt_kprintf("Player is unavailable.\n"); return -1; }
    if (!card_mounted()) { rt_kprintf("TF card is not mounted at %s.\n", card); return -1; }
    const char *name = argc == 2 ? argv[1] : ".";
    play_request_t song = {{0}, 1, false};
    if (name[0] == '@') {
        char *end;
        song.first = strtoul(name + 1, &end, 10);
        if (name[1] < '1' || name[1] > '9' || *end || !make_path(".", song.path)) {
            rt_kprintf("Invalid song number or current directory. Run music_list.\n");
            return -1;
        }
        song.directory = true;
    } else {
        struct stat info;
        if (!make_path(name, song.path) || stat(song.path, &info) < 0) {
            rt_kprintf("Cannot find %s on the TF card.\n", name);
            return -1;
        }
        song.directory = S_ISDIR(info.st_mode);
        if (!song.directory && !S_ISREG(info.st_mode)) { return -1; }
    }
    rt_atomic_t expected = PLAYER_IDLE;
    if (!rt_atomic_compare_exchange_strong(&state, &expected, PLAYER_PLAYING)) {
        rt_kprintf("Playing or stopping. Run music_stop first.\n");
        return -1;
    }
    pending = song;
    rt_sem_release(&request);
    return 0;
}
MSH_CMD_EXPORT_ALIAS(play_command, music_play, Play a file or a directory or start at @number);

static int next_command(void)
{
    request_next();
    return 0;
}
MSH_CMD_EXPORT_ALIAS(next_command, music_next, Skip to the next track);

static int stop_command(void)
{
    rt_atomic_t expected = rt_atomic_load(&state);
    while (expected == PLAYER_PLAYING || expected == PLAYER_NEXT) {
        if (rt_atomic_compare_exchange_strong(&state, &expected, PLAYER_STOP)) { break; }
    }
    return 0;
}
MSH_CMD_EXPORT_ALIAS(stop_command, music_stop, Stop playback and clear the current queue);

static int volume_command(int argc, char **argv)
{
    if (argc == 2) {
        char *end;
        const unsigned long percent = strtoul(argv[1], &end, 10);
        if (argv[1][0] < '0' || argv[1][0] > '9' || *end || percent > 100) {
            rt_kprintf("Usage: music_volume [0-100]\n");
            return -1;
        }
        rt_atomic_store(&volume_percent, (rt_atomic_t)percent);
    } else if (argc != 1) {
        rt_kprintf("Usage: music_volume [0-100]\n");
        return -1;
    }
    rt_kprintf("Volume %u%%\n", (unsigned)rt_atomic_load(&volume_percent));
    return 0;
}
MSH_CMD_EXPORT_ALIAS(volume_command, music_volume, Get or set playback volume from 0 to 100);

static bool song_entry(const struct dirent *entry)
{
    if (entry->d_type == DT_DIR || !memchr(entry->d_name, '\0', sizeof entry->d_name)) { return false; }
    const char *dot = strrchr(entry->d_name, '.');
    if (!dot) { return false; }
    return audio_format(dot) || rt_strcasecmp(dot, ".mid") == 0 || rt_strcasecmp(dot, ".midi") == 0 ||
           rt_strcasecmp(dot, ".mmf") == 0;
}

static int list_command(int argc, char **argv)
{
    char path[PATH_BYTES];
    if (argc > 2 || !make_path(argc == 2 ? argv[1] : ".", path)) {
        rt_kprintf("Usage: music_list [directory under /sdcard]\n");
        return -1;
    }
    if (!card_mounted()) { rt_kprintf("TF card is not mounted at %s.\n", card); return -1; }
    DIR *dir = opendir(path);
    if (!dir) { rt_kprintf("Cannot list %s. Check TF card mount.\n", path); return -1; }
    unsigned count = 0;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (song_entry(entry)) { rt_kprintf("%u  %s\n", ++count, entry->d_name); }
    }
    closedir(dir);
    rt_kprintf("%u music files in %s\n", count, path);
    return 0;
}
MSH_CMD_EXPORT_ALIAS(list_command, music_list, List supported audio and score files from TF);
