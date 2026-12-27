/**
 * \file job_presentation.cpp
 * \brief Shared presentation mapping for job states and sidebar filters.
 */
#include "job_presentation.h"
#include "ui.h"

const char *ui_job_icon(job_state state) {
    switch (state) {
    case JOB_DOWNLOADING: return CUI_ICON_DOWNLOAD;
    case JOB_MERGING: return CUI_ICON_LOADER_CIRCLE;
    case JOB_PAUSED: return CUI_ICON_PAUSE;
    case JOB_DONE: return CUI_ICON_CIRCLE_CHECK;
    case JOB_FAILED: return CUI_ICON_CIRCLE_ALERT;
    default: return CUI_ICON_CIRCLE;
    }
}

cui_color ui_job_color(job_state state) {
    switch (state) {
    case JOB_DOWNLOADING: return CUI_COLOR_ACCENT;
    case JOB_MERGING: return CUI_COLOR_WARNING;
    case JOB_PAUSED: return CUI_COLOR_WARNING;
    case JOB_DONE: return CUI_COLOR_SUCCESS;
    case JOB_FAILED: return CUI_COLOR_DANGER;
    default: return CUI_COLOR_TEXT_MUTED;
    }
}

cui_tone ui_job_tone(job_state state) {
    switch (state) {
    case JOB_DOWNLOADING: return CUI_TONE_ACCENT;
    case JOB_MERGING: return CUI_TONE_WARNING;
    case JOB_DONE: return CUI_TONE_SUCCESS;
    case JOB_FAILED: return CUI_TONE_DANGER;
    default: return CUI_TONE_NEUTRAL;
    }
}

const char *ui_filter_label(int filter) {
    switch (filter) {
    case DL_FILTER_DOWNLOADING: return "Downloading";
    case DL_FILTER_QUEUED: return "Queued";
    case DL_FILTER_PAUSED: return "Paused";
    case DL_FILTER_DONE: return "Done";
    case DL_FILTER_FAILED: return "Failed";
    default: return "All downloads";
    }
}

const char *ui_filter_icon(int filter) {
    switch (filter) {
    case DL_FILTER_DOWNLOADING: return CUI_ICON_DOWNLOAD;
    case DL_FILTER_QUEUED: return CUI_ICON_CLOCK;
    case DL_FILTER_PAUSED: return CUI_ICON_PAUSE;
    case DL_FILTER_DONE: return CUI_ICON_CIRCLE_CHECK;
    case DL_FILTER_FAILED: return CUI_ICON_CIRCLE_ALERT;
    default: return CUI_ICON_DOWNLOAD;
    }
}

cui_color ui_filter_color(int filter) {
    switch (filter) {
    case DL_FILTER_DOWNLOADING: return CUI_COLOR_ACCENT;
    case DL_FILTER_QUEUED: return CUI_COLOR_TEXT_MUTED;
    case DL_FILTER_PAUSED: return CUI_COLOR_WARNING;
    case DL_FILTER_DONE: return CUI_COLOR_SUCCESS;
    case DL_FILTER_FAILED: return CUI_COLOR_DANGER;
    default: return CUI_COLOR_ACCENT;
    }
}
