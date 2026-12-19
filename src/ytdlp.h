/**
 * \file ytdlp.h
 * \brief Spawning yt-dlp for one job and reading its line protocol.
 *
 * Protocol lines, tab separated, on merged stdout+stderr:
 *   META  title  duration  ext  filename  filesize  thumbnail
 *   DL    downloaded  total  total_estimate  speed  eta  filename
 *   FINAL filepath
 * Everything else is human text for the log.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "jobs.h"
#include "platform/process.h"


/**
 * \brief Start yt-dlp for a job and capture its merged output.
 *
 * The child runs in its own process group on Unix and its own process on
 * Windows. proc_signal reaches yt-dlp and the aria2c it spawns together.
 *
 * \param j job whose url, format and folder go on the command line
 * \param limit bytes per second, or 0 for no limit
 * \param out receives the child process and pipe handle
 * \return false when the child could not be started
 */
bool ytdlp_spawn(const job *j, double limit, child_proc *out);


/**
 * \brief Apply one protocol line to the job.
 *
 * \return true when the line was a protocol line (META/DL/FINAL)
 */
bool ytdlp_parse_line(job *j, const char *line);

/**
 * \brief Read aria2c's console readout line, e.g.
 *   [#c685fd 1.9MiB/11MiB(16%) CN:1 DL:0.9MiB ETA:9s]
 *
 * yt-dlp fires its own progress hook only when a file completes, so this is
 * where live progress, speed and ETA come from with the aria2c downloader.
 *
 * \return true when the line was an aria2c readout
 */
bool aria2_progress_line(job *j, const char *line);

