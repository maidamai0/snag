/**
 * \file jobs.c
 * \brief The manager thread and the job table.
 *
 * Slots, not job indexes, own child processes. A row can be removed or
 * reordered while its child still runs; the slot finds the job again by id
 * when the child exits.
 */
#include "jobs.h"

#include <poll.h>
#include <sys/stat.h>
#include <time.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "store.h"
#include "ytdlp.h"

#define MAX_SLOTS 8
#define LINE_BUF 1024
#define TICK_US (50 * 1000)

static const dl_format formats[] = {
    { "1080p MP4", "bv*[height<=1080]+ba/b[height<=1080]/b", true },
    { "720p MP4", "bv*[height<=720]+ba/b[height<=720]/b", true },
    { "Audio only (m4a)", "ba[ext=m4a]/ba/b", false },
};

typedef struct {
    pid_t pid;              /**< 0 when the slot is free */
    int fd;
    int job_id;
    char linebuf[LINE_BUF];
    size_t linelen;
    double last_bytes;      /**< part file size at the last progress sample */
    double last_time;       /**< seconds at the last sample */
} child_slot;

static struct {
    pthread_mutex_t lock;
    job_list list;
    child_slot slots[MAX_SLOTS];
    pthread_t thread;
    bool started;
    bool quit;
    int next_id;
    dl_settings settings;
    bool dirty;             /**< something changed: write the files on this tick */
} gm;

const dl_format *jobs_formats(int *count) {
    if (count) *count = (int)(sizeof formats / sizeof formats[0]);
    return formats;
}

const char *job_state_label(job_state s) {
    switch (s) {
    case JOB_QUEUED: return "Queued";
    case JOB_DOWNLOADING: return "Downloading";
    case JOB_MERGING: return "Merging";
    case JOB_PAUSED: return "Paused";
    case JOB_DONE: return "Done";
    case JOB_FAILED: return "Error";
    }
    return "";
}

void job_log_add(job *j, const char *line) {
    if (j->log_count >= DL_LOG_LINES) {
        memmove(j->log[0], j->log[1], sizeof j->log[0] * (DL_LOG_LINES - 1));
        j->log_count = DL_LOG_LINES - 1;
    }
    snprintf(j->log[j->log_count], DL_LOG_LEN, "%s", line);
    j->log_count++;
}

void dl_utf8_copy(char *dst, size_t cap, const char *src) {
    if (cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t si = 0, di = 0;
    while (src[si] && di + 1 < cap) {
        unsigned char c = (unsigned char)src[si];
        if ((c & 0xC0) == 0x80) { si++; continue; }   /* stray continuation byte */
        size_t cl = c < 0x80 ? 1
                  : (c & 0xE0) == 0xC0 ? 2
                  : (c & 0xF0) == 0xE0 ? 3
                  : (c & 0xF8) == 0xF0 ? 4 : 1;
        bool ok = true;
        for (size_t k = 1; k < cl; k++)
            if (!src[si + k] || ((unsigned char)src[si + k] & 0xC0) != 0x80) { ok = false; break; }
        if (!ok) { si++; continue; }                   /* cut or invalid sequence */
        if (di + cl > cap - 1) break;
        for (size_t k = 0; k < cl; k++) dst[di + k] = src[si + k];
        di += cl;
        si += cl;
    }
    dst[di] = '\0';
}

/** Host part of a URL, for the subtitle line under a row. */
static void fill_source(job *j) {
    const char *s = strstr(j->url, "://");
    s = s ? s + 3 : j->url;
    const char *end = strchr(s, '/');
    size_t n = end ? (size_t)(end - s) : strlen(s);
    if (n > 48) n = 48;
    snprintf(j->source, sizeof j->source, "%.*s · %s",
             (int)n, s, formats[j->format].label);
}

/** FNV-1a hash of a url. */
static uint32_t url_hash(const char *s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) {
        h ^= (unsigned char)*s;
        h *= 16777619u;
    }
    return h;
}

