/* Spec tests for the recording-split crash.
 *
 * A configuration filename whose text after the last dot is a date token
 * (%Y %y %m %d %H %M %S, or a string those tokens are expanded out of) is
 * stored as-is by cfg_set_values. Starting a recording expands the token in
 * the path and creates that file. The next split searches the expanded path
 * for the old extension, misses, and passes insert_pos-1 to strinsrt.
 *
 * While that bug is present these tests exit non-zero. A fix must make them
 * exit zero without changing non-test code's observable split results:
 *
 *   - If the extension text is gone from the expanded path, the split must
 *     return without crashing, must leave the bytes of the current recording
 *     untouched, and must not create or delete any file.
 *   - If the extension is still present, the split must still create the
 *     next indexed name (current-name with "-1" inserted before the dot).
 *
 * The timer callback is invoked directly. button_record_cb schedules the
 * same callback, and button_rec_split_now_cb calls it with mode 0. Both
 * modes are covered. %i index handling at record start is a different path
 * and is not part of this bug.
 *
 * The callback must return. print_info() is safe here. fl_alert() waits for
 * a button and will time out this test; do not use it to refuse the split.
 *
 * Run: make -C tests test
 * One case: make -C tests test ARGS=split_now_extension_year
 */

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <FL/Fl_Text_Buffer.H>
#include <FL/Fl_Text_Display.H>
#include <FL/Fl_Value_Input.H>
#include <FL/fl_utf8.h>

#include "butt.h"
#include "cfg.h"
#include "fl_funcs.h"
#include "fl_timer_funcs.h"
#include "flgui.h"
#include "parseconfig.h"
#include "port_audio.h"
#include "strfuncs.h"
#include "util.h"

flgui *fl_g = NULL;
bool recording = false;
bool next_file = false;
FILE *next_fd = NULL;
config_t cfg;

static const char PAYLOAD[] = "RECORDING-DATA\n";

enum Expect {
    EXPECT_REFUSE = 0, /* extension removed by expansion: do not split */
    EXPECT_INDEX = 1,  /* extension still present: write name-1.ext */
    EXPECT_NOEXT = 2   /* filename has no extension: existing early return */
};

struct Case {
    const char *name;
    const char *filename;
    int mode; /* 0 = split-now, 1 = repeating timer */
    Expect expect;
};

static void die_setup(const char *what)
{
    fprintf(stderr, "setup failed: %s (%s)\n", what, strerror(errno));
    _exit(2);
}

/* Same record-field load as cfg_set_values() for a file that supplies them. */
static void load_record_settings(const char *cfg_path)
{
    if (cfg_parse_file(cfg_path) != 0)
        die_setup("cfg_parse_file");

    cfg.rec.bitrate = cfg_get_int("record", "bitrate");
    cfg.rec.start_rec = cfg_get_int("record", "start_rec");
    cfg.rec.sync_to_hour = cfg_get_int("record", "sync_to_hour");
    cfg.rec.split_time = cfg_get_int("record", "split_time");
    cfg.rec.codec = cfg_get_str("record", "codec");
    cfg.rec.filename = cfg_get_str("record", "filename");
    cfg.rec.folder = cfg_get_str("record", "folder");
    cfg.main.log_file = cfg_get_str("main", "log_file");
    if (cfg.main.log_file != NULL && cfg.main.log_file[0] == '\0')
        cfg.main.log_file = NULL;

    if (cfg.rec.filename == NULL || cfg.rec.folder == NULL || cfg.rec.split_time < 1)
        die_setup("record settings missing");
}

static void write_config(const char *dir, const char *filename)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/butt.cfg", dir);
    FILE *fp = fopen(path, "wb");
    if (fp == NULL)
        die_setup("fopen config");
    fprintf(fp,
            "[main]\n"
            "num_of_srv = 0\n"
            "num_of_icy = 0\n"
            "song_update = 0\n"
            "app_update = 0\n"
            "app_update_service = 0\n"
            "gain = 1.0\n"
            "connect_at_startup = 0\n"
            "log_file =\n"
            "\n"
            "[record]\n"
            "bitrate = 192\n"
            "codec = mp3\n"
            "start_rec = 0\n"
            "sync_to_hour = 0\n"
            "split_time = 1\n"
            "filename = %s\n"
            "folder = %s/\n",
            filename, dir);
    if (fclose(fp) != 0)
        die_setup("fclose config");
}

/* Widgets the split callback and print_info actually touch. The full flgui
   constructor builds every window; these are the real FLTK objects the
   callback reads. */
static void prepare_gui(double split_minutes)
{
    fl_g = (flgui *)calloc(1, sizeof(flgui));
    if (fl_g == NULL)
        die_setup("calloc flgui");
    fl_g->input_rec_split_time = new Fl_Value_Input(0, 0, 50, 20);
    fl_g->input_rec_split_time->value(split_minutes);
    fl_g->info_buffer = new Fl_Text_Buffer();
    fl_g->info_output = new Fl_Text_Display(0, 0, 200, 100);
    fl_g->info_output->buffer(fl_g->info_buffer);
}

