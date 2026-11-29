// Spec for the zero capture-period heap overflow.
//
// These checks fail while a configuration can keep buffer_ms at 0 and the
// live callback still copies a full PortAudio period into the buffer sized
// from that value. They pass once loading rejects a buffer below 1 ms, or
// the callback sizes the destination from the frame count it actually
// receives before copying.
//
// Build and run with tests/run_zero_capture_period.sh. The binary must be
// built with AddressSanitizer; an out-of-bounds copy aborts the process.

#if defined(__has_feature)
#  if __has_feature(address_sanitizer)
#    define ZERO_CAPTURE_ASAN 1
#  endif
#endif
#if defined(__SANITIZE_ADDRESS__)
#  define ZERO_CAPTURE_ASAN 1
#endif
#ifndef ZERO_CAPTURE_ASAN
#error "build tests/zero_capture_period_test.cpp with -fsanitize=address"
#endif

#include "cfg.h"
#include "port_audio.h"
#include "butt.h"
#include "fl_funcs.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

extern "C" const char *__asan_default_options()
{
    return "detect_leaks=0:abort_on_error=1:halt_on_error=1";
}

bool record = false;
bool recording = false;
bool connected = false;
bool disconnect = false;
bool try_connect = false;
bool streaming = false;
bool song_timeout_running = false;
bool app_timeout_running = false;

int stream_socket = -1;
double kbytes_sent = 0;
double kbytes_written = 0;
unsigned int record_start_hour = 0;

sec_timer rec_timer;
sec_timer stream_timer;

lame_enc lame_stream;
lame_enc lame_rec;
vorbis_enc vorbis_stream;
vorbis_enc vorbis_rec;
opus_enc opus_stream;
opus_enc opus_rec;
flac_enc flac_rec;
aac_enc aac_stream;
aac_enc aac_rec;

extern pthread_mutex_t stream_mut, rec_mut;
extern pthread_cond_t stream_cond, rec_cond;

void print_info(const char *info, int info_type)
{
    fprintf(stderr, "info(%d): %s\n", info_type, info ? info : "");
}

void update_samplerates(void)
{
}

static int fail(const char *msg)
{
    fprintf(stderr, "FAIL: %s\n", msg);
    return 1;
}

static int write_config(const char *path, const char *codec, const char *buffer_line)
{
    FILE *f = fopen(path, "wb");
    if (f == NULL)
        return -1;

    fprintf(f,
            "[main]\n"
            "num_of_srv = 0\n"
            "num_of_icy = 0\n"
            "gain = 1.0\n"
            "connect_at_startup = 0\n"
            "\n"
            "[audio]\n"
            "device = 0\n"
            "samplerate = 44100\n"
            "bitrate = 128\n"
            "channel = 2\n"
            "codec = %s\n"
            "resample_mode = 0\n"
            "%s"
            "\n"
            "[record]\n"
            "bitrate = 192\n"
            "codec = %s\n"
            "start_rec = 0\n"
            "sync_to_hour = 0\n"
            "split_time = 0\n",
            codec, buffer_line, codec);
    fclose(f);
    return 0;
}

static int wait_for_callback(void)
{
    for (int i = 0; i < 100; i++)
    {
        if (pa_new_frames)
            return 1;
        Pa_Sleep(20);
    }
    return 0;
}

// Same order as main() after it has chosen the configuration path:
// snd_init, cfg_set_values(NULL), snd_open_stream.
static int open_loaded_config(int require_callback)
{
    if (snd_init() != 0)
        return fail("PortAudio init failed");

    if (cfg_set_values(NULL) != 0)
        return fail("cfg_set_values rejected a configuration that should load");

    fprintf(stderr, "loaded buffer_ms=%d samplerate=%d channels=%d dev_count=%d codec=%s\n",
            cfg.audio.buffer_ms, cfg.audio.samplerate, cfg.audio.channel,
            cfg.audio.dev_count, cfg.audio.codec ? cfg.audio.codec : "(null)");

    int opened = snd_open_stream();
    if (opened != 0)
        return fail("snd_open_stream failed");

    if (require_callback && !wait_for_callback())
        return fail("capture stream started but snd_callback did not run");

    return 0;
}

// buffer_ms of 0 is either rejected, or the callback runs without writing
// past the capture buffer. AddressSanitizer aborts the process on the copy
// while the bug is present, so this function does not return in that case.
static int expect_zero_buffer_is_safe(int opened)
{
    if (cfg.audio.buffer_ms >= 1)
    {
        if (opened != 0)
            return fail("buffer was raised to a positive period but the stream did not open");
        if (!wait_for_callback())
            return fail("positive period opened but snd_callback did not run");
        fprintf(stderr, "PASS: buffer_ms=%d and the callback copied inside the capture buffer\n",
                cfg.audio.buffer_ms);
        return 0;
    }

    if (opened != 0)
    {
        fprintf(stderr, "PASS: snd_open_stream refused buffer_ms=%d before copying\n",
                cfg.audio.buffer_ms);
        return 0;
    }

    if (!wait_for_callback())
        return fail("stream opened with buffer_ms < 1 but snd_callback did not run");

    fprintf(stderr, "PASS: callback ran for buffer_ms=%d without an out-of-bounds copy\n",
            cfg.audio.buffer_ms);
    return 0;
}

static int startup_with_buffer_line(const char *path, const char *codec, const char *buffer_line,
                                    int require_callback)
{
    if (write_config(path, codec, buffer_line) != 0)
        return fail("could not write configuration");

    cfg_path = (char *)path;
    return open_loaded_config(require_callback);
}