void jobs_thumb_path(const char *url, char *out, size_t cap) {
    char name[64];
    snprintf(name, sizeof name, "thumb-%08x.png", (unsigned)url_hash(url));
    if (!store_path(name, out, cap)) out[0] = '\0';
}

/** Detached curl + ffmpeg children that fetch a thumbnail into the cache. */
#define MAX_THUMB_FETCH 8
static struct { pid_t pid; int job_id; int stage; } thumb_fetches[MAX_THUMB_FETCH];

/** Free fetch slot, or -1. */
static int thumb_slot(void) {
    for (int i = 0; i < MAX_THUMB_FETCH; i++)
        if (thumb_fetches[i].pid <= 0) return i;
    return -1;
}

/** Stage 2: turn the downloaded image into a 640 px wide PNG CUI can decode. */
static void start_thumb_convert(job *j) {
    int k = thumb_slot();
    if (k < 0) {
        char raw[560];
        snprintf(raw, sizeof raw, "%s.raw", j->thumb_path);
        unlink(raw);
        j->thumb_url[0] = '\0';
        return;
    }
    char raw[560], out[560];
    snprintf(raw, sizeof raw, "%s.raw", j->thumb_path);
    snprintf(out, sizeof out, "%s.conv.png", j->thumb_path);
    pid_t pid = fork();
    if (pid < 0) {
        unlink(raw);
        j->thumb_url[0] = '\0';
        return;
    }
    if (pid == 0) {
        execlp("ffmpeg", "ffmpeg", "-y", "-loglevel", "error", "-i", raw,
               "-vf", "scale=640:-2", "-frames:v", "1", out, (char *)NULL);
        _exit(127);
    }
    thumb_fetches[k].pid = pid;
    thumb_fetches[k].job_id = j->id;
    thumb_fetches[k].stage = 1;
}

/** Stage 1: download a job's thumbnail URL. Caller holds gm.lock. */
static void spawn_thumb_fetch(job *j) {
    if (!j->thumb_url[0] || !j->thumb_path[0]) return;
    if (access(j->thumb_path, R_OK) == 0) return;
    if (strchr(j->thumb_url, '\'') || strchr(j->thumb_path, '\'')) return;
    for (int i = 0; i < MAX_THUMB_FETCH; i++)
        if (thumb_fetches[i].pid > 0 && thumb_fetches[i].job_id == j->id) return;
    int k = thumb_slot();
    if (k < 0) return;

    char raw[560];
    snprintf(raw, sizeof raw, "%s.raw", j->thumb_path);
    pid_t pid = fork();
    if (pid < 0) return;
    if (pid == 0) {
        execlp("curl", "curl", "-fsSL", "--max-time", "30",
               "-o", raw, j->thumb_url, (char *)NULL);
        _exit(127);
    }
    thumb_fetches[k].pid = pid;
    thumb_fetches[k].job_id = j->id;
    thumb_fetches[k].stage = 0;
}

/** Find a job by id. Caller holds gm.lock. */
static job *find_job(int id) {
    for (int i = 0; i < gm.list.count; i++)
        if (gm.list.items[i].id == id) return &gm.list.items[i];
    return NULL;
}

/** Find the slot running a job. Caller holds gm.lock. */
static child_slot *find_slot(int job_id) {
    for (int i = 0; i < MAX_SLOTS; i++)
        if (gm.slots[i].pid > 0 && gm.slots[i].job_id == job_id) return &gm.slots[i];
    return NULL;
}

/** Seconds on a monotonic clock. */
static double now_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/** A free slot, or NULL when every slot is busy. Caller holds gm.lock. */
static child_slot *free_slot(void) {
    for (int i = 0; i < MAX_SLOTS; i++)
        if (gm.slots[i].pid == 0) return &gm.slots[i];
    return NULL;
}

