/**
 * \file jobs.h
 * \brief The job table and the manager that runs it.
 *
 * Threading: the manager thread owns every field of job_list; the window
 * thread only reads a copy taken with jobs_snapshot(). All public functions
 * below are safe to call from the window thread.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <time.h>

#include "resolve.h"

#define DL_MAX_JOBS 128
#define DL_SETTINGS_OUT_DIR 256

/**
 * \brief User settings. Persisted in ~/.config/dlmanager/settings.tsv.
 */
typedef struct {
    char out_dir[DL_SETTINGS_OUT_DIR];
    int concurrency;        /**< jobs that may run at once, 1..8 */
    double limit_bps;       /**< per-job speed limit, 0 = unlimited */
    int theme;              /**< 0 light, 1 dark, 2 follow the system */
} dl_settings;
#define DL_LOG_LINES 4
#define DL_LOG_LEN 160

/**
 * \brief Job lifecycle states. The numeric values are saved in queue.tsv.
 */
typedef enum {
    JOB_QUEUED = 0,
    JOB_DOWNLOADING,
    JOB_MERGING,
    JOB_PAUSED,
    JOB_DONE,
    JOB_FAILED,
} job_state;

#define DL_FORMAT_LABEL_MAX 64
#define DL_FORMAT_SELECTOR_MAX 192
#define DL_PROBE_MAX_FORMATS 12

/**
 * \brief One selectable output format. The selector is yt-dlp's -f value.
 */
typedef struct {
    char label[DL_FORMAT_LABEL_MAX];       /**< user-facing resolution/ext/size */
    char selector[DL_FORMAT_SELECTOR_MAX]; /**< yt-dlp -f value */
    bool merge;                            /**< pass --merge-output-format mp4 */
    bool audio_only;                       /**< audio-only choice */
    bool direct;                           /**< native range check verified a direct file */
} dl_format;

/**
 * \brief Legacy fixed formats, kept for old queue files and tests.
 *
 * \param count optional; receives the number of formats
 * \return static array valid for the life of the process
 */
const dl_format *jobs_formats(int *count);

/**
 * \brief Map an old format index (0=1080p, 1=720p, 2=audio) to a format.
 */
void jobs_legacy_format(int index, dl_format *out);

/**
 * \brief Fallback format used when probing is unavailable or failed.
 */
void jobs_best_format(dl_format *out);

/**
 * \brief Background format probe state.
 */
typedef enum {
    DL_PROBE_IDLE = 0,
    DL_PROBE_RUNNING,
    DL_PROBE_READY,
    DL_PROBE_FAILED,
} dl_probe_state;

/** \brief Identify the source being checked, not the download executable. */
enum dl_source { DL_DIRECT, DL_YTDLP, DL_RESOLVER, DL_BROWSER };

/** \brief Only READY snapshots contain choices that passed a download test. */
typedef struct {
    dl_probe_state state;
    dl_source source;
    resolved_media media; /**< Temporary stream and headers, never queue metadata. */
    int count;
    dl_format items[DL_PROBE_MAX_FORMATS];
} dl_formats_snapshot;

/**
 * \brief Cancel the previous check and start discovery for a page. A browser
 * selection checks only that stream, never a different video on the page.
 */
unsigned jobs_probe_start(const char *url, const resolved_media *selection = nullptr);

/**
 * \brief Cancel a running probe when its generation still matches.
 */
void jobs_probe_cancel(unsigned generation);

/**
 * \brief Copy the probe result for a generation; false when it is stale.
 */
bool jobs_probe_get(unsigned generation, dl_formats_snapshot *out);

/**
 * \brief Parse one raw yt-dlp format line (exposed for tests).
 *
 * Call jobs_probe_reset before feeding lines and jobs_probe_take_formats to
 * copy the grouped result.
 */
void jobs_probe_reset(void);
bool jobs_probe_parse_line(const char *line);
int jobs_probe_take_formats(dl_format *out, int cap);

/**
 * \brief One download row. Fields marked unknown use -1.
 *
 * \c id stays the same for the life of the row; control calls use it, never
 * the row index, because a row can be removed while its child still runs.
 */
typedef struct {
    int id;                 /**< stable for the life of the job; control calls use it */
    char url[512];
    char referer[384];      /**< page URL passed as yt-dlp Referer; empty for direct jobs */
    char user_agent[256];   /**< page user agent passed to yt-dlp; empty for default */
    resolved_media media;   /**< One attempt only. Never persist signed URLs or capture headers. */
    char title[160];
    char source[96];        /**< host and chosen format, shown under the title */
    char dir[256];
    char out_path[1024];
    char stage[640];        /**< Private workspace, reused on resume. */
    char staged_name[768];  /**< Final basename reported after merging. */
    char suggested_name[256];
    bool needs_name;        /**< Download complete, awaiting exclusive save. */
    char part_path[1024];    /**< the ".part" file, removed on cancel, kept on retry */
    int format;             /**< legacy format index, kept for old queue files */
    char format_label[DL_FORMAT_LABEL_MAX];       /**< chosen format label */
    char format_selector[DL_FORMAT_SELECTOR_MAX]; /**< chosen yt-dlp -f value */
    bool direct;            /**< Prefer native transport for this source only. */
    bool format_merge;      /**< pass --merge-output-format mp4 */
    bool hls;               /**< runtime: this job resolved to an m3u8 stream */
    job_state state;
    time_t downloaded_at;    /**< Transfer completion, before any rename. Zero if unknown. */
    float progress;         /**< 0..1 of the bytes of the current file */
    double size_bytes;      /**< -1 when unknown */
    double done_bytes;
    double speed;           /**< bytes per second, 0 when unknown */
    int eta_seconds;        /**< -1 when unknown */
    char thumb_url[512];    /**< image URL from yt-dlp's META, empty when none */
    char thumb_path[512];   /**< cache file, named from a hash of the url */
    char error[160];
    char log[DL_LOG_LINES][DL_LOG_LEN];
    int log_count;
} job;

