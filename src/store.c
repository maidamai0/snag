/**
 * \file store.c
 * \brief Reads and writes the queue and settings files.
 */
#include "store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CONFIG_SUBDIR ".config"
#define CONFIG_APP "dlmanager"

/** Create one directory, ignoring "already there". */
static void mkdir_quiet(const char *path) {
    if (mkdir(path, 0700) != 0) { /* exists or unusable; the open below reports */ }
}

bool store_path(const char *name, char *out, size_t cap) {
    const char *home = getenv("HOME");
    if (!home) return false;
    char base[512];
    snprintf(base, sizeof base, "%s/" CONFIG_SUBDIR, home);
    mkdir_quiet(base);
    snprintf(base, sizeof base, "%s/" CONFIG_SUBDIR "/" CONFIG_APP, home);
    mkdir_quiet(base);
    snprintf(out, cap, "%s/%s", base, name);
    return true;
}

/** Replace tabs and newlines so a field stays on one line. */
static void clean_field(char *s) {
    for (; *s; s++)
        if (*s == '\t' || *s == '\n' || *s == '\r') *s = ' ';
}

/** Cut the first tab-separated field. Returns NULL when the line is spent. */
static char *field(char **p) {
    char *s = *p;
    if (!s) return NULL;
    char *tab = strchr(s, '\t');
    if (tab) {
        *tab = '\0';
        *p = tab + 1;
    } else {
        *p = NULL;
    }
    return s;
}

/** Read one line, or return false at end of file. Strips the newline. */
static bool read_line(FILE *f, char *buf, size_t cap) {
    if (!fgets(buf, (int)cap, f)) return false;
    buf[strcspn(buf, "\r\n")] = '\0';
    return true;
}

void store_settings_load(dl_settings *s) {
    snprintf(s->out_dir, sizeof s->out_dir, "~/Downloads");
    s->concurrency = 2;
    s->limit_bps = 0;
    s->theme = 2;

    char path[512];
    if (!store_path("settings.tsv", path, sizeof path)) return;
    FILE *f = fopen(path, "r");
    if (!f) return;

    char line[512];
    while (read_line(f, line, sizeof line)) {
        char *p = line;
        const char *key = field(&p);
        const char *val = field(&p);
        if (!key || !val) continue;
        if (strcmp(key, "out_dir") == 0) snprintf(s->out_dir, sizeof s->out_dir, "%s", val);
        else if (strcmp(key, "concurrency") == 0) {
            int v = atoi(val);
            s->concurrency = v < 1 ? 1 : v > 8 ? 8 : v;
        } else if (strcmp(key, "limit_bps") == 0) {
            double v = strtod(val, NULL);
            s->limit_bps = v > 0 ? v : 0;
        } else if (strcmp(key, "theme") == 0) {
            int v = strcmp(val, "light") == 0 ? 0
                  : strcmp(val, "dark") == 0 ? 1
                  : strcmp(val, "system") == 0 ? 2 : atoi(val);
            s->theme = v < 0 ? 2 : v > 2 ? 2 : v;
        }
    }
    fclose(f);
}

void store_settings_save(const dl_settings *s) {
    char path[512];
    if (!store_path("settings.tsv", path, sizeof path)) return;
    FILE *f = fopen(path, "w");
    if (!f) return;
    static const char *themes[] = { "light", "dark", "system" };
    int theme = s->theme < 0 ? 2 : s->theme > 2 ? 2 : s->theme;
    fprintf(f, "out_dir\t%s\n", s->out_dir);
    fprintf(f, "concurrency\t%d\n", s->concurrency);
    fprintf(f, "limit_bps\t%.0f\n", s->limit_bps);
    fprintf(f, "theme\t%s\n", themes[theme]);
    fclose(f);
}

void store_queue_load(job_list *list) {
    list->count = 0;
    list->done_count = 0;
    list->last_done_title[0] = '\0';

    char path[512];
    if (!store_path("queue.tsv", path, sizeof path)) return;
    FILE *f = fopen(path, "r");
    if (!f) return;

    char line[2048];
    while (list->count < DL_MAX_JOBS && read_line(f, line, sizeof line)) {
        char *p = line;
        const char *state = field(&p);
        const char *format = field(&p);
        const char *dir = field(&p);
        const char *url = field(&p);
        const char *title = field(&p);
        const char *out_path = field(&p);
        const char *part_path = field(&p);
        const char *done = field(&p);
        const char *size = field(&p);
        if (!state || !url) continue;

        job *j = &list->items[list->count++];
        memset(j, 0, sizeof *j);
        j->state = (job_state)atoi(state);
        /* A job that was mid-flight when the app closed cannot be resumed by
           signal: it has no child any more. Come back paused and restart it. */
        if (j->state == JOB_DOWNLOADING || j->state == JOB_MERGING || j->state == JOB_QUEUED)
            j->state = JOB_PAUSED;
        j->format = atoi(format ? format : "0");
        if (j->format < 0 || j->format > 2) j->format = 0;
        snprintf(j->dir, sizeof j->dir, "%s", dir ? dir : "~/Downloads");
        snprintf(j->url, sizeof j->url, "%s", url);
        dl_utf8_copy(j->title, sizeof j->title, title && *title ? title : url);
        if (out_path) snprintf(j->out_path, sizeof j->out_path, "%s", out_path);
        if (part_path) snprintf(j->part_path, sizeof j->part_path, "%s", part_path);
        j->done_bytes = done ? strtod(done, NULL) : 0;
        j->size_bytes = size ? strtod(size, NULL) : -1;
        j->eta_seconds = -1;
        if (j->state == JOB_DONE) j->progress = 1.0f;
    }
    fclose(f);
}

void store_queue_save(const job_list *list) {
    char path[512], tmp[540];
    if (!store_path("queue.tsv", path, sizeof path)) return;
    snprintf(tmp, sizeof tmp, "%s.tmp", path);

    FILE *f = fopen(tmp, "w");
    if (!f) return;
    for (int i = 0; i < list->count; i++) {
        const job *j = &list->items[i];
        char dir[256], title[160], out[384], part[384], url[384];
        snprintf(dir, sizeof dir, "%s", j->dir);
        dl_utf8_copy(title, sizeof title, j->title);
        snprintf(out, sizeof out, "%s", j->out_path);
        snprintf(part, sizeof part, "%s", j->part_path);
        snprintf(url, sizeof url, "%s", j->url);
        clean_field(dir);
        clean_field(title);
        clean_field(out);
        clean_field(part);
        clean_field(url);
        fprintf(f, "%d\t%d\t%s\t%s\t%s\t%s\t%s\t%.0f\t%.0f\n",
                (int)j->state, j->format, dir, url, title, out, part,
                j->done_bytes, j->size_bytes);
    }
    fclose(f);
    rename(tmp, path);
}