/** Remove one row, keeping the order. Caller holds gm.lock. */
static void remove_at(int i) {
    if (i < 0 || i >= gm.list.count) return;
    memmove(&gm.list.items[i], &gm.list.items[i + 1],
            sizeof gm.list.items[0] * (size_t)(gm.list.count - i - 1));
    gm.list.count--;
}

/** Delete a job's part file and aria2 control file. */
static void drop_part(job *j) {
    if (!j->part_path[0]) return;
    unlink(j->part_path);
    char ctl[512];
    snprintf(ctl, sizeof ctl, "%s.aria2", j->part_path);
    unlink(ctl);
    j->part_path[0] = '\0';
}

/** True when another job is actively downloading the same url into the same dir.
 *  Two writers would clobber the same output files. Caller holds gm.lock. */
static bool duplicate_active(const job *self) {
    for (int i = 0; i < gm.list.count; i++) {
        const job *o = &gm.list.items[i];
        if (o->id == self->id) continue;
        if (o->state != JOB_DOWNLOADING && o->state != JOB_MERGING) continue;
        if (strcmp(o->url, self->url) == 0 && strcmp(o->dir, self->dir) == 0) return true;
    }
    return false;
}

/** Start queued jobs while there are free slots. Caller holds gm.lock. */
static void start_queued(void) {
    int active = 0;
    for (int i = 0; i < MAX_SLOTS; i++)
        if (gm.slots[i].pid > 0) active++;

    int max_active = gm.settings.concurrency;
    if (max_active < 1) max_active = 1;
    if (max_active > MAX_SLOTS) max_active = MAX_SLOTS;
    for (int i = 0; i < gm.list.count && active < max_active; i++) {
        job *j = &gm.list.items[i];
        if (j->state != JOB_QUEUED) continue;
        if (duplicate_active(j)) continue;
        child_slot *slot = free_slot();
        if (!slot) break;

        j->state = JOB_DOWNLOADING;
        j->progress = 0;
        j->speed = 0;
        j->eta_seconds = -1;
        j->error[0] = '\0';
        j->log_count = 0;

        child_proc cp = { 0, -1 };
        if (!ytdlp_spawn(j, gm.settings.limit_bps, &cp)) {
            snprintf(j->error, sizeof j->error, "could not start yt-dlp");
            j->state = JOB_FAILED;
            continue;
        }
        slot->pid = cp.pid;
        slot->fd = cp.fd;
        slot->job_id = j->id;
        slot->linelen = 0;
        slot->last_bytes = 0;
        slot->last_time = now_seconds();
        active++;
    }
}

/** Remove ANSI colour sequences, e.g. ESC [ 1 ; 3 1 m. */
static void strip_ansi(char *s) {
    char *out = s;
    for (char *p = s; *p; p++) {
        if (*p == '\x1b' && p[1] == '[') {
            p += 2;
            while (*p && *p != 'm') p++;
            if (!*p) break;
            continue;
        }
        *out++ = *p;
    }
    *out = '\0';
}

/** Record the message of an aria2c "  -> [File.cc:1] errorCode=N text" line. */
static void note_aria2_error(job *j, const char *line) {
    const char *ec = strstr(line, "errorCode=");
    if (!ec) return;
    ec = strchr(ec, ' ');
    if (!ec) return;
    while (*ec == ' ') ec++;
    if (*ec) snprintf(j->error, sizeof j->error, "%s", ec);
}

