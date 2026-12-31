/**
 * \file ytdlp.c
 * \brief Builds the yt-dlp command, spawns it, and parses its line protocol.
 */
#include "ytdlp.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>

#include "platform/platform.h"
#include "platform/process.h"

#define YTDLP "yt-dlp"

#define META_TEMPLATE \
    "before_dl:META\t%(title)s\t%(duration)s\t%(protocol)s\t%(ext)s\t%(filename)s" \
    "\t%(filesize,filesize_approx)s\t%(thumbnail)s"
#define DL_TEMPLATE \
    "download:DL\t%(progress.downloaded_bytes)s\t%(progress.total_bytes)s" \
    "\t%(progress.total_bytes_estimate)s\t%(progress.speed)s\t%(progress.eta)s" \
    "\t%(progress.filename)s"
#define FINAL_TEMPLATE "after_move:FINAL\t%(filepath)s"

/**
 * \brief A small argv builder: every string lives in its own slot, built before fork.
 */
typedef struct {
    char *argv[40];
    int argc;
    char buf[32][1024];
    int used;
} cmd;

/**
 * \brief Add one formatted argument and return its slot.
 *
 * Returns an empty string when the argv or slot storage is full, so the
 * caller never writes past the fixed arrays.
 */
static const char *cmd_addf(cmd *c, const char *fmt, ...) {
    if (c->argc >= 40 || c->used >= 32) return "";
    char *slot = c->buf[c->used++];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(slot, sizeof c->buf[0], fmt, ap);
    va_end(ap);
    c->argv[c->argc++] = slot;
    return slot;
}

/**
 * \brief Expand a leading "~" to the platform home directory.
 */
static const char *expand_home(const char *dir, char *buf, size_t cap) {
    if (dir[0] == '~' && (dir[1] == '/' || dir[1] == '\0')) {
        const char *home = platform_home();
        if (home && *home) {
            snprintf(buf, cap, "%s%s", home, dir + 1);
            return buf;
        }
    }
    return dir;
}

/**
 * \brief Turn a title into one literal file name for yt-dlp's -o template.
 *
 * yt-dlp only cleans the values it fills in itself, so characters that are
 * not allowed in file names, and "%", are handled here.
 */
static std::string literal_name(const char *title) {
    std::string out;
    for (const char *p = title; *p; p++) {
        if ((unsigned char)*p < 0x20 || strchr("/\\:*?\"<>|", *p)) out += '_';
        else if (*p == '%') out += "%%";
        else out += *p;
    }
    return out;
}

/**
 * \brief Fill the command line for one job. All strings are built before fork.
 *
 * \param c argv builder to fill
 * \param j job whose url, format and folder are used
 * \param limit bytes per second, or 0 for no speed limit
 */
