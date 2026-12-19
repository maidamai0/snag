/**
 * \file ytdlp.h
 * \brief Spawning yt-dlp for one job and reading its line protocol.
 *
 * Protocol lines, tab separated, on merged stdout+stderr:
 *   META  title  duration  ext
 *   DL    downloaded  total  total_estimate  speed  eta
 *   FINAL filepath
 * Everything else is human text for the log.
 */
#ifndef DL_YTDLP_H
#define DL_YTDLP_H

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

#include "jobs.h"

typedef struct {
    pid_t pid;
    int fd;                 /**< read end of the merged output pipe, -1 when idle */
} child_proc;

/** Start yt-dlp for a job. The child runs in its own process group.
 *  \param limit bytes per second, or 0 for no limit */
bool ytdlp_spawn(const job *j, double limit, child_proc *out);

/** Send a signal to the child's whole process group. */
void ytdlp_kill(const child_proc *c, int sig);

/**
 * Apply one protocol line to the job.
 * \return true when the line was a protocol line (META/DL/FINAL)
 */
bool ytdlp_parse_line(job *j, const char *line);

/**
 * Read aria2c's console readout line, e.g.
 *   [#c685fd 1.9MiB/11MiB(16%) CN:1 DL:0.9MiB ETA:9s]
 * yt-dlp fires its own progress hook only when a file completes, so this is
 * where live progress, speed and ETA come from with the aria2c downloader.
 * \return true when the line was an aria2c readout
 */
bool aria2_progress_line(job *j, const char *line);

#endif /* DL_YTDLP_H */
