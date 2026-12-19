/**
 * \file jobs.h
 * \brief The job table and the manager that runs it.
 *
 * Threading: the manager thread owns every field of job_list; the window
 * thread only reads a copy taken with jobs_snapshot(). All public functions
 * below are safe to call from the window thread.
 */
#ifndef DL_JOBS_H
#define DL_JOBS_H

#include <stdbool.h>
#include <stddef.h>

#define DL_MAX_JOBS 128
#define DL_SETTINGS_OUT_DIR 256

/** User settings. Persisted in ~/.config/dlmanager/settings.tsv. */
typedef struct {
    char out_dir[DL_SETTINGS_OUT_DIR];
    int concurrency;        /**< jobs that may run at once, 1..8 */
    double limit_bps;       /**< per-job speed limit, 0 = unlimited */
    int theme;              /**< 0 light, 1 dark, 2 follow the system */
} dl_settings;
#define DL_LOG_LINES 4
#define DL_LOG_LEN 160

typedef enum {
    JOB_QUEUED = 0,
    JOB_DOWNLOADING,
    JOB_MERGING,
    JOB_PAUSED,
    JOB_DONE,
    JOB_FAILED,
} job_state;

/** One selectable output format. The selector is yt-dlp's -f value. */
typedef struct {
    const char *label;
    const char *selector;
    bool merge;
} dl_format;

const dl_format *jobs_formats(int *count);

typedef struct {
    int id;                 /**< stable for the life of the job; control calls use it */
    char url[384];
    char title[160];
    char source[96];        /**< host and chosen format, shown under the title */
    char dir[256];
    char out_path[384];
    char part_path[384];    /**< the ".part" file, removed on cancel, kept on retry */
    int format;             /**< index into jobs_formats() */
    job_state state;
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

typedef struct {
    job items[DL_MAX_JOBS];
    int count;
    unsigned done_count;    /**< increments each time a job finishes; drives the toast */
    char last_done_title[160];
} job_list;

/** Start the manager thread. Call once at startup. */
void jobs_init(void);

/** Label shown in the status badge for a state. */
const char *job_state_label(job_state s);

/** Stop the manager thread and kill any running child. Call before destroy. */
void jobs_shutdown(void);

/**
 * Queue a new job. Returns its id, or -1 when the queue is full or the same
 * url is already live in that folder (two writers would clobber the files).
 */
int jobs_add(const char *url, int format, const char *dir);

/** Stop a running job's process group. Resumable. */
void jobs_pause(int id);

/** Let a paused job continue. */
void jobs_resume(int id);

/** Kill the job's process group, delete its part file, drop the row. */
void jobs_cancel(int id);

/** Put a failed or paused job back in the queue. Keeps the part file. */
void jobs_retry(int id);

/** Copy the current settings for the window thread. */
void jobs_get_settings(dl_settings *out);

/** Replace the settings. Applied at once, saved on the next manager tick. */
void jobs_set_settings(const dl_settings *s);

/** Change only the theme setting (0 light, 1 dark, 2 system) and save it. */
void jobs_set_theme(int theme);

/** Per-job speed limit in bytes per second; 0 removes it. Takes effect on the next start. */
void jobs_set_limit(double bytes_per_s);

/** Pause every running job. */
void jobs_pause_all(void);

/** Drop every finished (done or failed) row. */
void jobs_clear_finished(void);

/** Copy the job table for the window thread to draw. */
void jobs_snapshot(job_list *out);

/**
 * \brief Copy a UTF-8 string into dst, stopping at a complete character.
 *
 * snprintf cuts a multibyte character in half when the buffer is full; CUI
 * then cannot shape the text and draws an ellipsis. Invalid bytes are skipped
 * too (old queue files already hold half a character).
 */
void dl_utf8_copy(char *dst, size_t cap, const char *src);

/** Cache file path for a url's thumbnail. Same url gives the same path. */
void jobs_thumb_path(const char *url, char *out, size_t cap);

/** Append one line to the job's log ring. Called from the manager thread. */
void job_log_add(job *j, const char *line);

#endif /* DL_JOBS_H */