static void build_cmd(cmd *c, const job *j, double limit) {
    dl_format legacy;
    jobs_legacy_format(j->format, &legacy);
    const dl_format *fmt = &legacy;
    const char *selector = j->format_selector[0] ? j->format_selector : fmt->selector;
    bool merge = j->format_selector[0] ? j->format_merge : fmt->merge;
    char dirbuf[512];
    const char *dir = expand_home(j->dir, dirbuf, sizeof dirbuf);

    cmd_addf(c, "%s", YTDLP);
    cmd_addf(c, "%s", "--no-simulate");
    cmd_addf(c, "%s", "--progress");
    cmd_addf(c, "%s", "--newline");
    cmd_addf(c, "%s", "--progress-delta");
    cmd_addf(c, "%s", "0.5");
    cmd_addf(c, "%s", "--print");
    cmd_addf(c, "%s", META_TEMPLATE);
    cmd_addf(c, "%s", "--progress-template");
    cmd_addf(c, "%s", DL_TEMPLATE);
    cmd_addf(c, "%s", "--print");
    cmd_addf(c, "%s", FINAL_TEMPLATE);
    cmd_addf(c, "%s", "--downloader");
    cmd_addf(c, "%s", "aria2c");
    cmd_addf(c, "%s", "--downloader-args");
    /* Retries matter: googlevideo sometimes drops a TLS handshake on one of
       aria2c's 16 connections, and aria2c aborts the whole file instead of
       opening a new one unless max-tries is raised. Do not turn off aria2's
       console readout: yt-dlp parses it for progress. */
    cmd_addf(c, "%s", "aria2c:--max-tries=10 --retry-wait=2");
    if (limit > 0) {
        /* yt-dlp passes this to aria2c and enforces it for HLS/ffmpeg too. */
        cmd_addf(c, "%s", "--limit-rate");
        cmd_addf(c, "%.0f", limit);
    }
    const bool resolved = j->media.url[0] != '\0';
    const char *referer = resolved ? j->media.referer : j->referer;
    const char *user_agent = resolved ? j->media.user_agent : j->user_agent;
    if (*referer) {
        cmd_addf(c, "%s", "--referer");
        cmd_addf(c, "%s", referer);
    }
    if (*user_agent) {
        cmd_addf(c, "%s", "--user-agent");
        cmd_addf(c, "%s", user_agent);
    }
    cmd_addf(c, "-f");
    cmd_addf(c, "%s", selector);
    if (merge) {
        cmd_addf(c, "%s", "--merge-output-format");
        cmd_addf(c, "%s", "mp4");
    }
    cmd_addf(c, "-o");
    /* a resolved stream has no title of its own, only a random file name */
    if (resolved) cmd_addf(c, "%s/%s.%%(ext)s", dir, literal_name(j->title).c_str());
    else cmd_addf(c, "%s/%%(title)s.%%(ext)s", dir);
    cmd_addf(c, "%s", "--no-playlist");
    cmd_addf(c, "%s", resolved ? j->media.url : j->url);
    c->argv[c->argc] = NULL;
}


/**
 * \brief Start yt-dlp for one job with merged output captured.
 */
bool ytdlp_spawn(const job *j, double limit, child_proc *out) {
    cmd c = { 0 };
    build_cmd(&c, j, limit);
    return proc_spawn((const char *const *)c.argv, true, out);
}


/**
 * \brief Split off one tab-separated field, in place.
 */