/** Dispatch one finished line for the job a slot belongs to. */
static void dispatch_line(child_slot *s) {
    s->linebuf[s->linelen] = '\0';
    s->linelen = 0;
    char *line = s->linebuf;
    if (!*line) return;

    job *j = find_job(s->job_id);
    if (!j) return;

    if (ytdlp_parse_line(j, line)) {
        char msg[DL_LOG_LEN];
        if (strncmp(line, "META\t", 5) == 0) {
            spawn_thumb_fetch(j);
            snprintf(msg, sizeof msg, "resolved: %s", j->title);
            job_log_add(j, msg);
        } else if (strncmp(line, "FINAL\t", 6) == 0) {
            snprintf(msg, sizeof msg, "saved: %s", j->out_path);
            job_log_add(j, msg);
        }
        return;
    }
    if (aria2_progress_line(j, line)) return;   /* aria2c readout: live progress */
    strip_ansi(line);
    if (strncmp(line, "ERROR:", 6) == 0) {
        const char *msg = line + 6;
        while (*msg == ' ') msg++;
        /* aria2c's own detail was logged just above; keep it over the
           unhelpful "aria2c exited with code N" wrapper */
        if (j->error[0] && strstr(msg, "aria2c exited with code")) {
            /* keep the specific message */
        } else {
            snprintf(j->error, sizeof j->error, "%s", msg);
        }
    } else if (strstr(line, " -> ")) note_aria2_error(j, line);
    job_log_add(j, line);
}

/** Read everything available on a slot's pipe. */
static void read_slot(child_slot *s) {
    char chunk[1024];
    for (;;) {
        ssize_t got = read(s->fd, chunk, sizeof chunk);
        if (got <= 0) break;
        for (ssize_t k = 0; k < got; k++) {
            char c = chunk[k];
            /* aria2c ends its readout line with a bare \r, our own lines with \n */
            if (c == '\n' || c == '\r') dispatch_line(s);
            else if (s->linelen + 1 < LINE_BUF) s->linebuf[s->linelen++] = c;
        }
    }
}

/** Read ready pipes without blocking. Caller holds gm.lock. */
static void poll_read(void) {
    struct pollfd fds[MAX_SLOTS];
    child_slot *owner[MAX_SLOTS];
    int n = 0;
    for (int i = 0; i < MAX_SLOTS; i++) {
        if (gm.slots[i].pid > 0 && gm.slots[i].fd >= 0) {
            fds[n].fd = gm.slots[i].fd;
            fds[n].events = POLLIN;
            fds[n].revents = 0;
            owner[n++] = &gm.slots[i];
        }
    }
    if (n == 0 || poll(fds, (nfds_t)n, 0) <= 0) return;
    for (int k = 0; k < n; k++)
        if (fds[k].revents & (POLLIN | POLLHUP)) read_slot(owner[k]);
}

/** Mark a job finished from its child's exit status. Caller holds gm.lock. */
static void finish_slot(child_slot *s, int status) {
    if (s->linelen > 0) dispatch_line(s);
    if (s->fd >= 0) close(s->fd);
    int job_id = s->job_id;
    s->pid = 0;
    s->fd = -1;
    s->job_id = -1;

    job *j = find_job(job_id);
    if (!j) return;                       /* row was cancelled while running */

    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
        j->state = JOB_DONE;
        j->progress = 1.0f;
        j->error[0] = '\0';          /* transient aria2c retries leave text */
        gm.list.done_count++;
        snprintf(gm.list.last_done_title, sizeof gm.list.last_done_title, "%s", j->title);
    } else {
        j->state = JOB_FAILED;
        if (!j->error[0])
            snprintf(j->error, sizeof j->error, "yt-dlp exited with code %d",
                     WIFEXITED(status) ? WEXITSTATUS(status) : -1);
    }
    j->speed = 0;
    j->eta_seconds = -1;
}

