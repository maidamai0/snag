/**
 * \file jobs.c
 * \brief The manager thread and the job table.
 *
 * Slots, not job indexes, own child processes. A row can be removed or
 * reordered while its child still runs; the slot finds the job again by id
 * when the child exits.
 */
#include "jobs.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <thread>
#include <vector>

#include "platform/process.h"
#include "store.h"
#include "ytdlp.h"

#define MAX_SLOTS 8
#define LINE_BUF 1024
#define TICK_MS 50

static const dl_format formats[] = {
    { "1080p MP4", "bv*[height<=1080]+ba/b[height<=1080]/b", true },
    { "720p MP4", "bv*[height<=720]+ba/b[height<=720]/b", true },
    { "Audio only (m4a)", "ba[ext=m4a]/ba/b", false },
};

typedef struct {
    child_proc cp;          /**< cp.pid is 0 when the slot is free */
    int job_id;
    bool pipe_open;         /**< false after the output pipe reached EOF */
    char linebuf[LINE_BUF];
    size_t linelen;
    double last_bytes;      /**< part file size at the last progress sample */
    double last_time;       /**< seconds at the last sample */
} child_slot;

static struct {
    std::mutex lock;
    job_list list;
    child_slot slots[MAX_SLOTS];
    std::thread thread;
    bool started;
    bool quit;
    int next_id;
    dl_settings settings;
    bool dirty;             /**< something changed: write the files on this tick */
} gm;


/**
 * \brief The selectable output formats and their count.
 */
const dl_format *jobs_formats(int *count) {
    if (count) *count = (int)(sizeof formats / sizeof formats[0]);
    return formats;
}

/**
 * \brief Short label shown in badges, rows and the detail pane.
 */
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

/**
 * \brief Append one line to the job's ring buffer of recent log lines.
 */
void job_log_add(job *j, const char *line) {
    if (j->log_count >= DL_LOG_LINES) {
        memmove(j->log[0], j->log[1], sizeof j->log[0] * (DL_LOG_LINES - 1));
        j->log_count = DL_LOG_LINES - 1;
    }
    snprintf(j->log[j->log_count], DL_LOG_LEN, "%s", line);
    j->log_count++;
}

/**
 * \brief Copy a UTF-8 string into dst, stopping at a complete character.
 *
 * Invalid or cut bytes are skipped so CUI never receives half a character.
 */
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

/**
 * \brief Host part of a URL, for the subtitle line under a row.
 */
static void fill_source(job *j) {
    const char *s = strstr(j->url, "://");
    s = s ? s + 3 : j->url;
    const char *end = strchr(s, '/');
    size_t n = end ? (size_t)(end - s) : strlen(s);
    if (n > 48) n = 48;
    snprintf(j->source, sizeof j->source, "%.*s · %s",
             (int)n, s, formats[j->format].label);
}

/**
 * \brief FNV-1a hash of a url; names the thumbnail cache file.
 */
static uint32_t url_hash(const char *s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) {
        h ^= (unsigned char)*s;
        h *= 16777619u;
    }
    return h;
}

/**
 * \brief Cache path for a url's thumbnail; the same url gives the same path.
 */
void jobs_thumb_path(const char *url, char *out, size_t cap) {
    char name[64];
    snprintf(name, sizeof name, "thumb-%08x.png", (unsigned)url_hash(url));
    if (!store_path(name, out, cap)) out[0] = '\0';
}


/**
 * \brief Detached curl + ffmpeg children that fetch a thumbnail into the cache.
 */
#define MAX_THUMB_FETCH 8
static struct { child_proc cp; int job_id; int stage; } thumb_fetches[MAX_THUMB_FETCH];

/**
 * \brief Free fetch slot, or -1 when all are busy.
 */
static int thumb_slot(void) {
    for (int i = 0; i < MAX_THUMB_FETCH; i++)
        if (thumb_fetches[i].cp.pid <= 0) return i;
    return -1;
}

/**
 * \brief Stage 2 of a thumbnail fetch: convert the download into a 640 px PNG.
 */
