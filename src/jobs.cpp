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
#include <string>
#include <thread>
#include <vector>

#include "platform/process.h"
#include "platform/direct.h"
#include "resolve.h"
#include "store.h"
#include "output.h"
#include "ytdlp.h"

#define MAX_SLOTS 8
#define LINE_BUF 1024
#define TICK_MS 50
#define RESOLVE_MAX_OUTPUT (4u * 1024 * 1024)

static const dl_format formats[] = {
    { "1080p MP4", "bv*[height<=1080]+ba/b[height<=1080]/b", true, false },
    { "720p MP4", "bv*[height<=720]+ba/b[height<=720]/b", true, false },
    { "Audio only (m4a)", "ba[ext=m4a]/ba/b", false, true },
};

typedef struct {
    child_proc cp;
    std::unique_ptr<direct_transfer> native; /**< Mutually exclusive with a child process. */
    int job_id;
    bool pipe_open;         /**< false after the output pipe reached EOF */
    char linebuf[LINE_BUF];
    size_t linelen;
    double last_bytes;      /**< part file size at the last progress sample */
    double last_time;       /**< seconds at the last sample */
    bool resolving;         /**< the child is a resolve_spawn() fetch, not yt-dlp */
    std::string resolve_output;   /**< what that fetch printed so far */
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
 * \brief One background yt-dlp format probe owned by the manager thread.
 */
typedef struct {
    child_proc cp;
    std::unique_ptr<direct_transfer> native;
    enum { range, formats, resolve } step;
    std::string page;
    std::string output;
    bool active;
    double started_at;
    char linebuf[2048];
    size_t linelen;
    dl_formats_snapshot result;
} probe_slot;

static probe_slot probe;
static unsigned probe_seq;
static std::vector<child_proc> canceled_probes;


/**
 * \brief The legacy fixed formats and their count.
 */
const dl_format *jobs_formats(int *count) {
    if (count) *count = (int)(sizeof formats / sizeof formats[0]);
    return formats;
}

/**
 * \brief Map an old format index to a format.
 */
void jobs_legacy_format(int index, dl_format *out) {
    if (!out) return;
    *out = formats[index >= 0 && index < 3 ? index : 0];
}

/**
 * \brief Fallback format when probing is unavailable.
 */
void jobs_best_format(dl_format *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    snprintf(out->label, sizeof out->label, "%s", "Best available");
    snprintf(out->selector, sizeof out->selector, "%s", "b");
    out->merge = true;
}

/**
 * \brief True while a probe generation is the latest one.
 */
static bool probe_current(unsigned generation) {
    return generation != 0 && generation == probe_seq && probe.result.state != DL_PROBE_IDLE;
}

/**
 * \brief Seconds on a monotonic clock, for probe timeout checks.
 */
static double probe_clock(void) {
    return std::chrono::duration<double>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

/**
 * \brief Use the download engine to test actual bytes, including HLS fragments.
 */
static void probe_formats(dl_source source) {
    probe.step = probe_slot::formats;
    probe.result.source = source;
    probe.output.clear();
    probe.linelen = 0;
    jobs_probe_reset();
    const auto &media = probe.result.media;
    const char *argv[32] = {
        "yt-dlp", "--simulate", "--no-playlist", "--no-warnings", "--check-formats",
        "--retries", "0", "--fragment-retries", "0", "--socket-timeout", "6",
        "--print",
        "F\tformat_id=%(format_id)s\text=%(ext)s\twidth=%(width)s\theight=%(height)s"
        "\tvcodec=%(vcodec)s\tacodec=%(acodec)s\tfilesize=%(filesize,filesize_approx)s"
        "\tprotocol=%(protocol)s\ttbr=%(tbr)s",
        "-f", "all", NULL
    };
    int i = 0;
    while (argv[i]) ++i;
    if (media.referer[0]) {
        argv[i++] = "--referer";
        argv[i++] = media.referer;
    }
    if (media.user_agent[0]) {
        argv[i++] = "--user-agent";
        argv[i++] = media.user_agent;
    }
    argv[i++] = "--";
    argv[i] = media.url[0] ? media.url : probe.page.c_str();
    if (!proc_spawn(argv, true, &probe.cp)) {
        probe.result.state = DL_PROBE_FAILED;
        return;
    }
    probe.active = true;
    probe.started_at = probe_clock();
}

/**
 * \brief Identify direct media by response type, never by hostname or URL suffix.
 */
static void probe_direct(void) {
    probe.step = probe_slot::range;
    probe.native = direct_transfer::start(probe.page.c_str(), probe.result.media);
    if (probe.native) return;
    if (probe.result.source == DL_BROWSER) return probe_formats(DL_BROWSER);
    const char *argv[] = {"curl", "-q", "-fsSL", "--globoff", "--proto", "=http,https",
        "--range", "0-1023", "--max-filesize", "65536", "--max-time", "4",
        "-w", "\n%{content_type}", "--", probe.page.c_str(), nullptr};
    if (!proc_spawn(argv, true, &probe.cp)) return probe_formats(DL_YTDLP);
    probe.active = true;
    probe.started_at = probe_clock();
}

/**
 * \brief Only skip extraction for a matching container and response type.
 * A playlist still needs a segment test. A server ignoring Range may refuse
 * the size limit; let yt-dlp try those links instead of rejecting them.
 */
static void probe_range_done(int code) {
    const auto &data = probe.output;
    const auto type = data.substr(data.rfind('\n') + 1);
    const char *format = nullptr;
    if (!code && data.size() >= 32) {
        if (type.starts_with("video/mp4") && data.compare(4, 4, "ftyp") == 0) format = "MP4";
        if (type.starts_with("video/webm") && data.starts_with("\x1a\x45\xdf\xa3")) format = "WebM";
    }
    if (format) {
        auto &choice = probe.result.items[0];
        snprintf(choice.label, sizeof choice.label, "%s", format);
        snprintf(choice.selector, sizeof choice.selector, "b");
        probe.result.count = 1;
        probe.result.state = DL_PROBE_READY;
        probe.output.clear();
        return;
    }
    bool direct = type.starts_with("video/") || type.starts_with("audio/") ||
                  type.starts_with("application/vnd.apple.mpegurl") ||
                  type.starts_with("application/x-mpegURL") || type.starts_with("application/dash+xml");
    probe_formats(direct ? DL_DIRECT : DL_YTDLP);
}

/**
 * \brief Read lines from the probe pipe into the format parser.
 */
static void probe_read_locked(void) {
    if (!probe.active || probe.cp.pid <= 0) return;
    char chunk[1024];
    for (;;) {
        int got = proc_read(&probe.cp, chunk, (int)sizeof chunk);
        if (got == 0) break;
        if (got < 0) { probe.active = false; break; }
        if (probe.step != probe_slot::formats) {
            const size_t limit = probe.step == probe_slot::range ? 66048 : RESOLVE_MAX_OUTPUT;
            if (probe.output.size() + got <= limit) probe.output.append(chunk, got);
            continue;
        }
        for (int i = 0; i < got; i++) {
            char c = chunk[i];
            if (c == '\n' || c == '\r') {
                probe.linebuf[probe.linelen] = '\0';
                if (probe.linelen && strncmp(probe.linebuf, "F\t", 2) == 0)
                    jobs_probe_parse_line(probe.linebuf);
                probe.linelen = 0;
            } else if (probe.linelen + 1 < sizeof probe.linebuf) {
                probe.linebuf[probe.linelen++] = c;
            }
        }
    }
}

/** \brief Only a recognized file can bypass extraction and format selection. */
static void probe_native(void) {
    auto sample = probe.native->poll();
    if (sample.state == direct_state::pending) return;
    probe.native.reset();
    if (sample.state != direct_state::media) {
        probe_formats(probe.result.source == DL_BROWSER ? DL_BROWSER : DL_YTDLP);
        return;
    }
    auto &choice = probe.result.items[0];
    choice.direct = true;
    snprintf(choice.selector, sizeof choice.selector, "b");
    snprintf(choice.label, sizeof choice.label, "%s", sample.extension == "mp4" ? "MP4" : "WebM");
    probe.result.count = 1;
    probe.result.state = DL_PROBE_READY;
}

/**
 * \brief Reap the probe child and publish its result.
 */
static void probe_reap_locked(void) {
    if (probe.native) return probe_native();
    if (probe.cp.pid <= 0) return;
    if (probe_clock() - probe.started_at > 45.0) proc_signal(&probe.cp, PROC_KILL);
    int code = -1;
    if (!proc_reap(&probe.cp, &code)) return;
    probe_read_locked();
    proc_close(&probe.cp);
    probe.active = false;
    auto &result = probe.result;
    if (probe.step == probe_slot::range) return probe_range_done(code);
    if (probe.step == probe_slot::resolve) {
        if (!code && resolve_parse(probe.page.c_str(), probe.output.c_str(), &result.media))
            return probe_formats(DL_RESOLVER);
    } else if (!code) {
        result.count = jobs_probe_take_formats(result.items, DL_PROBE_MAX_FORMATS);
        if (result.count) {
            result.state = DL_PROBE_READY;
            return;
        }
    }
    if ((result.source == DL_YTDLP || result.source == DL_DIRECT) &&
        resolve_spawn(probe.page.c_str(), &probe.cp)) {
        probe.step = probe_slot::resolve;
        result.source = DL_RESOLVER;
        probe.started_at = probe_clock();
        probe.active = true;
        return;
    }
    result.state = DL_PROBE_FAILED;
}

/**
 * \brief Kill a running probe without publishing its result.
 */
static void probe_cancel_locked(void) {
    if (probe.cp.pid > 0) {
        proc_signal(&probe.cp, PROC_KILL);
        canceled_probes.push_back(probe.cp);
    }
    probe = {};
}

/** \brief Keep handles until the OS reports exit, without blocking link edits. */
static void reap_canceled_probes(void) {
    std::erase_if(canceled_probes, [](child_proc &child) {
        int code;
        if (!proc_reap(&child, &code)) return false;
        proc_close(&child);
        return true;
    });
}

/**
 * \brief Probe builder entry: raw format fields grouped by resolution.
 */
typedef struct {
    char id[64];
    char ext[16];
    int width;
    int height;
    bool has_video;
    bool has_audio;
    double size;
    double video_tbr;
    double audio_tbr;
} probe_entry;

static struct {
    probe_entry entries[64];
    int count;
    dl_format out[DL_PROBE_MAX_FORMATS];
    int out_count;
} pb;

/**
 * \brief Read a key value from one tab-separated probe field.
 */
static const char *probe_field(const char *line, const char *key) {
    size_t klen = strlen(key);
    const char *p = line;
    while (*p) {
        const char *end = strchr(p, '\t');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        if (len > klen && strncmp(p, key, klen) == 0 && p[klen] == '=')
            return p + klen + 1;
        p = end ? end + 1 : p + len;
    }
    return NULL;
}

/**
 * \brief Copy one probe field value into out, trimming trailing tabs.
 */
static void probe_copy(char *out, size_t cap, const char *p) {
    if (!p) { out[0] = '\0'; return; }
    size_t n = 0;
    while (p[n] && p[n] != '\t' && n + 1 < cap) n++;
    memcpy(out, p, n);
    out[n] = '\0';
}

/**
 * \brief Numeric value of a probe field, or -1 when missing.
 */
static double probe_num(const char *line, const char *key) {
    const char *p = probe_field(line, key);
    if (!p || strncmp(p, "NA", 2) == 0) return -1;
    return strtod(p, NULL);
}

/**
 * \brief True when a codec value means no track.
 */
static bool codec_absent(const char *v) {
    return !v || !*v || strcmp(v, "none") == 0 || strcmp(v, "NA") == 0;
}

/**
 * \brief Parse one raw F line into the probe entry buffer.
 */
bool jobs_probe_parse_line(const char *line) {
    if (!line || strncmp(line, "F\t", 2) != 0) return false;
    if (pb.count >= 64) return true;
    probe_entry *e = &pb.entries[pb.count];
    memset(e, 0, sizeof *e);
    char vc[64], ac[64];
    probe_copy(e->id, sizeof e->id, probe_field(line, "format_id"));
    probe_copy(e->ext, sizeof e->ext, probe_field(line, "ext"));
    probe_copy(vc, sizeof vc, probe_field(line, "vcodec"));
    probe_copy(ac, sizeof ac, probe_field(line, "acodec"));
    e->width = (int)probe_num(line, "width");
    e->height = (int)probe_num(line, "height");
    if (e->width < 0) e->width = 0;
    if (e->height < 0) e->height = 0;
    e->has_video = !codec_absent(vc) || e->height > 0 || e->width > 0;
    e->has_audio = !codec_absent(ac);
    /* formats with unknown codecs from direct HTTP are combined videos */
    if (codec_absent(vc) && codec_absent(ac)) { e->has_video = true; e->has_audio = true; }
    e->size = probe_num(line, "filesize");
    if (e->size <= 0) e->size = probe_num(line, "filesize_approx");
    e->video_tbr = probe_num(line, "tbr");
    e->audio_tbr = 0;
    pb.count++;
    return true;
}

/**
 * \brief Reset paths before a new probe or test.
 */
void jobs_probe_reset(void) {
    memset(&pb, 0, sizeof pb);
}

/**
 * \brief Format a size suffix for a format label.
 */
static void probe_ext_label(char *out, size_t cap, const char *ext) {
    const char *e = ext && *ext ? ext : "mp4";
    size_t n = strlen(e);
    if (n >= cap) n = cap - 1;
    for (size_t i = 0; i < n; i++) {
        char c = e[i];
        out[i] = (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
    }
    out[n] = '\0';
}

static void probe_size_suffix(char *out, size_t cap, double bytes) {
    if (bytes <= 0) { out[0] = '\0'; return; }
    if (bytes >= 1e9) snprintf(out, cap, " · %.2f GB", bytes / 1e9);
    else if (bytes >= 1e6) snprintf(out, cap, " · %.1f MB", bytes / 1e6);
    else if (bytes >= 1e3) snprintf(out, cap, " · %.0f KB", bytes / 1e3);
    else snprintf(out, cap, " · %.0f B", bytes);
}

/**
 * \brief Find the best combined video+audio format for one resolution.
 */
static int probe_combined(int width, int height) {
    int best = -1;
    double best_tbr = -1;
    for (int i = 0; i < pb.count; i++) {
        probe_entry *e = &pb.entries[i];
        if (e->width != width || e->height != height) continue;
        if (!(e->has_video && e->has_audio)) continue;
        double t = e->video_tbr > 0 ? e->video_tbr : 0;
        if (t > best_tbr) { best_tbr = t; best = i; }
    }
    return best;
}

/**
 * \brief Find the best video-only and audio-only entries for one resolution.
 */
static void probe_split(int width, int height, int *video, int *audio) {
    *video = -1; *audio = -1;
    double vt = -1, at = -1;
    for (int i = 0; i < pb.count; i++) {
        probe_entry *e = &pb.entries[i];
        if (e->width == width && e->height == height && e->has_video && !e->has_audio &&
            e->video_tbr > vt) { vt = e->video_tbr; *video = i; }
        if (e->has_video && !e->has_audio && e->width == width && e->height == height) continue;
        if (e->has_video) continue;
        if (e->has_audio && e->video_tbr > at) { at = e->video_tbr; *audio = i; }
    }
    if (*video >= 0 && *audio < 0) {
        /* best audio-only across the probe when the split has no size marker */
        double best = -1;
        for (int i = 0; i < pb.count; i++) {
            probe_entry *e = &pb.entries[i];
            if (e->has_audio && !e->has_video && e->video_tbr > best) {
                best = e->video_tbr; *audio = i;
            }
        }
    }
}

/**
 * \brief Build grouped output choices from parsed entries.
 */
static int probe_build(void) {
    pb.out_count = 0;
    /* distinct resolutions, highest first */
    int groups[64];
    int group_count = 0;
    for (int i = 0; i < pb.count; i++) {
        probe_entry *e = &pb.entries[i];
        if (!e->has_video || e->height <= 0) continue;
        int found = -1;
        for (int k = 0; k < group_count; k++)
            if (pb.entries[groups[k]].width == e->width &&
                pb.entries[groups[k]].height == e->height) found = k;
        if (found < 0 && group_count < 64) groups[group_count++] = i;
    }
    for (int a = 0; a < group_count; a++)
        for (int b = a + 1; b < group_count; b++)
            if (pb.entries[groups[b]].height > pb.entries[groups[a]].height) {
                int t = groups[a]; groups[a] = groups[b]; groups[b] = t;
            }
    for (int k = 0; k < group_count && pb.out_count < DL_PROBE_MAX_FORMATS - 1; k++) {
        probe_entry *e = &pb.entries[groups[k]];
        int combo = probe_combined(e->width, e->height);
        dl_format *out = &pb.out[pb.out_count];
        memset(out, 0, sizeof *out);
        if (combo >= 0) {
            probe_entry *c = &pb.entries[combo];
            char ext[16]; probe_ext_label(ext, sizeof ext, c->ext);
            snprintf(out->label, sizeof out->label, "%d×%d %s", c->width, c->height, ext);
            snprintf(out->selector, sizeof out->selector, "%s", c->id);
            char suf[32]; probe_size_suffix(suf, sizeof suf, c->size);
            strncat(out->label, suf, sizeof out->label - strlen(out->label) - 1);
            out->merge = false;
        } else {
            int vid = -1, aid = -1;
            probe_split(e->width, e->height, &vid, &aid);
            if (vid < 0) continue;
            probe_entry *v = &pb.entries[vid];
            char ext[16]; probe_ext_label(ext, sizeof ext, v->ext);
            snprintf(out->label, sizeof out->label, "%d×%d %s", v->width, v->height, ext);
            if (aid >= 0) {
                snprintf(out->selector, sizeof out->selector, "%s+%s", v->id, pb.entries[aid].id);
                out->merge = true;
            } else {
                snprintf(out->selector, sizeof out->selector, "%s", v->id);
                out->merge = false;
            }
            char suf[32]; probe_size_suffix(suf, sizeof suf, v->size);
            strncat(out->label, suf, sizeof out->label - strlen(out->label) - 1);
        }
        pb.out_count++;
    }
    /* Direct files and media playlists often omit dimensions. */
    if (!pb.out_count) {
        for (int i = 0; i < pb.count; ++i) {
            const auto &entry = pb.entries[i];
            if (!entry.has_video || !entry.id[0]) continue;
            dl_format &out = pb.out[pb.out_count++];
            out = {};
            probe_ext_label(out.label, sizeof out.label, entry.ext);
            snprintf(out.selector, sizeof out.selector, "%s", entry.id);
            break;
        }
    }
    /* audio-only option appended when the video has an audio-only format */
    int best_audio = -1; double best_tbr = -1;
    for (int i = 0; i < pb.count; i++) {
        probe_entry *e = &pb.entries[i];
        if (e->has_audio && !e->has_video && e->video_tbr > best_tbr) {
            best_tbr = e->video_tbr; best_audio = i;
        }
    }
    if (best_audio >= 0 && pb.out_count < DL_PROBE_MAX_FORMATS) {
        probe_entry *a = &pb.entries[best_audio];
        dl_format *out = &pb.out[pb.out_count++];
        memset(out, 0, sizeof *out);
        char ext[16]; probe_ext_label(ext, sizeof ext, a->ext[0] ? a->ext : "m4a");
        snprintf(out->label, sizeof out->label, "Audio only · %s", ext);
        char suf[32]; probe_size_suffix(suf, sizeof suf, a->size);
        strncat(out->label, suf, sizeof out->label - strlen(out->label) - 1);
        snprintf(out->selector, sizeof out->selector, "%s", a->id);
        out->merge = false;
        out->audio_only = true;
    }
    return pb.out_count;
}

/**
 * \brief Copy grouped choices into out; returns the count.
 */
int jobs_probe_take_formats(dl_format *out, int cap) {
    int n = probe_build();
    if (n > cap) n = cap;
    if (out && n > 0) memcpy(out, pb.out, sizeof out[0] * (size_t)n);
    return n;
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
    const char *label = j->format_label[0] ? j->format_label
                      : formats[j->format >= 0 && j->format < 3 ? j->format : 0].label;
    snprintf(j->source, sizeof j->source, "%.*s · %s", (int)n, s, label);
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
        if (gm.slots[i].job_id == job_id) return &gm.slots[i];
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
        if (!gm.slots[i].native && gm.slots[i].cp.pid == 0) return &gm.slots[i];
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
 * \brief Hand a freshly spawned child to a slot. Caller holds gm.lock.
 *
 * \param resolving true for a resolve_spawn() child, false for yt-dlp
 */
static void slot_start(child_slot *slot, const child_proc &cp, int job_id, bool resolving) {
    slot->cp = cp;
    slot->job_id = job_id;
    slot->pipe_open = cp.io != 0;
    slot->linelen = 0;
    slot->last_bytes = 0;
    slot->last_time = now_seconds();
    slot->resolving = resolving;
    slot->resolve_output.clear();
}

/**
 * \brief Start queued jobs while there are free slots. Caller holds gm.lock.
 */
static void start_queued(void) {
    int active = 0;
    for (int i = 0; i < MAX_SLOTS; i++)
        if (gm.slots[i].native || gm.slots[i].cp.pid > 0) active++;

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

        gm.dirty = true;
        if (!output_prepare(*j)) {
            j->state = JOB_FAILED;
            continue;
        }
        j->staged_name[0] = '\0';
        if (j->direct) {
            slot->native = direct_transfer::start(j->url, j->media, j->stage, gm.settings.limit_bps);
            if (slot->native) {
                slot_start(slot, {}, j->id, false);
                j->part_path[0] = 0;
                j->hls = false;
                job_log_add(j, "Checking direct media with URLSession");
                active++;
                continue;
            }
            j->direct = false;
        }
        child_proc cp{};
        if (!ytdlp_spawn(j, gm.settings.limit_bps, &cp)) {
            snprintf(j->error, sizeof j->error, "yt-dlp not found on PATH");
            j->state = JOB_FAILED;
            continue;
        }
        slot_start(slot, cp, j->id, false);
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
        if (s->resolving) {
            if (s->resolve_output.size() < RESOLVE_MAX_OUTPUT)
                s->resolve_output.append(chunk, (size_t)got);
            continue;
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
 * \brief After yt-dlp failed, look for the media URL with resolve.h.
 *
 * Runs at most once per start: a job that already has a media URL failed for
 * another reason. Caller holds gm.lock.
 *
 * \return false when there is no fallback and the job has failed
 */
static bool start_resolve(child_slot *s, job *j) {
    if (j->media.url[0] || j->state != JOB_DOWNLOADING) return false;
    child_proc cp{};
    if (!resolve_spawn(j->url, &cp)) return false;
    j->error[0] = '\0';
    job_log_add(j, "yt-dlp cannot read this page, looking for the stream");
    slot_start(s, cp, j->id, true);
    return true;
}

/**
 * \brief Keep existing part file names stable across repeated captures.
 */
static void apply_media(job *j, const resolved_media &media) {
    j->media = media;
    if (media.title[0] && strcmp(j->title, j->url) == 0)
        dl_utf8_copy(j->title, sizeof j->title, media.title);
}

/**
 * \brief Restart yt-dlp on the media URL a resolver found. Caller holds gm.lock.
 */
static void finish_resolve(child_slot *s, job *j) {
    /* paused just as the fetch ended: resume has no child and starts over */
    if (j->state == JOB_PAUSED) return;

    resolved_media media{};
    if (!resolve_parse(j->url, s->resolve_output.c_str(), &media)) {
        j->state = JOB_FAILED;
        snprintf(j->error, sizeof j->error, "No video link found on this page");
        return;
    }
    apply_media(j, media);
    gm.dirty = true;

    child_proc cp{};
    if (!ytdlp_spawn(j, gm.settings.limit_bps, &cp)) {
        j->state = JOB_FAILED;
        snprintf(j->error, sizeof j->error, "yt-dlp not found on PATH");
        return;
    }
    slot_start(s, cp, j->id, false);
}

/** \brief A successful process exit alone does not mean the file was saved. */
static bool publish(job *j, const char *name = nullptr) {
    gm.dirty = true;
    j->speed = 0;
    j->eta_seconds = -1;
    if (!name) j->downloaded_at = time(nullptr);
    if (!output_save(*j, name)) {
        if (!j->needs_name) j->downloaded_at = 0;
        j->state = j->needs_name ? JOB_PAUSED : JOB_FAILED;
        return false;
    }
    j->state = JOB_DONE;
    j->progress = 1.0f;
    j->error[0] = '\0';
    char msg[DL_LOG_LEN];
    snprintf(msg, sizeof msg, "saved: %s", j->out_path);
    job_log_add(j, msg);
    gm.list.done_count++;
    snprintf(gm.list.last_done_title, sizeof gm.list.last_done_title, "%s", j->title);
    return true;
}

/**
 * \brief Finish a job, or start its next step, from its child's exit code.
 *
 * Caller holds gm.lock.
 */
static void finish_slot(child_slot *s, int code) {
    if (s->linelen > 0) dispatch_line(s);
    proc_close(&s->cp);
    int job_id = s->job_id;
    s->job_id = -1;
    s->pipe_open = false;

    job *j = find_job(job_id);
    if (!j) return;                       /* row was cancelled while running */
    if (s->resolving) {
        finish_resolve(s, j);
        return;
    }
    if (code != 0 && code != 127 && start_resolve(s, j)) return;

    if (code == 0) {
        publish(j);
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

/** \brief Only the manager changes jobs. Playlists from the retry picker
 * must return to yt-dlp without creating a new job or changing the page URL. */
static void poll_direct(child_slot *slot) {
    job *j = find_job(slot->job_id);
    if (!j || j->state == JOB_PAUSED) return;
    auto result = slot->native->poll();
    j->size_bytes = result.size;
    j->done_bytes = result.bytes;
    if (!result.path.empty() && !j->part_path[0]) {
        snprintf(j->part_path, sizeof j->part_path, "%s", result.path.c_str());
        if (!j->media.url[0] || !j->media.title[0]) {
            auto leaf = std::filesystem::path(result.path).stem().string();
            dl_utf8_copy(j->title, sizeof j->title, leaf.c_str());
        }
    }
    if (result.state == direct_state::pending) return;
    slot->native.reset();
    slot->job_id = -1;
    if (result.state == direct_state::media) {
        output_received(*j, result.path.c_str());
        publish(j);
    } else if (result.state == direct_state::unsupported || result.bytes == 0) {
        j->direct = false;
        j->state = JOB_QUEUED;
    } else {
        j->state = JOB_FAILED;
        j->speed = 0;
        dl_utf8_copy(j->error, sizeof j->error, result.error.c_str());
    }
    gm.dirty = true;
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
        if (s->native) { poll_direct(s); continue; }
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
        if (!s->native && s->cp.pid == 0) continue;
        job *j = find_job(s->job_id);
        if (!j || j->hls || !j->part_path[0]) continue;
        if (j->state != JOB_DOWNLOADING && j->state != JOB_MERGING) continue;

        std::error_code ec;
        double bytes = s->native ? j->done_bytes : (double)std::filesystem::file_size(j->part_path, ec);
        if (ec) continue;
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
 * \brief Start a background format probe; returns its generation.
 */
unsigned jobs_probe_start(const char *url, const resolved_media *selection) {
    std::lock_guard lock(gm.lock);
    probe_cancel_locked();
    probe.page = url;
    probe.result.state = DL_PROBE_RUNNING;
    if (selection) {
        probe.result.media = *selection;
        probe.result.source = DL_BROWSER;
    }
    probe_direct();
    return ++probe_seq;
}

/**
 * \brief Cancel the running probe when it is still the requested generation.
 */
void jobs_probe_cancel(unsigned generation) {
    gm.lock.lock();
    if (probe_current(generation)) probe_cancel_locked();
    gm.lock.unlock();
}

/**
 * \brief Copy the current probe result for one generation.
 */
bool jobs_probe_get(unsigned generation, dl_formats_snapshot *out) {
    gm.lock.lock();
    bool current = probe_current(generation);
    if (current && out) *out = probe.result;
    gm.lock.unlock();
    return current;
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
            reap_canceled_probes();
            probe_read_locked();
            probe_reap_locked();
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
    probe = {};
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
        gm.slots[i].native.reset();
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
    probe_cancel_locked();
    reap_canceled_probes();
    for (auto &child : canceled_probes) proc_close(&child);
    canceled_probes.clear();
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
        dl_format legacy;
        jobs_legacy_format(j->format, &legacy);
        snprintf(j->format_label, sizeof j->format_label, "%s", legacy.label);
        snprintf(j->format_selector, sizeof j->format_selector, "%s", legacy.selector);
        j->format_merge = legacy.merge;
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
 * \brief Queue a job with an explicit probed format choice.
 */
int jobs_add_format(const char *url, const dl_format *fmt, const char *dir,
                    const resolved_media &media) {
    if (!fmt) return -1;
    int id = -1;
    gm.lock.lock();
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
        dl_utf8_copy(j->title, sizeof j->title, media.title[0] ? media.title : url);
        j->media = media;
        snprintf(j->dir, sizeof j->dir, "%s", dir);
        j->format = 0;
        snprintf(j->format_label, sizeof j->format_label, "%s", fmt->label);
        snprintf(j->format_selector, sizeof j->format_selector, "%s", fmt->selector);
        j->format_merge = fmt->merge;
        j->direct = fmt->direct;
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
        if (s->native) s->native->pause(true);
        else proc_signal(&s->cp, PROC_STOP);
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
            if (s->native) s->native->pause(false);
            else proc_signal(&s->cp, PROC_CONT);
            j->state = JOB_DOWNLOADING;
        }
    } else if (j && !s && j->state == JOB_PAUSED && !j->needs_name) {
        /* No child to continue. Resolve a fresh stream. */
        j->media = {};
        j->state = JOB_QUEUED;
        j->error[0] = '\0';
        gm.dirty = true;
    }
    gm.lock.unlock();
}

const char *jobs_save_as(int id, const char *name) {
    std::lock_guard lock(gm.lock);
    job *j = find_job(id);
    if (!j || !j->needs_name || !name) return "This download is no longer waiting for a name.";
    if (publish(j, name)) return nullptr;
    static thread_local char message[sizeof j->error];
    snprintf(message, sizeof message, "%s", j->error);
    return message;
}

/**
 * \brief Kill the job's process group, delete its part files and drop the row.
 */
void jobs_cancel(int id) {
    gm.lock.lock();
    child_slot *s = find_slot(id);
    if (s) {
        if (s->native) s->native.reset();
        else proc_signal(&s->cp, PROC_KILL);
        s->job_id = -1;          /* orphan the slot; reap() frees it */
    }
    for (int i = 0; i < gm.list.count; i++) {
        if (gm.list.items[i].id != id) continue;
        job &item = gm.list.items[i];
        if (item.stage[0]) output_discard(item);
        else if (item.state != JOB_DONE) drop_part(&item);
        remove_at(i);
        gm.dirty = true;
        break;
    }
    gm.lock.unlock();
}

/**
 * \brief Requeue a failed or paused job; the part file is kept for resume.
 */
static void requeue(job *j, const resolved_media &media) {
    apply_media(j, media);
    j->state = JOB_QUEUED;
    j->progress = 0;
    j->speed = 0;
    j->eta_seconds = -1;
    j->error[0] = '\0';
    gm.dirty = true;
}

void jobs_retry(int id) {
    std::lock_guard lock(gm.lock);
    job *j = find_job(id);
    if (!j || j->needs_name || (j->state != JOB_FAILED && j->state != JOB_PAUSED)) return;
    if (child_slot *s = find_slot(id)) {
        if (s->native) s->native.reset();
        else proc_signal(&s->cp, PROC_KILL);
        s->job_id = -1;
    }
    if (j->media.url[0]) j->direct = false;
    requeue(j, {});
}

void jobs_retry_with_media(int id, const resolved_media &media) {
    if (strncmp(media.url, "https://", 8) && strncmp(media.url, "http://", 7)) return;
    std::lock_guard lock(gm.lock);
    job *j = find_job(id);
    if (!j || j->state != JOB_FAILED) return;
    /* Format IDs belong to the old source and may not exist on the new one. */
    j->format = 0;
    j->format_selector[0] = '\0';
    j->format_label[0] = '\0';
    j->direct = true;
    requeue(j, media);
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
        if (s->native) s->native->pause(true);
        else proc_signal(&s->cp, PROC_STOP);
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
            output_discard(gm.list.items[i]);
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