/** Reap exited children. Caller holds gm.lock. */
static void reap(void) {
    for (;;) {
        int status = 0;
        pid_t pid = waitpid(-1, &status, WNOHANG);
        if (pid <= 0) break;
        bool thumb_child = false;
        for (int t = 0; t < MAX_THUMB_FETCH; t++) {
            if (thumb_fetches[t].pid != pid) continue;
            int job_id = thumb_fetches[t].job_id;
            int stage = thumb_fetches[t].stage;
            thumb_fetches[t].pid = 0;
            thumb_fetches[t].job_id = -1;
            thumb_child = true;
            job *tj = find_job(job_id);
            if (!tj) break;
            char raw[560], out[560];
            snprintf(raw, sizeof raw, "%s.raw", tj->thumb_path);
            snprintf(out, sizeof out, "%s.conv.png", tj->thumb_path);
            bool ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
            if (stage == 0 && ok) {
                start_thumb_convert(tj);
            } else if (stage == 1 && ok) {
                rename(out, tj->thumb_path);
                unlink(raw);
                tj->thumb_url[0] = '\0';   /* fetch over: stop the UI polling */
            } else {
                unlink(raw);
                unlink(out);
                tj->thumb_url[0] = '\0';
            }
            break;
        }
        if (thumb_child) continue;
        for (int i = 0; i < MAX_SLOTS; i++) {
            if (gm.slots[i].pid != pid) continue;
            read_slot(&gm.slots[i]);
            finish_slot(&gm.slots[i], status);
            break;
        }
    }
}

/**
 * Sample the size of each running job's part file. aria2c block-buffers its
 * console readout when piped, so yt-dlp gets no progress events during the
 * transfer; the part file on disk is the one live source of truth.
 */
static void poll_progress(void) {
    double now = now_seconds();
    for (int i = 0; i < MAX_SLOTS; i++) {
        child_slot *s = &gm.slots[i];
        if (s->pid == 0) continue;
        job *j = find_job(s->job_id);
        if (!j || !j->part_path[0]) continue;
        if (j->state != JOB_DOWNLOADING && j->state != JOB_MERGING) continue;

        struct stat st;
        if (stat(j->part_path, &st) != 0) continue;
        double bytes = (double)st.st_size;
        double dt = now - s->last_time;
        if (dt > 0.15) {
            double delta = bytes - s->last_bytes;
            if (delta > 0) {
                double inst = delta / dt;
                j->speed = j->speed > 0 ? j->speed * 0.6 + inst * 0.4 : inst;
            } else {
                j->speed *= 0.5;
                if (j->speed < 1024) j->speed = 0;
            }
            s->last_bytes = bytes;
            s->last_time = now;
        }
        if (bytes > 0) j->done_bytes = bytes;
        if (j->size_bytes > 0) {
            float f = (float)(j->done_bytes / j->size_bytes);
            j->progress = f < 0 ? 0 : f > 1 ? 1 : f;
        }
        if (j->speed > 1 && j->size_bytes > j->done_bytes)
            j->eta_seconds = (int)((j->size_bytes - j->done_bytes) / j->speed);
        else
            j->eta_seconds = -1;
    }
}

static void *manager_main(void *arg) {
    (void)arg;
    int ticks = 0;
    for (;;) {
        pthread_mutex_lock(&gm.lock);
        if (!gm.quit) {
            start_queued();
            poll_read();
            reap();
            if (++ticks % 4 == 0) poll_progress();   /* every 200 ms */
            if (gm.dirty) {                          /* one writer: this thread */
                store_queue_save(&gm.list);
                store_settings_save(&gm.settings);
                gm.dirty = false;
            }
        }
        bool quit = gm.quit;
        pthread_mutex_unlock(&gm.lock);
        if (quit) break;
        usleep(TICK_US);
    }
    return NULL;
}

void jobs_init(void) {
    pthread_mutex_init(&gm.lock, NULL);
    for (int i = 0; i < MAX_SLOTS; i++) {
        gm.slots[i].pid = 0;
        gm.slots[i].fd = -1;
        gm.slots[i].job_id = -1;
    }
    for (int i = 0; i < MAX_THUMB_FETCH; i++) {
        thumb_fetches[i].pid = 0;
        thumb_fetches[i].job_id = -1;
    }
    gm.quit = false;
    gm.dirty = false;
    store_settings_load(&gm.settings);
    store_queue_load(&gm.list);
    gm.next_id = 1;
    for (int i = 0; i < gm.list.count; i++) {
        gm.list.items[i].id = gm.next_id++;
        fill_source(&gm.list.items[i]);   /* not saved in queue.tsv */
        jobs_thumb_path(gm.list.items[i].url, gm.list.items[i].thumb_path,
                        sizeof gm.list.items[i].thumb_path);
    }
    gm.started = pthread_create(&gm.thread, NULL, manager_main, NULL) == 0;
}