static int test_normal(const char *path)
{
    int rc = startup_with_buffer_line(path, "mp3", "buffer_ms = 50\n", 1);
    if (rc == 0)
        fprintf(stderr, "PASS: 50 ms capture period delivered a callback\n");
    return rc;
}

static int test_omitted(const char *path)
{
    int rc = startup_with_buffer_line(path, "mp3", "", 1);
    if (rc != 0)
        return rc;
    if (cfg.audio.buffer_ms != 50)
        return fail("omitted buffer_ms was not replaced with 50");
    fprintf(stderr, "PASS: omitted buffer_ms still defaults to 50\n");
    return 0;
}

static int test_startup_zero(const char *path)
{
    if (write_config(path, "mp3", "buffer_ms = 0\n") != 0)
        return fail("could not write configuration");

    cfg_path = (char *)path;
    if (snd_init() != 0)
        return fail("PortAudio init failed");

    int loaded = cfg_set_values(NULL);
    if (loaded != 0)
    {
        fprintf(stderr, "PASS: loading buffer_ms=0 was rejected\n");
        return 0;
    }

    fprintf(stderr, "loaded buffer_ms=%d samplerate=%d channels=%d dev_count=%d\n",
            cfg.audio.buffer_ms, cfg.audio.samplerate, cfg.audio.channel, cfg.audio.dev_count);

    if (cfg.audio.dev_count <= 0)
        return fail("no capture device, so the callback could not be reached");

    int opened = snd_open_stream();
    return expect_zero_buffer_is_safe(opened);
}

static int test_import_zero(const char *good_path, const char *zero_path)
{
    if (startup_with_buffer_line(good_path, "mp3", "buffer_ms = 50\n", 1) != 0)
        return 1;

    if (write_config(zero_path, "mp3", "buffer_ms = 0\n") != 0)
        return fail("could not write imported configuration");

    // button_cfg_import_cb loads the file, then snd_reinit(), which closes
    // and opens the device with the new buffer time. snd_reinit() discards
    // snd_open_stream()'s status, so a refused open shows up as an inactive
    // stream rather than a return code.
    int loaded = cfg_set_values((char *)zero_path);
    if (loaded != 0)
    {
        fprintf(stderr, "PASS: import of buffer_ms=0 was rejected\n");
        return 0;
    }

    fprintf(stderr, "imported buffer_ms=%d dev_count=%d\n",
            cfg.audio.buffer_ms, cfg.audio.dev_count);
    // The previous stream's callback can set pa_new_frames while it is
    // stopping. Forget that and wait long enough for the reopened stream
    // to deliver its own period before deciding the import was safe.
    pa_new_frames = 0;
    snd_reinit();
    pa_new_frames = 0;
    Pa_Sleep(500);

    extern PaStream *stream;
    int active = (stream != NULL && Pa_IsStreamActive(stream) == 1);
    if (!active)
    {
        if (cfg.audio.buffer_ms >= 1)
            return fail("import kept a positive buffer but did not start capture");
        fprintf(stderr, "PASS: import left capture stopped for buffer_ms=%d\n",
                cfg.audio.buffer_ms);
        return 0;
    }
    return expect_zero_buffer_is_safe(0);
}

static int test_streaming_zero(const char *path)
{
    if (write_config(path, "mp3", "buffer_ms = 0\n") != 0)
        return fail("could not write configuration");

    cfg_path = (char *)path;
    if (snd_init() != 0)
        return fail("PortAudio init failed");

    int loaded = cfg_set_values(NULL);
    if (loaded != 0)
    {
        fprintf(stderr, "PASS: loading buffer_ms=0 was rejected before streaming\n");
        return 0;
    }

    if (cfg.audio.dev_count <= 0)
        return fail("no capture device, so the callback could not be reached");

    // snd_start_stream() arms the condition before streaming is set. With
    // an mp3 codec the callback still copies into the capture buffer and
    // then hands the same period to the stream ring. Opus resampling is a
    // separate copy into stream_buf and is not part of this case: the
    // converter input is sized once from the initial 2048-frame default
    // and a normal 50 ms period already overruns that block.
    pthread_mutex_init(&stream_mut, NULL);
    pthread_mutex_init(&rec_mut, NULL);
    pthread_cond_init(&stream_cond, NULL);
    pthread_cond_init(&rec_cond, NULL);
    streaming = true;
    recording = true;

    fprintf(stderr, "loaded buffer_ms=%d codec=%s rec_codec=%s\n",
            cfg.audio.buffer_ms,
            cfg.audio.codec ? cfg.audio.codec : "(null)",
            cfg.rec.codec ? cfg.rec.codec : "(null)");

    int opened = snd_open_stream();
    int rc = expect_zero_buffer_is_safe(opened);
    streaming = false;
    recording = false;
    return rc;
}

int main(int argc, char **argv)
{
    if (argc != 2)
    {
        fprintf(stderr, "usage: %s normal|omitted|startup-zero|import-zero|streaming-zero\n", argv[0]);
        return 2;
    }

    const char *mode = argv[1];
    if (strcmp(mode, "normal") == 0)
        return test_normal("/tmp/butt-buffer-normal.cfg");
    if (strcmp(mode, "omitted") == 0)
        return test_omitted("/tmp/butt-buffer-omitted.cfg");
    if (strcmp(mode, "startup-zero") == 0)
        return test_startup_zero("/tmp/butt-buffer-zero.cfg");
    if (strcmp(mode, "import-zero") == 0)
        return test_import_zero("/tmp/butt-buffer-good.cfg", "/tmp/butt-buffer-import.cfg");
    if (strcmp(mode, "streaming-zero") == 0)
        return test_streaming_zero("/tmp/butt-buffer-stream.cfg");

    fprintf(stderr, "unknown mode %s\n", mode);
    return 2;
}
