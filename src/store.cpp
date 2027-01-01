/**
 * \file store.cpp
 * \brief Reads and writes the queue and settings files.
 */
#include "store.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <vector>

#include "platform/platform.h"

static const char QUEUE_MAGIC[4] = { 'D', 'L', 'Q', 'B' };
static const uint32_t QUEUE_VERSION = 4;

/**
 * \brief Fill a path inside the platform config directory.
 */
bool store_path(const char *name, char *out, size_t cap) {
    char base[512];
    if (!platform_config_dir(base, sizeof base)) return false;
    snprintf(out, cap, "%s/%s", base, name);
    return true;
}

/**
 * \brief Replace tabs and newlines so a settings value stays on one line.
 */
static void clean_field(char *s) {
    for (; *s; s++)
        if (*s == '\t' || *s == '\n' || *s == '\r') *s = ' ';
}

/**
 * \brief Cut the first tab-separated field; NULL when the line is spent.
 */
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

/**
 * \brief Read one line and strip the newline; false at end of file.
 */
static bool read_line(FILE *f, char *buf, size_t cap) {
    if (!fgets(buf, (int)cap, f)) return false;
    buf[strcspn(buf, "\r\n")] = '\0';
    return true;
}


/**
 * \brief Load settings from settings.tsv, keeping defaults for missing keys.
 *
 * Missing or unreadable files leave the defaults in place. Values are clamped
 * on read; corrupt lines are skipped.
 */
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

/**
 * \brief Write settings.tsv in key/value tab-separated lines.
 */
void store_settings_save(const dl_settings *s) {
    char path[512];
    if (!store_path("settings.tsv", path, sizeof path)) return;
    FILE *f = fopen(path, "w");
    if (!f) return;
    static const char *themes[] = { "light", "dark", "system" };
    int theme = s->theme < 0 ? 2 : s->theme > 2 ? 2 : s->theme;
    char out_dir[DL_SETTINGS_OUT_DIR];
    snprintf(out_dir, sizeof out_dir, "%s", s->out_dir);
    clean_field(out_dir);
    fprintf(f, "out_dir\t%s\n", out_dir);
    fprintf(f, "concurrency\t%d\n", s->concurrency);
    fprintf(f, "limit_bps\t%.0f\n", s->limit_bps);
    fprintf(f, "theme\t%s\n", themes[theme]);
    fclose(f);
}


/**
 * \brief Byte builder for the binary queue file: little-endian ints, length-prefixed strings.
 */
struct queue_writer {
    std::vector<unsigned char> data;

    void u32(uint32_t v) {
        for (int i = 0; i < 4; i++) data.push_back((unsigned char)(v >> (8 * i)));
    }

    void f64(double v) {
        uint64_t bits = 0;
        memcpy(&bits, &v, sizeof bits);
        for (int i = 0; i < 8; i++) data.push_back((unsigned char)(bits >> (8 * i)));
    }

    void str(const char *s, size_t cap) {
        size_t n = 0;
        while (n + 1 < cap && s[n]) n++;
        u32((uint32_t)n);
        data.insert(data.end(), s, s + n);
    }

    void bytes(const unsigned char *p, size_t n) { data.insert(data.end(), p, p + n); }
};

/**
 * \brief Bounds-checked reader for the binary queue file; one failed read poisons it.
 */
struct queue_reader {
    const unsigned char *p;
    size_t len;
    size_t pos = 0;
    bool ok = true;

    size_t left() const { return ok ? len - pos : 0; }

    bool u32(uint32_t &out) {
        if (!ok || left() < 4) { ok = false; return false; }
        out = 0;
        for (int i = 0; i < 4; i++) out |= (uint32_t)p[pos + i] << (8 * i);
        pos += 4;
        return true;
    }

    bool f64(double &out) {
        if (!ok || left() < 8) { ok = false; return false; }
        uint64_t bits = 0;
        for (int i = 0; i < 8; i++) bits |= (uint64_t)p[pos + i] << (8 * i);
        memcpy(&out, &bits, sizeof out);
        pos += 8;
        return true;
    }