static char *take_field(char **p) {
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
 * \brief Parse a number field; "NA" or an empty field gives -1.
 */
static double num_or_neg1(const char *s) {
    if (!s || !*s) return -1;
    char *end = NULL;
    double v = strtod(s, &end);
    return end == s ? -1 : v;
}

/**
 * \brief Apply a META line: title, destination paths, size and thumbnail URL.
 *
 * Fields after the META tag are tab separated: title, duration, protocol, ext,
 * filename, filesize, thumbnail. "NA" means the field has no value.
 */
static void parse_meta(job *j, const char *line) {
    char buf[1024];
    snprintf(buf, sizeof buf, "%s", line + 5);
    char *p = buf;
    const char *title = take_field(&p);
    take_field(&p);                 /* duration, unused for now */
    const char *proto = take_field(&p);
    take_field(&p);                 /* ext, the format label already covers it */
    const char *dest = take_field(&p);
    double total = num_or_neg1(take_field(&p));
    const char *thumb = take_field(&p);
    if (proto) j->hls = strstr(proto, "m3u8") != NULL || strstr(proto, "hls") != NULL;
    if (title && *title && strcmp(j->title, j->url) == 0)
        dl_utf8_copy(j->title, sizeof j->title, title);
    if (thumb && *thumb && strcmp(thumb, "NA") != 0)
        snprintf(j->thumb_url, sizeof j->thumb_url, "%s", thumb);
    if (dest && *dest && strcmp(dest, "NA") != 0) {
        snprintf(j->part_path, sizeof j->part_path, "%s.part", dest);
        snprintf(j->out_path, sizeof j->out_path, "%s", dest);
    }
    if (total > 0) j->size_bytes = total;
}

/**
 * \brief Apply a DL line: bytes done, total, speed, ETA, current filename.
 *
 * Moves the job to MERGING once the reported progress reaches 100%.
 */
static void parse_dl(job *j, const char *line) {
    char buf[256];
    snprintf(buf, sizeof buf, "%s", line + 3);
    char *p = buf;
    double done = num_or_neg1(take_field(&p));
    double total = num_or_neg1(take_field(&p));
    double est = num_or_neg1(take_field(&p));
    double speed = num_or_neg1(take_field(&p));
    double eta = num_or_neg1(take_field(&p));
    const char *dest = take_field(&p);
    double size = total > 0 ? total : est;
    j->done_bytes = done > 0 ? done : 0;
    j->size_bytes = size;
    j->speed = speed > 0 ? speed : 0;
    j->eta_seconds = eta >= 0 ? (int)eta : -1;
    if (size > 0) {
        float f = (float)(j->done_bytes / size);
        j->progress = f < 0 ? 0 : f > 1 ? 1 : f;
    }
    /* aria2c leaves the bytes in "<dest>.part" until the file is complete;
       a cancel removes that file, a retry resumes from it */
    if (dest && *dest && strcmp(dest, "NA") != 0)
        snprintf(j->part_path, sizeof j->part_path, "%s.part", dest);
    /* all bytes in: yt-dlp is now moving or merging, not fetching */
    if (j->state == JOB_DOWNLOADING || j->state == JOB_MERGING)
        j->state = j->progress >= 0.999f ? JOB_MERGING : JOB_DOWNLOADING;
}

/**
 * \brief Apply one protocol line. Returns false for human text lines.
 */
bool ytdlp_parse_line(job *j, const char *line) {
    if (strncmp(line, "META\t", 5) == 0) {
        parse_meta(j, line);
        return true;
    }
    if (strncmp(line, "DL\t", 3) == 0) {
        parse_dl(j, line);
        return true;
    }
    if (strncmp(line, "FINAL\t", 6) == 0) {
        snprintf(j->out_path, sizeof j->out_path, "%s", line + 6);
        return true;
    }
    return false;
}


/**
 * \brief Parse an aria2c size token: "1.9MiB", "512KiB", "3B" to bytes.
 */
static double parse_size(const char *s) {
    char *end = NULL;
    double v = strtod(s, &end);
    if (end == s) return -1;
    if (*end == 'K') v *= 1024.0;
    else if (*end == 'M') v *= 1024.0 * 1024.0;
    else if (*end == 'G') v *= 1024.0 * 1024.0 * 1024.0;
    return v;
}

/**
 * \brief Parse an aria2c ETA token: "9s", "12m15s", "1h2m3s" to seconds.
 */
static int parse_eta(const char *s) {
    int total = 0;
    while (*s) {
        char *end = NULL;
        long v = strtol(s, &end, 10);
        if (end == s) break;
        if (*end == 'h') total += (int)v * 3600;
        else if (*end == 'm') total += (int)v * 60;
        else if (*end == 's') total += (int)v;
        if (*end == '\0') break;
        s = end + 1;
    }
    return total;
}

/**
 * \brief Apply one aria2c progress line; false when the line is not one.
 *
 * yt-dlp fires its own progress hook only when a file completes, so these
 * readouts are the live progress while aria2c writes the part file.
 */
bool aria2_progress_line(job *j, const char *line) {
    if (strncmp(line, "[#", 2) != 0) return false;
    const char *tok = strchr(line, ' ');
    const char *slash = tok ? strchr(tok, '/') : NULL;
    if (slash) {
        double done = parse_size(tok + 1);
        double total = parse_size(slash + 1);
        if (done >= 0) j->done_bytes = done;
        if (total > 0) {
            j->size_bytes = total;
            float f = (float)(j->done_bytes / total);
            j->progress = f < 0 ? 0 : f > 1 ? 1 : f;
        }
    }
    const char *dl = strstr(line, "DL:");
    if (dl) {
        double v = parse_size(dl + 3);
        if (v >= 0) j->speed = v;
    }
    const char *eta = strstr(line, "ETA:");
    if (eta) j->eta_seconds = parse_eta(eta + 4);
    if (j->state == JOB_DOWNLOADING || j->state == JOB_MERGING)
        j->state = j->progress >= 0.999f ? JOB_MERGING : JOB_DOWNLOADING;
    return true;
}