void jobs_shutdown(void) {
    pthread_mutex_lock(&gm.lock);
    gm.quit = true;
    store_queue_save(&gm.list);
    store_settings_save(&gm.settings);
    pthread_mutex_unlock(&gm.lock);
    if (gm.started) pthread_join(gm.thread, NULL);

    for (int i = 0; i < MAX_SLOTS; i++) {
        if (gm.slots[i].pid > 0) {
            child_proc cp = { gm.slots[i].pid, gm.slots[i].fd };
            ytdlp_kill(&cp, SIGKILL);
            if (gm.slots[i].fd >= 0) close(gm.slots[i].fd);
            gm.slots[i].pid = 0;
            gm.slots[i].fd = -1;
        }
    }
}

int jobs_add(const char *url, int format, const char *dir) {
    pthread_mutex_lock(&gm.lock);
    int id = -1;
    /* Two live rows for the same url and folder would write the same files:
       yt-dlp names them from the title, and both downloads clobber each other. */
    bool duplicate = false;
    for (int i = 0; i < gm.list.count; i++) {
        const job *j = &gm.list.items[i];
        if (j->state == JOB_DONE || j->state == JOB_FAILED) continue;
        if (strcmp(j->url, url) == 0 && strcmp(j->dir, dir) == 0) duplicate = true;
    }
    if (!duplicate && gm.list.count < DL_MAX_JOBS) {
        job *j = &gm.list.items[gm.list.count];
        memset(j, 0, sizeof *j);
        j->id = gm.next_id++;
        id = j->id;
        snprintf(j->url, sizeof j->url, "%s", url);
        snprintf(j->title, sizeof j->title, "%s", url);
        snprintf(j->dir, sizeof j->dir, "%s", dir);
        j->format = format >= 0 && format < 3 ? format : 0;
        j->state = JOB_QUEUED;
        j->size_bytes = -1;
        j->eta_seconds = -1;
        fill_source(j);
        jobs_thumb_path(j->url, j->thumb_path, sizeof j->thumb_path);
        gm.list.count++;
        gm.dirty = true;
    }
    pthread_mutex_unlock(&gm.lock);
    return id;
}

void jobs_pause(int id) {
    pthread_mutex_lock(&gm.lock);
    job *j = find_job(id);
    child_slot *s = find_slot(id);
    if (j && s && (j->state == JOB_DOWNLOADING || j->state == JOB_MERGING)) {
        child_proc cp = { s->pid, s->fd };
        ytdlp_kill(&cp, SIGSTOP);
        j->state = JOB_PAUSED;
        j->speed = 0;
        j->eta_seconds = -1;
    }
    pthread_mutex_unlock(&gm.lock);
}

void jobs_resume(int id) {
    pthread_mutex_lock(&gm.lock);
    job *j = find_job(id);
    child_slot *s = find_slot(id);
    if (j && s && j->state == JOB_PAUSED) {
        /* another row for the same url is already writing the same files */
        if (!duplicate_active(j)) {
            child_proc cp = { s->pid, s->fd };
            ytdlp_kill(&cp, SIGCONT);
            j->state = JOB_DOWNLOADING;
        }
    } else if (j && !s && j->state == JOB_PAUSED) {
        /* restored from disk: no child to continue, start it again */
        j->state = JOB_QUEUED;
        j->error[0] = '\0';
        gm.dirty = true;
    }
    pthread_mutex_unlock(&gm.lock);
}