static void start_thumb_convert(job *j) {
    int k = thumb_slot();
    if (k < 0) {
        char raw[560];
        snprintf(raw, sizeof raw, "%s.raw", j->thumb_path);
        std::remove(raw);
        j->thumb_url[0] = '\0';
        return;
    }
    char raw[560], out[560];
    snprintf(raw, sizeof raw, "%s.raw", j->thumb_path);
    snprintf(out, sizeof out, "%s.conv.png", j->thumb_path);
    const char *argv[] = { "ffmpeg", "-y", "-loglevel", "error", "-i", raw,
                           "-vf", "scale=640:-2", "-frames:v", "1", out, NULL };
    child_proc cp{};
    if (!proc_spawn(argv, false, &cp)) {
        std::remove(raw);
        j->thumb_url[0] = '\0';
        return;
    }
    thumb_fetches[k].cp = cp;
    thumb_fetches[k].job_id = j->id;
    thumb_fetches[k].stage = 1;
}

/**
 * \brief Stage 1 of a thumbnail fetch: download the image URL with curl.
 *
 * Caller holds gm.lock.
 */
static void spawn_thumb_fetch(job *j) {
    if (!j->thumb_url[0] || !j->thumb_path[0]) return;
    std::error_code ec;
    if (std::filesystem::exists(j->thumb_path, ec)) return;
    for (int i = 0; i < MAX_THUMB_FETCH; i++)
        if (thumb_fetches[i].cp.pid > 0 && thumb_fetches[i].job_id == j->id) return;
    int k = thumb_slot();
    if (k < 0) return;

    char raw[560];
    snprintf(raw, sizeof raw, "%s.raw", j->thumb_path);
    const char *argv[] = { "curl", "-fsSL", "--max-time", "30",
                           "-o", raw, j->thumb_url, NULL };
    child_proc cp{};
    if (!proc_spawn(argv, false, &cp)) return;
    thumb_fetches[k].cp = cp;
    thumb_fetches[k].job_id = j->id;
    thumb_fetches[k].stage = 0;
}


/**
 * \brief Find a job by id; NULL when the row is gone. Caller holds gm.lock.
 */
static job *find_job(int id) {
    for (int i = 0; i < gm.list.count; i++)
        if (gm.list.items[i].id == id) return &gm.list.items[i];
    return NULL;
}

/**
 * \brief Find the slot running a job. Caller holds gm.lock.
 */
static child_slot *find_slot(int job_id) {
    for (int i = 0; i < MAX_SLOTS; i++)
        if (gm.slots[i].cp.pid > 0 && gm.slots[i].job_id == job_id) return &gm.slots[i];
    return NULL;
}

/**
 * \brief Seconds on a monotonic clock.
 */
static double now_seconds(void) {
    auto now = std::chrono::steady_clock::now().time_since_epoch();
    return std::chrono::duration<double>(now).count();
}

/**
 * \brief A free slot, or NULL when every slot is busy. Caller holds gm.lock.
 */
static child_slot *free_slot(void) {
    for (int i = 0; i < MAX_SLOTS; i++)
        if (gm.slots[i].cp.pid == 0) return &gm.slots[i];
    return NULL;
}

/**
 * \brief Remove one row, keeping the order. Caller holds gm.lock.
 */
static void remove_at(int i) {
    if (i < 0 || i >= gm.list.count) return;
    memmove(&gm.list.items[i], &gm.list.items[i + 1],
            sizeof gm.list.items[0] * (size_t)(gm.list.count - i - 1));
    gm.list.count--;
}

/**
 * \brief Delete a job's part file, aria2 control file and HLS fragment files.
 */