    bool str(char *dst, size_t cap) {
        uint32_t n = 0;
        if (!u32(n) || n >= cap || n > left()) { ok = false; return false; }
        memcpy(dst, p + pos, n);
        dst[n] = '\0';
        pos += n;
        return true;
    }
};

/**
 * \brief Encode one job into a length-prefixed payload.
 */
static void encode_job(queue_writer &out, const job *j) {
    queue_writer rec;
    rec.u32((uint32_t)j->state);
    rec.u32((uint32_t)j->format);
    rec.str(j->dir, sizeof j->dir);
    rec.str(j->url, sizeof j->url);
    rec.str(j->title, sizeof j->title);
    rec.str(j->out_path, sizeof j->out_path);
    rec.str(j->part_path, sizeof j->part_path);
    rec.str(j->referer, sizeof j->referer);
    rec.str(j->user_agent, sizeof j->user_agent);
    rec.str(j->format_label, sizeof j->format_label);
    rec.str(j->format_selector, sizeof j->format_selector);
    rec.u32(j->format_merge ? 1u : 0u);
    rec.f64(j->done_bytes);
    rec.f64(j->size_bytes);
    rec.str(j->stage, sizeof j->stage);
    rec.str(j->staged_name, sizeof j->staged_name);
    rec.str(j->suggested_name, sizeof j->suggested_name);
    rec.u32(j->needs_name ? 1u : 0u);
    /* Only a direct page link is reusable. Browser streams expire on exit. */
    rec.u32(j->direct && !j->media.url[0] ? 1u : 0u);
    rec.f64(static_cast<double>(j->downloaded_at));
    out.u32((uint32_t)rec.data.size());
    out.bytes(rec.data.data(), rec.data.size());
}

/**
 * \brief Decode one record payload into a job; leaves defaults when the record is bad.
 */
static bool decode_job(const unsigned char *p, size_t n, uint32_t version, job *j) {
    queue_reader rec{ p, n };
    uint32_t state = 0, format = 0;
    if (!rec.u32(state) || !rec.u32(format)) return false;
    memset(j, 0, sizeof *j);
    if (state > (uint32_t)JOB_FAILED) return false;
    j->state = (job_state)state;
    /* A job that was mid-flight when the app closed cannot be resumed by
       signal: it has no child any more. Come back paused and restart it. */
    if (j->state == JOB_DOWNLOADING || j->state == JOB_MERGING || j->state == JOB_QUEUED)
        j->state = JOB_PAUSED;
    j->format = format < 3 ? (int)format : 0;
    if (!rec.str(j->dir, sizeof j->dir)) return false;
    if (!rec.str(j->url, sizeof j->url)) return false;
    if (!rec.str(j->title, sizeof j->title)) return false;
    if (!rec.str(j->out_path, sizeof j->out_path)) return false;
    if (!rec.str(j->part_path, sizeof j->part_path)) return false;
    if (version >= 2) {
        if (!rec.str(j->referer, sizeof j->referer)) return false;
        if (!rec.str(j->user_agent, sizeof j->user_agent)) return false;
    }
    if (version >= 3) {
        if (!rec.str(j->format_label, sizeof j->format_label)) return false;
        if (!rec.str(j->format_selector, sizeof j->format_selector)) return false;
        uint32_t merge = 0;
        if (!rec.u32(merge)) return false;
        j->format_merge = merge != 0;
    } else {
        dl_format legacy;
        jobs_legacy_format(j->format, &legacy);
        snprintf(j->format_label, sizeof j->format_label, "%s", legacy.label);
        snprintf(j->format_selector, sizeof j->format_selector, "%s", legacy.selector);
        j->format_merge = legacy.merge;
    }
    if (!rec.f64(j->done_bytes) || !rec.f64(j->size_bytes)) return false;
    if (version >= 4) {
        uint32_t pending = 0;
        if (!rec.str(j->stage, sizeof j->stage) || !rec.str(j->staged_name, sizeof j->staged_name) ||
            !rec.str(j->suggested_name, sizeof j->suggested_name) || !rec.u32(pending)) return false;
        j->needs_name = pending && j->state == JOB_PAUSED;
        uint32_t direct = 0;
        if (rec.left() && !rec.u32(direct)) return false;
        j->direct = direct != 0;
        // Older length-prefixed records end before the optional timestamp.
        double seconds = 0;
        if (rec.left() && !rec.f64(seconds)) return false;
        if (seconds > 0 && seconds < 253402300800.0)
            j->downloaded_at = static_cast<time_t>(seconds);
    }
    j->eta_seconds = -1;
    if (j->state == JOB_DONE) j->progress = 1.0f;
    return rec.ok;
}