/* button_record_cb builds path_fmt from the unexpanded folder+filename,
   expands a separate copy, and creates that file before the split timer
   can run. snd_start_rec sets recording. */
static char *start_recording_like_product(void)
{
    size_t n = strlen(cfg.rec.folder) + strlen(cfg.rec.filename) + 10;
    cfg.rec.path = (char *)malloc(n);
    if (cfg.rec.path == NULL)
        die_setup("malloc path");
    strcpy(cfg.rec.path, cfg.rec.folder);
    strcat(cfg.rec.path, cfg.rec.filename);
    cfg.rec.path_fmt = strdup(cfg.rec.path);
    if (cfg.rec.path_fmt == NULL)
        die_setup("strdup path_fmt");

    expand_string(&cfg.rec.path);

    FILE *fp = fl_fopen(cfg.rec.path, "wb");
    if (fp == NULL)
        die_setup("create recording");
    if (fwrite(PAYLOAD, 1, sizeof(PAYLOAD) - 1, fp) != sizeof(PAYLOAD) - 1)
        die_setup("write recording");
    if (fclose(fp) != 0)
        die_setup("close recording");

    recording = true;
    next_file = false;
    next_fd = NULL;
    return cfg.rec.path;
}

static int file_is(const char *path, const char *bytes, size_t len)
{
    FILE *fp = fopen(path, "rb");
    if (fp == NULL)
        return 0;
    char buf[128];
    size_t n = fread(buf, 1, sizeof(buf), fp);
    fclose(fp);
    return n == len && memcmp(buf, bytes, len) == 0;
}

static int count_entries(const char *dir)
{
    DIR *dp = opendir(dir);
    if (dp == NULL)
        die_setup("opendir");
    int n = 0;
    struct dirent *de;
    while ((de = readdir(dp)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0)
            continue;
        n++;
    }
    closedir(dp);
    return n;
}

static int has_entry(const char *dir, const char *base)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", dir, base);
    struct stat st;
    return stat(path, &st) == 0;
}

static void expect_indexed_name(const char *expanded, char *out, size_t out_len)
{
    const char *slash = strrchr(expanded, '/');
    const char *base = slash ? slash + 1 : expanded;
    const char *dot = strrchr(base, '.');
    if (dot == NULL)
        die_setup("index name has no dot");
    size_t prefix = (size_t)(dot - expanded);
    snprintf(out, out_len, "%.*s-1%s", (int)prefix, expanded, dot);
}

static void rm_tree(const char *dir)
{
    DIR *dp = opendir(dir);
    if (dp == NULL)
        return;
    struct dirent *de;
    while ((de = readdir(dp)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0)
            continue;
        char path[512];
        snprintf(path, sizeof(path), "%s/%s", dir, de->d_name);
        unlink(path);
    }
    closedir(dp);
    rmdir(dir);
}

static int run_case(const Case &c, const char *dir)
{
    /* Date tokens other than the year can roll between the two expansions.
       Starting just after a second boundary keeps %S stable for this test. */
    time_t now = time(NULL);
    struct tm *lt = localtime(&now);
    if (lt != NULL && lt->tm_sec >= 58)
        sleep(3);

    memset(&cfg, 0, sizeof(cfg));
    write_config(dir, c.filename);

    char cfg_path[512];
    snprintf(cfg_path, sizeof(cfg_path), "%s/butt.cfg", dir);
    load_record_settings(cfg_path);

    if (strcmp(cfg.rec.filename, c.filename) != 0) {
        fprintf(stderr, "%s: parser changed filename to [%s]\n", c.name, cfg.rec.filename);
        return 1;
    }

    prepare_gui((double)cfg.rec.split_time);
    char *expanded = start_recording_like_product();

    char note[512];
    snprintf(note, sizeof(note), "%s/expanded_name.txt", dir);
    FILE *np = fopen(note, "wb");
    if (np == NULL)
        die_setup("note");
    fputs(expanded, np);
    fclose(np);

    int before = count_entries(dir);
    char *ext = util_get_file_extension(cfg.rec.filename);
    int extension_in_expanded = (ext != NULL && strrstr(expanded, ext) != NULL);

    if (c.expect == EXPECT_REFUSE && extension_in_expanded) {
        fprintf(stderr, "%s: extension still present in %s, setup is wrong\n", c.name, expanded);
        return 1;
    }
    if (c.expect == EXPECT_INDEX && !extension_in_expanded) {
        fprintf(stderr, "%s: extension missing from %s, setup is wrong\n", c.name, expanded);
        return 1;
    }
    if (c.expect == EXPECT_NOEXT && ext != NULL) {
        fprintf(stderr, "%s: unexpected extension\n", c.name);
        return 1;
    }

    fflush(NULL);
    int mode = c.mode;
    split_recording_timer(&mode);

    if (!file_is(expanded, PAYLOAD, sizeof(PAYLOAD) - 1)) {
        fprintf(stderr, "%s: current recording was modified\n", c.name);
        return 1;
    }

    int after = count_entries(dir);
    if (c.expect == EXPECT_REFUSE || c.expect == EXPECT_NOEXT) {
        /* next_fd still holds the closed read handle from the existence
           check. The recording thread only switches files when next_file
           is set, which is what must not happen. */
        if (next_file != 0) {
            fprintf(stderr, "%s: split switched to a new file\n", c.name);
            return 1;
        }
        if (after != before) {
            fprintf(stderr, "%s: split created or removed a file (%d -> %d)\n",
                    c.name, before, after);
            return 1;
        }
        return 0;
    }

    char indexed[512];
    expect_indexed_name(expanded, indexed, sizeof(indexed));
    if (next_file != 1) {
        fprintf(stderr, "%s: next_file was not set\n", c.name);
        return 1;
    }
    if (!has_entry(dir, strrchr(indexed, '/') + 1)) {
        fprintf(stderr, "%s: missing indexed file %s\n", c.name, indexed);
        return 1;
    }
    struct stat st;
    if (stat(indexed, &st) != 0 || st.st_size != 0) {
        fprintf(stderr, "%s: indexed file should be a new empty recording\n", c.name);
        return 1;
    }
    if (after != before + 1) {
        fprintf(stderr, "%s: expected one new file, entries %d -> %d\n",
                c.name, before, after);
        return 1;
    }
    return 0;
}