static void drop_part(job *j) {
    if (!j->part_path[0] && !j->out_path[0]) return;
    if (j->part_path[0]) {
        char ctl[560];
        snprintf(ctl, sizeof ctl, "%s.aria2", j->part_path);
        std::remove(ctl);
    }
    std::string base = j->out_path[0] ? j->out_path : j->part_path;
    if (base.size() > 5 && base.compare(base.size() - 5, 5, ".part") == 0)
        base.resize(base.size() - 5);
    std::filesystem::path bp(base);
    std::string name = bp.filename().string();
    std::filesystem::path dir = bp.parent_path();
    if (dir.empty()) dir = ".";
    std::error_code ec;
    std::vector<std::filesystem::path> victims;
    if (!name.empty()) {
        for (auto it = std::filesystem::directory_iterator(dir, ec);
             !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
            std::error_code e2;
            if (!it->is_regular_file(e2)) continue;
            std::string fn = it->path().filename().string();
            if (fn == name + ".part" || fn == name + ".ytdl" ||
                fn.rfind(name + ".part-Frag", 0) == 0)
                victims.push_back(it->path());
        }
    }
    for (const auto &path : victims) std::filesystem::remove(path, ec);
    j->part_path[0] = '\0';
}

/**
 * \brief True when another job downloads the same url into the same dir.
 *
 * Two writers would clobber the same output files. Caller holds gm.lock.
 */
static bool duplicate_active(const job *self) {
    for (int i = 0; i < gm.list.count; i++) {
        const job *o = &gm.list.items[i];
        if (o->id == self->id) continue;
        if (o->state != JOB_DOWNLOADING && o->state != JOB_MERGING) continue;
        if (strcmp(o->url, self->url) == 0 && strcmp(o->dir, self->dir) == 0) return true;
    }
    return false;
}


/**
 * \brief Start queued jobs while there are free slots. Caller holds gm.lock.
 */
static void start_queued(void) {
    int active = 0;
    for (int i = 0; i < MAX_SLOTS; i++)
        if (gm.slots[i].cp.pid > 0) active++;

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

        child_proc cp{};
        if (!ytdlp_spawn(j, gm.settings.limit_bps, &cp)) {
            snprintf(j->error, sizeof j->error, "yt-dlp not found on PATH");
            j->state = JOB_FAILED;
            continue;
        }
        slot->cp = cp;
        slot->job_id = j->id;
        slot->pipe_open = cp.io != 0;
        slot->linelen = 0;
        slot->last_bytes = 0;
        slot->last_time = now_seconds();
        active++;
    }
}

/**
 * \brief Remove ANSI colour sequences, e.g. ESC [ 1 ; 3 1 m.
 */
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

/**
 * \brief Record the message of an aria2c "  -> [File.cc:1] errorCode=N text" line.
 */
static void note_aria2_error(job *j, const char *line) {
    const char *ec = strstr(line, "errorCode=");
    if (!ec) return;
    ec = strchr(ec, ' ');
    if (!ec) return;
    while (*ec == ' ') ec++;
    if (*ec) snprintf(j->error, sizeof j->error, "%s", ec);
}

/**
 * \brief Dispatch one finished line for the job a slot belongs to.
 */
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

/**
 * \brief Read everything available on a slot's pipe.
 */
static void read_slot(child_slot *s) {
    if (!s->pipe_open) return;
    char chunk[1024];
    for (;;) {
        int got = proc_read(&s->cp, chunk, (int)sizeof chunk);
        if (got == 0) break;
        if (got < 0) {
            s->pipe_open = false;
            break;
        }
        for (int k = 0; k < got; k++) {
            char c = chunk[k];
            /* aria2c ends its readout line with a bare \r, our own lines with \n */
            if (c == '\n' || c == '\r') dispatch_line(s);
            else if (s->linelen + 1 < LINE_BUF) s->linebuf[s->linelen++] = c;
        }
    }
}

/**
 * \brief Read ready pipes without blocking. Caller holds gm.lock.
 */
static void poll_read(void) {
    for (int i = 0; i < MAX_SLOTS; i++) {
        child_slot *s = &gm.slots[i];
        if (s->cp.pid > 0 && s->pipe_open) read_slot(s);
    }
}

/**
 * \brief Mark a job finished from its child's exit code. Caller holds gm.lock.
 */