/**
 * \brief Load queue.bin; false only when the file itself is missing.
 */
static bool load_bin(job_list *list) {
    char path[512];
    if (!store_path("queue.bin", path, sizeof path)) return false;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    std::vector<unsigned char> file;
    unsigned char chunk[4096];
    size_t got = 0;
    while ((got = fread(chunk, 1, sizeof chunk, f)) > 0) file.insert(file.end(), chunk, chunk + got);
    fclose(f);

    queue_reader r{ file.data(), file.size() };
    uint32_t version = 0, count = 0;
    if (r.left() < 8 || memcmp(file.data(), QUEUE_MAGIC, 4) != 0) return true;
    r.pos = 4;
    if (!r.u32(version) || version < 1 || version > QUEUE_VERSION || !r.u32(count)) return true;
    if (count > DL_MAX_JOBS) count = DL_MAX_JOBS;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t rec_len = 0;
        if (!r.u32(rec_len) || rec_len > r.left()) break;
        queue_reader rec{ r.p + r.pos, rec_len };
        r.pos += rec_len;
        job j;
        if (!decode_job(rec.p, rec.len, version, &j)) break;
        list->items[list->count++] = j;
    }
    return true;
}

/**
 * \brief Read a legacy queue.tsv from earlier builds; true when the file exists.
 */
static bool load_legacy_tsv(job_list *list) {
    char path[512];
    if (!store_path("queue.tsv", path, sizeof path)) return false;
    FILE *f = fopen(path, "r");
    if (!f) return false;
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
    return true;
}

/**
 * \brief Read queue.bin. Interrupted jobs come back paused, not running.
 *
 * A missing or corrupt file leaves an empty list. A legacy queue.tsv from
 * older builds is read once, then saved as queue.bin and removed.
 */
void store_queue_load(job_list *list) {
    list->count = 0;
    list->done_count = 0;
    list->last_done_title[0] = '\0';
    if (load_bin(list)) return;
    if (load_legacy_tsv(list)) {
        store_queue_save(list);
        char path[512];
        if (store_path("queue.tsv", path, sizeof path)) std::remove(path);
    }
}

/**
 * \brief Write queue.bin atomically (temp file, then rename).
 */
void store_queue_save(const job_list *list) {
    char path[512], tmp[540];
    if (!store_path("queue.bin", path, sizeof path)) return;
    snprintf(tmp, sizeof tmp, "%s.tmp", path);

    queue_writer out;
    out.bytes((const unsigned char *)QUEUE_MAGIC, 4);
    out.u32(QUEUE_VERSION);
    int count = list->count < DL_MAX_JOBS ? list->count : DL_MAX_JOBS;
    out.u32((uint32_t)count);
    for (int i = 0; i < count; i++) encode_job(out, &list->items[i]);

    FILE *f = fopen(tmp, "wb");
    if (!f) return;
    size_t written = fwrite(out.data.data(), 1, out.data.size(), f);
    fclose(f);
    if (written != out.data.size()) { std::remove(tmp); return; }
    std::remove(path);
    std::rename(tmp, path);
}