/**
 * \brief A snapshot of the job table handed to the window thread.
 */
typedef struct {
    job items[DL_MAX_JOBS];
    int count;
    unsigned done_count;    /**< increments each time a job finishes; drives the toast */
    char last_done_title[160];
} job_list;


/**
 * \brief Load settings and queue from disk and start the manager thread.
 *
 * Call once at startup, before any other job function. Jobs that were
 * downloading or queued when the app closed come back paused.
 */
void jobs_init(void);

/**
 * \brief Stop the manager thread, save state and kill any running child.
 *
 * Call once at shutdown, before destroying the window. Join and save happen
 * here, so no job function may be called afterwards.
 */
void jobs_shutdown(void);


/**
 * \brief Label shown in the status badge, rows and the detail pane.
 */
const char *job_state_label(job_state s);

/**
 * \brief Append one line to the job's log ring, keeping the last lines.
 *
 * Manager thread only; the ring holds DL_LOG_LINES lines.
 */
void job_log_add(job *j, const char *line);


/**
 * \brief Queue a new job.
 *
 * \param url page or media URL yt-dlp understands
 * \param format index into jobs_formats(); out-of-range values fall back to 0
 * \param dir output folder; stored as given, "~" expanded when spawned
 * \return the new job id (> 0), or -1 when the queue is full or the same url
 *         is already live in that folder (two writers would clobber files)
 */
int jobs_add(const char *url, int format, const char *dir);

/**
 * \brief Queue a job with page metadata captured by a WebView.
 *
 * \param url direct media URL for yt-dlp
 * \param format index into jobs_formats(); out-of-range values fall back to 0
 * \param dir output folder
 * \param referer page URL for --referer; may be nullptr or empty
 * \param user_agent browser UA for --user-agent; may be nullptr or empty
 * \param title initial readable title; nullptr or empty uses url
 * \return the new job id (> 0), or -1 when full or already live in that dir
 */
int jobs_add_ex(const char *url, int format, const char *dir,
                const char *referer, const char *user_agent, const char *title);

/**
 * \brief Queue a job with an explicit probed format choice.
 *
 * The label, selector and merge flag are saved with the job so the row and
 * detail pane show the real format after a restart. Temporary media is attached
 * before the manager can start the job, and never replaces the original URL.
 */
int jobs_add_format(const char *url, const dl_format *fmt, const char *dir,
                    const resolved_media &media);

/**
 * \brief Stop a running job's process group with SIGSTOP.
 *
 * No-op unless the job is downloading or merging and has a child. The part
 * file and the aria2 control file stay intact, so resuming is cheap.
 */
void jobs_pause(int id);

/**
 * \brief Let a paused job continue.
 *
 * With a live child this sends SIGCONT. A paused job restored from disk has
 * no child, so it is queued again. If another active job writes the same url
 * into the same folder, resuming is ignored to keep the output files sound.
 */
void jobs_resume(int id);

/** \brief Save an already downloaded file without replacing another file.
 * Returns a user-facing error on failure, or nullptr on success. */
const char *jobs_save_as(int id, const char *name);

/**
 * \brief Kill the job's process group, delete its part files and drop the row.
 *
 * The id is invalid after this call. Safe when the child already exited.
 */
void jobs_cancel(int id);

/**
 * \brief Requeue a failed or paused job; the part file is kept for resume.
 *
 * No-op for other states. A live paused child is killed first; the queued
 * job starts again on a later manager tick.
 */
void jobs_retry(int id);

/**
 * \brief Requeue only a still-failed job, keeping its original page for later retries.
 * The browser must finish before this call; no UI runs under the manager lock.
 */
void jobs_retry_with_media(int id, const resolved_media &media);

/**
 * \brief Pause every running job that has a live child.
 */
void jobs_pause_all(void);

/**
 * \brief Drop every finished (done or failed) row.
 */
void jobs_clear_finished(void);


/**
 * \brief Copy the current settings for the window thread.
 *
 * Never fails; writes the whole struct into out.
 */
void jobs_get_settings(dl_settings *out);

/**
 * \brief Replace the settings, clamping every value to its valid range.
 *
 * Applied at once; the manager thread saves the file on its next tick.
 */
void jobs_set_settings(const dl_settings *s);

/**
 * \brief Change only the theme setting and schedule a save.
 *
 * \param theme 0 light, 1 dark, 2 follow the system; other values give 2
 */
void jobs_set_theme(int theme);

/**
 * \brief Per-job speed limit in bytes per second; 0 removes it.
 *
 * Takes effect on the next job start, not on a running download.
 */
void jobs_set_limit(double bytes_per_s);


/**
 * \brief Copy the job table for the window thread to draw.
 *
 * Copies under the manager lock; the copy has no pointers into live state.
 */
void jobs_snapshot(job_list *out);

/**
 * \brief Copy a UTF-8 string into dst, stopping at a complete character.
 *
 * snprintf cuts a multibyte character in half when the buffer is full; CUI
 * then cannot shape the text and draws an ellipsis. Invalid bytes are skipped
 * too (old queue files already hold half a character).
 */
void dl_utf8_copy(char *dst, size_t cap, const char *src);

/**
 * \brief Cache file path for a url's thumbnail. Same url gives the same path.
 *
 * The path lives in the config directory. out is empty when HOME is unset.
 */
void jobs_thumb_path(const char *url, char *out, size_t cap);