static void finish_slot(child_slot *s, int code) {
    if (s->linelen > 0) dispatch_line(s);
    proc_close(&s->cp);
    int job_id = s->job_id;
    s->job_id = -1;
    s->pipe_open = false;

    job *j = find_job(job_id);
    if (!j) return;                       /* row was cancelled while running */

    if (code == 0) {
        j->state = JOB_DONE;
        j->progress = 1.0f;
        j->error[0] = '\0';          /* transient aria2c retries leave text */
        gm.list.done_count++;
        snprintf(gm.list.last_done_title, sizeof gm.list.last_done_title, "%s", j->title);
    } else if (code == 127) {
        j->state = JOB_FAILED;
        if (!j->error[0]) snprintf(j->error, sizeof j->error, "yt-dlp not found on PATH");
    } else {
        j->state = JOB_FAILED;
        if (!j->error[0]) snprintf(j->error, sizeof j->error, "yt-dlp exited with code %d", code);
    }
    j->speed = 0;
    j->eta_seconds = -1;
}

/**
 * \brief Reap exited children, thumb fetches and job children alike.
 *
 * Caller holds gm.lock.
 */
static void reap(void) {
    for (int t = 0; t < MAX_THUMB_FETCH; t++) {
        child_proc *cp = &thumb_fetches[t].cp;
        if (cp->pid <= 0) continue;
        int code = -1;
        if (!proc_reap(cp, &code)) continue;
        int job_id = thumb_fetches[t].job_id;
        int stage = thumb_fetches[t].stage;
        proc_close(cp);
        thumb_fetches[t].job_id = -1;
        job *tj = find_job(job_id);
        if (!tj) continue;
        char raw[560], out[560];
        snprintf(raw, sizeof raw, "%s.raw", tj->thumb_path);
        snprintf(out, sizeof out, "%s.conv.png", tj->thumb_path);
        bool ok = code == 0;
        if (stage == 0 && ok) {
            start_thumb_convert(tj);
        } else if (stage == 1 && ok) {
            std::remove(tj->thumb_path);
            std::rename(out, tj->thumb_path);
            std::remove(raw);
            tj->thumb_url[0] = '\0';   /* fetch over: stop the UI polling */
        } else {
            std::remove(raw);
            std::remove(out);
            tj->thumb_url[0] = '\0';
        }
    }
    for (int i = 0; i < MAX_SLOTS; i++) {
        child_slot *s = &gm.slots[i];
        if (s->cp.pid <= 0) continue;
        int code = -1;
        if (!proc_reap(&s->cp, &code)) continue;
        read_slot(s);
        finish_slot(s, code);
    }
}

/**
 * \brief Sample the size of each running job's part file for progress and speed.
 *
 * aria2c block-buffers its console readout when piped, so yt-dlp gets no
 * progress events during the transfer; the part file on disk is the one live
 * source of truth.
 */