static const Case CASES[] = {
    {"no_extension_returns", "nodot", 0, EXPECT_NOEXT},
    {"plain_extension_indexes", "episode.mp3", 0, EXPECT_INDEX},
    {"stem_date_token_indexes", "episode_%Y.mp3", 0, EXPECT_INDEX},
    {"date_token_before_extension_indexes", "episode.%Y.mp3", 1, EXPECT_INDEX},

    {"split_now_extension_year", "show.%Y", 0, EXPECT_REFUSE},
    {"timer_extension_year", "show.%Y", 1, EXPECT_REFUSE},
    {"extension_year_short", "show.%y", 0, EXPECT_REFUSE},
    {"extension_month", "show.%m", 0, EXPECT_REFUSE},
    {"extension_day", "show.%d", 0, EXPECT_REFUSE},
    {"extension_hour", "show.%H", 0, EXPECT_REFUSE},
    {"extension_minute", "show.%M", 0, EXPECT_REFUSE},
    {"extension_second", "show.%S", 0, EXPECT_REFUSE},
    {"extension_compound_date", "show.%Y%m%d", 0, EXPECT_REFUSE},
    {"extension_token_plus_literal", "show.x%Yz", 1, EXPECT_REFUSE},
};

int main(int argc, char **argv)
{
    const char *only = (argc > 1) ? argv[1] : NULL;
    int failed = 0;
    int ran = 0;
    int n = (int)(sizeof(CASES) / sizeof(CASES[0]));
    for (int i = 0; i < n; i++) {
        if (only != NULL && strcmp(only, CASES[i].name) != 0)
            continue;
        ran++;
        char tmpl[] = "/tmp/butt-split-XXXXXX";
        char *dir = mkdtemp(tmpl);
        if (dir == NULL) {
            perror("mkdtemp");
            return 2;
        }
        /* Keep the path after fork; mkdtemp wrote into this stack buffer. */
        char dir_keep[64];
        snprintf(dir_keep, sizeof(dir_keep), "%s", dir);

        fflush(NULL);
        pid_t pid = fork();
        if (pid < 0) {
            perror("fork");
            return 2;
        }
        if (pid == 0) {
            alarm(8);
            int rc = run_case(CASES[i], dir_keep);
            fflush(NULL);
            _exit(rc);
        }
        int status = 0;
        if (waitpid(pid, &status, 0) < 0) {
            perror("waitpid");
            return 2;
        }
        if (WIFSIGNALED(status)) {
            fprintf(stderr, "FAIL %s: child died with signal %d\n",
                    CASES[i].name, WTERMSIG(status));
            rm_tree(dir_keep);
            failed++;
            continue;
        }
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            fprintf(stderr, "FAIL %s: child exit %d\n",
                    CASES[i].name, WIFEXITED(status) ? WEXITSTATUS(status) : -1);
            rm_tree(dir_keep);
            failed++;
            continue;
        }
        printf("PASS %s\n", CASES[i].name);
        fflush(NULL);
        rm_tree(dir_keep);
    }
    if (ran == 0) {
        fprintf(stderr, "no test named %s\n", only ? only : "");
        return 2;
    }
    if (failed) {
        fprintf(stderr, "%d of %d split tests failed\n", failed, ran);
        return 1;
    }
    printf("all %d split tests passed\n", ran);
    return 0;
}
