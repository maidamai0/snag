/**
 * \file job_presentation.h
 * \brief One mapping from job state and sidebar filter to icon, color and tone.
 *
 * Every panel reads these helpers so the sidebar, queue and detail pane stay
 * in step when a state is added or its look changes.
 */
#pragma once

#include <cui/cui.h>

#include "jobs.h"

/** \brief Format the recorded completion in local time. False for old or unfinished rows. */
bool ui_download_time(const job *j, char *out, size_t cap);

/**
 * \brief Leading glyph for a job state.
 */
const char *ui_job_icon(job_state state);

/**
 * \brief Semantic color for a job state icon.
 */
cui_color ui_job_color(job_state state);

/**
 * \brief Tone shared by progress bars and status badges.
 */
cui_tone ui_job_tone(job_state state);

/**
 * \brief Sidebar label for a DL_FILTER_* value.
 */
const char *ui_filter_label(int filter);

/**
 * \brief Sidebar glyph for a DL_FILTER_* value.
 */
const char *ui_filter_icon(int filter);