static void poll_progress(void) {
    double now = now_seconds();
    for (int i = 0; i < MAX_SLOTS; i++) {
        child_slot *s = &gm.slots[i];
        if (s->cp.pid == 0) continue;
        job *j = find_job(s->job_id);
        if (!j || j->hls || !j->part_path[0]) continue;
        if (j->state != JOB_DOWNLOADING && j->state != JOB_MERGING) continue;

        std::error_code ec;
        auto sz = std::filesystem::file_size(j->part_path, ec);
        if (ec) continue;
        double bytes = (double)sz;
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

/**
 * \brief Manager thread: start jobs, read pipes, reap children, save on change.
 */
static void manager_main(void) {
    int ticks = 0;
    for (;;) {
        gm.lock.lock();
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
        gm.lock.unlock();
        if (quit) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(TICK_MS));
    }
}


/**
 * \brief Load state from disk and start the manager thread.
 */
void jobs_init(void) {
    for (int i = 0; i < MAX_SLOTS; i++) {
        gm.slots[i].cp = child_proc{};
        gm.slots[i].job_id = -1;
        gm.slots[i].pipe_open = false;
        gm.slots[i].linelen = 0;
    }
    for (int i = 0; i < MAX_THUMB_FETCH; i++) {
        thumb_fetches[i].cp = child_proc{};
        thumb_fetches[i].job_id = -1;
    }
    gm.quit = false;
    gm.dirty = false;
    store_settings_load(&gm.settings);
    store_queue_load(&gm.list);
    gm.next_id = 1;
    for (int i = 0; i < gm.list.count; i++) {
        gm.list.items[i].id = gm.next_id++;
        fill_source(&gm.list.items[i]);   /* not saved in queue.bin */
        jobs_thumb_path(gm.list.items[i].url, gm.list.items[i].thumb_path,
                        sizeof gm.list.items[i].thumb_path);
    }
    try {
        gm.thread = std::thread(manager_main);
        gm.started = true;
    } catch (...) {
        gm.started = false;
    }
}

/**
 * \brief Stop the manager thread, save state and kill any running child.
 */
void jobs_shutdown(void) {
    gm.lock.lock();
    gm.quit = true;
    store_queue_save(&gm.list);
    store_settings_save(&gm.settings);
    gm.lock.unlock();
    if (gm.started && gm.thread.joinable()) {
        gm.thread.join();
        gm.started = false;
    }

    for (int i = 0; i < MAX_SLOTS; i++) {
        if (gm.slots[i].cp.pid > 0) {
            proc_signal(&gm.slots[i].cp, PROC_KILL);
            proc_close(&gm.slots[i].cp);
        }
    }
    for (int i = 0; i < MAX_THUMB_FETCH; i++) {
        if (thumb_fetches[i].cp.pid > 0) {
            proc_signal(&thumb_fetches[i].cp, PROC_KILL);
            proc_close(&thumb_fetches[i].cp);
        }
    }
}

/**
 * \brief Queue a new job; -1 when full or the same live url exists in that dir.
 */
int jobs_add(const char *url, int format, const char *dir) {
    return jobs_add_ex(url, format, dir, NULL, NULL, NULL);
}

/**
 * \brief Queue a job with page metadata captured by a WebView.
 */
int jobs_add_ex(const char *url, int format, const char *dir,
                const char *referer, const char *user_agent, const char *title) {
    gm.lock.lock();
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
        if (title && *title) dl_utf8_copy(j->title, sizeof j->title, title);
        else dl_utf8_copy(j->title, sizeof j->title, url);
        if (referer) snprintf(j->referer, sizeof j->referer, "%s", referer);
        if (user_agent) snprintf(j->user_agent, sizeof j->user_agent, "%s", user_agent);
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
    gm.lock.unlock();
    return id;
}

/**
 * \brief Pause a running job's process tree.
 */
void jobs_pause(int id) {
    gm.lock.lock();
    job *j = find_job(id);
    child_slot *s = find_slot(id);
    if (j && s && (j->state == JOB_DOWNLOADING || j->state == JOB_MERGING)) {
        proc_signal(&s->cp, PROC_STOP);
        j->state = JOB_PAUSED;
        j->speed = 0;
        j->eta_seconds = -1;
    }
    gm.lock.unlock();
}

/**
 * \brief Continue a paused job, or requeue one restored from disk.
 */
void jobs_resume(int id) {
    gm.lock.lock();
    job *j = find_job(id);
    child_slot *s = find_slot(id);
    if (j && s && j->state == JOB_PAUSED) {
        /* another row for the same url is already writing the same files */
        if (!duplicate_active(j)) {
            proc_signal(&s->cp, PROC_CONT);
            j->state = JOB_DOWNLOADING;
        }
    } else if (j && !s && j->state == JOB_PAUSED) {
        /* restored from disk: no child to continue, start it again */
        j->state = JOB_QUEUED;
        j->error[0] = '\0';
        gm.dirty = true;
    }
    gm.lock.unlock();
}

/**
 * \brief Kill the job's process group, delete its part files and drop the row.
 */
void jobs_cancel(int id) {
    gm.lock.lock();
    child_slot *s = find_slot(id);
    if (s) {
        proc_signal(&s->cp, PROC_KILL);
        s->job_id = -1;          /* orphan the slot; reap() frees it */
    }
    for (int i = 0; i < gm.list.count; i++) {
        if (gm.list.items[i].id != id) continue;
        drop_part(&gm.list.items[i]);
        remove_at(i);
        gm.dirty = true;
        break;
    }
    gm.lock.unlock();
}

/**
 * \brief Requeue a failed or paused job; the part file is kept for resume.
 */
void jobs_retry(int id) {
    gm.lock.lock();
    job *j = find_job(id);
    child_slot *s = find_slot(id);
    if (j && (j->state == JOB_FAILED || j->state == JOB_PAUSED)) {
        if (s) {                 /* paused: stop the old child, requeue the row */
            proc_signal(&s->cp, PROC_KILL);
            s->job_id = -1;
        }
        j->state = JOB_QUEUED;
        j->progress = 0;
        j->speed = 0;
        j->eta_seconds = -1;
        j->error[0] = '\0';
        gm.dirty = true;
    }
    gm.lock.unlock();
}

/**
 * \brief Set the per-job speed limit in bytes per second; 0 removes it.
 */
void jobs_set_limit(double bytes_per_s) {
    gm.lock.lock();
    gm.settings.limit_bps = bytes_per_s > 0 ? bytes_per_s : 0;
    gm.dirty = true;
    gm.lock.unlock();
}

/**
 * \brief Copy the current settings for the window thread.
 */
void jobs_get_settings(dl_settings *out) {
    gm.lock.lock();
    *out = gm.settings;
    gm.lock.unlock();
}

/**
 * \brief Replace the settings and clamp them to valid ranges.
 */
void jobs_set_settings(const dl_settings *s) {
    gm.lock.lock();
    gm.settings = *s;
    if (gm.settings.concurrency < 1) gm.settings.concurrency = 1;
    if (gm.settings.concurrency > MAX_SLOTS) gm.settings.concurrency = MAX_SLOTS;
    if (gm.settings.limit_bps < 0) gm.settings.limit_bps = 0;
    if (gm.settings.theme < 0 || gm.settings.theme > 2) gm.settings.theme = 2;
    gm.dirty = true;
    gm.lock.unlock();
}

/**
 * \brief Change only the theme setting and schedule a save.
 */
void jobs_set_theme(int theme) {
    gm.lock.lock();
    gm.settings.theme = theme < 0 || theme > 2 ? 2 : theme;
    gm.dirty = true;
    gm.lock.unlock();
}

/**
 * \brief Pause every running job.
 */
void jobs_pause_all(void) {
    gm.lock.lock();
    for (int i = 0; i < gm.list.count; i++) {
        job *j = &gm.list.items[i];
        if (j->state != JOB_DOWNLOADING && j->state != JOB_MERGING) continue;
        child_slot *s = find_slot(j->id);
        if (!s) continue;
        proc_signal(&s->cp, PROC_STOP);
        j->state = JOB_PAUSED;
        j->speed = 0;
        j->eta_seconds = -1;
    }
    gm.lock.unlock();
}

/**
 * \brief Drop every finished (done or failed) row.
 */
void jobs_clear_finished(void) {
    gm.lock.lock();
    for (int i = gm.list.count - 1; i >= 0; i--) {
        job_state st = gm.list.items[i].state;
        if (st == JOB_DONE || st == JOB_FAILED) {
            remove_at(i);
            gm.dirty = true;
        }
    }
    gm.lock.unlock();
}

/**
 * \brief Copy the job table for the window thread to draw.
 */
void jobs_snapshot(job_list *out) {
    gm.lock.lock();
    out->count = gm.list.count;
    out->done_count = gm.list.done_count;
    snprintf(out->last_done_title, sizeof out->last_done_title, "%s",
             gm.list.last_done_title);
    memcpy(out->items, gm.list.items, sizeof out->items[0] * (size_t)out->count);

    gm.lock.unlock();
}