void jobs_cancel(int id) {
    pthread_mutex_lock(&gm.lock);
    child_slot *s = find_slot(id);
    if (s) {
        child_proc cp = { s->pid, s->fd };
        ytdlp_kill(&cp, SIGKILL);
        s->job_id = -1;          /* orphan the slot; reap() frees it */
    }
    for (int i = 0; i < gm.list.count; i++) {
        if (gm.list.items[i].id != id) continue;
        drop_part(&gm.list.items[i]);
        remove_at(i);
        gm.dirty = true;
        break;
    }
    pthread_mutex_unlock(&gm.lock);
}

void jobs_retry(int id) {
    pthread_mutex_lock(&gm.lock);
    job *j = find_job(id);
    child_slot *s = find_slot(id);
    if (j && (j->state == JOB_FAILED || j->state == JOB_PAUSED)) {
        if (s) {                 /* paused: stop the old child, requeue the row */
            child_proc cp = { s->pid, s->fd };
            ytdlp_kill(&cp, SIGKILL);
            s->job_id = -1;
        }
        j->state = JOB_QUEUED;
        j->progress = 0;
        j->speed = 0;
        j->eta_seconds = -1;
        j->error[0] = '\0';
        gm.dirty = true;
    }
    pthread_mutex_unlock(&gm.lock);
}

void jobs_set_limit(double bytes_per_s) {
    pthread_mutex_lock(&gm.lock);
    gm.settings.limit_bps = bytes_per_s > 0 ? bytes_per_s : 0;
    gm.dirty = true;
    pthread_mutex_unlock(&gm.lock);
}

void jobs_get_settings(dl_settings *out) {
    pthread_mutex_lock(&gm.lock);
    *out = gm.settings;
    pthread_mutex_unlock(&gm.lock);
}

void jobs_set_settings(const dl_settings *s) {
    pthread_mutex_lock(&gm.lock);
    gm.settings = *s;
    if (gm.settings.concurrency < 1) gm.settings.concurrency = 1;
    if (gm.settings.concurrency > MAX_SLOTS) gm.settings.concurrency = MAX_SLOTS;
    if (gm.settings.limit_bps < 0) gm.settings.limit_bps = 0;
    if (gm.settings.theme < 0 || gm.settings.theme > 2) gm.settings.theme = 2;
    gm.dirty = true;
    pthread_mutex_unlock(&gm.lock);
}

void jobs_set_theme(int theme) {
    pthread_mutex_lock(&gm.lock);
    gm.settings.theme = theme < 0 || theme > 2 ? 2 : theme;
    gm.dirty = true;
    pthread_mutex_unlock(&gm.lock);
}

void jobs_pause_all(void) {
    pthread_mutex_lock(&gm.lock);
    for (int i = 0; i < gm.list.count; i++) {
        job *j = &gm.list.items[i];
        if (j->state != JOB_DOWNLOADING && j->state != JOB_MERGING) continue;
        child_slot *s = find_slot(j->id);
        if (!s) continue;
        child_proc cp = { s->pid, s->fd };
        ytdlp_kill(&cp, SIGSTOP);
        j->state = JOB_PAUSED;
        j->speed = 0;
        j->eta_seconds = -1;
    }
    pthread_mutex_unlock(&gm.lock);
}

void jobs_clear_finished(void) {
    pthread_mutex_lock(&gm.lock);
    for (int i = gm.list.count - 1; i >= 0; i--) {
        job_state st = gm.list.items[i].state;
        if (st == JOB_DONE || st == JOB_FAILED) {
            remove_at(i);
            gm.dirty = true;
        }
    }
    pthread_mutex_unlock(&gm.lock);
}

void jobs_snapshot(job_list *out) {
    pthread_mutex_lock(&gm.lock);
    out->count = gm.list.count;
    out->done_count = gm.list.done_count;
    snprintf(out->last_done_title, sizeof out->last_done_title, "%s",
             gm.list.last_done_title);
    memcpy(out->items, gm.list.items, sizeof out->items[0] * (size_t)out->count);

    pthread_mutex_unlock(&gm.lock);
}
