// Spec for the song-file watcher in src/FLTK/fl_timer_funcs.cpp.
//
// songfile_timer() reads one line and indexes len-2 / len-1 to strip a
// Windows newline. These tests call that function. They fail while a line
// shorter than two bytes still reads or writes before the stack buffer, and
// they pass once a trailing CR is removed only when the length is at least 2
// and a trailing LF only when the length is at least 1.
//
// Build and run: make -C tests test

#include "cfg.h"
#include "fl_funcs.h"
#include "fl_callbacks.h"
#include "fl_timer_funcs.h"

#include <sanitizer/asan_interface.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <unistd.h>
#include <sys/stat.h>

config_t cfg;
static bool g_in_timer = false;
static bool g_plant = false;
static char *g_song_buf = NULL;
static bool g_called = false;
static std::string g_seen;
static int g_before_m1 = -1;
static int g_before_m2 = -1;

static void remember_prefix(char *song) {
    g_before_m1 = static_cast<unsigned char>(song[-1]);
    g_before_m2 = static_cast<unsigned char>(song[-2]);
}

__attribute__((no_sanitize("address")))
static void plant_cr_before_buffer(char *song) {
    __asan_unpoison_memory_region(song - 2, 2);
    song[-2] = '\r';
    song[-1] = '\r';
}

__attribute__((no_sanitize("address")))
static void sample_prefix(char *song) {
    remember_prefix(song);
}

extern "C" char *__real_fgets(char *s, int n, FILE *stream);

extern "C" char *__wrap_fgets(char *s, int n, FILE *stream) {
    char *result = __real_fgets(s, n, stream);
    if (g_in_timer && n == 500) {
        g_song_buf = s;
        if (g_plant)
            plant_cr_before_buffer(s);
    }
    return result;
}

void print_info(const char *info, int info_type) {
    (void)info;
    (void)info_type;
}

void button_cfg_song_go_cb(void) {
    g_called = true;
    g_seen = cfg.main.song == NULL ? std::string() : std::string(cfg.main.song);
    if (g_plant && g_song_buf != NULL)
        sample_prefix(g_song_buf);
}

static std::string write_bytes(const std::string &bytes) {
    char path[] = "/tmp/butt-songfile-XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0) {
        std::perror("mkstemp");
        std::exit(2);
    }
    const char *data = bytes.data();
    std::size_t left = bytes.size();
    while (left > 0) {
        ssize_t n = ::write(fd, data, left);
        if (n < 0) {
            std::perror("write");
            std::exit(2);
        }
        data += n;
        left -= static_cast<std::size_t>(n);
    }
    if (close(fd) != 0) {
        std::perror("close");
        std::exit(2);
    }
    return path;
}

static int fail(const std::string &msg) {
    std::cerr << "FAIL: " << msg << "\n";
    return 1;
}

static int run(const char *name, const std::string &bytes, bool plant,
               bool expect_call, const char *expected_song) {
    std::string path = write_bytes(bytes);
    cfg.main.song_path = strdup(path.c_str());
    cfg.main.song = NULL;
    cfg.main.song_fd = NULL;
    g_in_timer = true;
    g_plant = plant;
    g_song_buf = NULL;
    g_called = false;
    g_seen.clear();
    g_before_m1 = -1;
    g_before_m2 = -1;

    songfile_timer(NULL);

    g_in_timer = false;
    unlink(path.c_str());
    free(cfg.main.song_path);
    cfg.main.song_path = NULL;

    if (plant) {
        if (g_song_buf == NULL)
            return fail(std::string(name) + ": watcher did not read the file");
        if (!g_called)
            return fail(std::string(name) + ": could not sample the bytes before the buffer");
        if (g_before_m1 != '\r' || g_before_m2 != '\r') {
            return fail(std::string(name) +
                        ": wrote before the stack buffer (bytes now " +
                        std::to_string(g_before_m2) + "," +
                        std::to_string(g_before_m1) + ")");
        }
    }
    if (expect_call != g_called) {
        return fail(std::string(name) + (g_called
            ? ": song update ran"
            : ": song update did not run"));
    }
    if (expect_call && g_seen != expected_song) {
        return fail(std::string(name) + ": song is [" + g_seen +
                    "] expected [" + expected_song + "]");
    }
    if (!expect_call && cfg.main.song != NULL)
        return fail(std::string(name) + ": song changed on an empty read");
    std::cout << "PASS " << name << "\n";
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 2) {
        std::cerr << "usage: songfile_short_line_test <case>\n";
        return 2;
    }
    const std::string name = argv[1];

    if (name == "long-lf")
        return run(name.c_str(), "Artist - Title\n", false, true, "Artist - Title");
    if (name == "long-crlf")
        return run(name.c_str(), "Artist - Title\r\n", false, true, "Artist - Title");
    if (name == "long-none")
        return run(name.c_str(), "Artist - Title", false, true, "Artist - Title");
    if (name == "boundary-lf")
        return run(name.c_str(), "A\n", false, true, "A");
    if (name == "boundary-crlf")
        return run(name.c_str(), "\r\n", false, true, "");
    if (name == "empty-read")
        return run(name.c_str(), "", false, false, "");

    if (name == "short-lf")
        return run(name.c_str(), "\n", false, true, "");
    if (name == "short-one")
        return run(name.c_str(), "Q", false, true, "Q");
    if (name == "short-cr")
        return run(name.c_str(), "\r", false, true, "\r");
    if (name == "short-nul-lf")
        return run(name.c_str(), std::string("\0\n", 2), false, true, "");
    if (name == "short-nul")
        return run(name.c_str(), std::string("\0", 1), false, true, "");

    if (name == "plant-long-lf")
        return run(name.c_str(), "Artist - Title\n", true, true, "Artist - Title");
    if (name == "plant-long-crlf")
        return run(name.c_str(), "Artist - Title\r\n", true, true, "Artist - Title");
    if (name == "plant-short-lf")
        return run(name.c_str(), "\n", true, true, "");
    if (name == "plant-short-one")
        return run(name.c_str(), "Q", true, true, "Q");
    if (name == "plant-short-cr")
        return run(name.c_str(), "\r", true, true, "\r");
    if (name == "plant-short-nul-lf")
        return run(name.c_str(), std::string("\0\n", 2), true, true, "");
    if (name == "plant-short-nul")
        return run(name.c_str(), std::string("\0", 1), true, true, "");

    std::cerr << "unknown case " << name << "\n";
    return 2;
}
