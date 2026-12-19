/**
 * \file ui.h
 * \brief Screen state and the panel draw functions. The window thread owns all
 *        of it; nothing here is shared with the manager thread.
 */
#pragma once

#include <cui/cui.h>
#include <stdbool.h>

#include "jobs.h"

/**
 * \brief Sidebar filters. Order matches the nav items.
 */
enum {
    DL_FILTER_ALL = 0,
    DL_FILTER_DOWNLOADING,
    DL_FILTER_QUEUED,
    DL_FILTER_PAUSED,
    DL_FILTER_DONE,
    DL_FILTER_FAILED,
    DL_FILTER_COUNT,
};

/**
 * \brief Everything the window thread keeps between frames.
 *
 * Panels never call the manager directly for actions; they set the
 * want_* fields and main.c carries them out after drawing. Index fields
 * refer to the jobs snapshot drawn in the same frame.
 */
typedef struct {
    job_list *jobs;         /**< read-only view for the frame */
    char url[512];
    int format_idx;
    int folder_idx;
    int tab;                /**< DL_FILTER_* */
    int selected;
    unsigned seen_done;     /**< last done_count the toast has already shown */
    int theme_mode;         /**< theme currently applied: 0 light, 1 dark, 2 system */
    char search[128];

    /* settings dialog */
    bool want_settings;         /**< the gear was clicked; main opens the dialog */
    bool settings_open;         /**< the dialog is being drawn */
    bool want_save_settings;
    dl_settings editing;        /**< the dialog's working copy */
    char out_dir[DL_SETTINGS_OUT_DIR];  /**< current settings, mirrored each frame */

    /* add dialog */
    bool add_open;              /**< the add dialog is being drawn */
    bool add_was_open;          /**< add_open in the previous frame */
    unsigned add_seq;           /**< open counter: fresh input id so autofocus runs */
    bool want_add;              /**< the dialog was submitted */

    bool want_pause_all;
    bool want_clear_finished;
    int want_open;          /**< job index to reveal, or -1 */
    int want_pause;         /**< job index, or -1 */
    int want_resume;
    int want_retry;
    int want_cancel;
} app_ui;

/**
 * \brief True when a job state passes a sidebar filter.
 */
bool ui_filter_matches(int filter, job_state state);


/**
 * \brief Draw the sidebar: Library filters with live counts, Settings.
 *
 * Clicks set s->tab or s->want_settings; main opens the dialog next frame.
 */
void ui_sidebar(cui_ctx *ui, app_ui *s);

/**
 * \brief Draw the queue panel: header controls and the filtered job list.
 *
 * Row clicks update s->selected. Header and row buttons set s->add_open or
 * the want_* fields; the panel never calls the manager itself.
 */
void ui_queue(cui_ctx *ui, app_ui *s);

/**
 * \brief Draw the detail pane for s->selected, with thumbnail and log.
 *
 * Loads and caches one thumbnail texture for the selected job; safe to call
 * every frame. Does nothing to the manager besides setting want_* fields.
 */
void ui_detail(cui_ctx *ui, app_ui *s);


/**
 * \brief Draw the Add download dialog while s->add_open is true.
 *
 * Submit sets s->want_add and closes; outside submit the URL text stays.
 */
void ui_add_dialog(cui_ctx *ui, app_ui *s);

/**
 * \brief Draw the settings dialog while s->settings_open is true.
 *
 * Fields edit s->editing; Save sets want_save_settings and closes. The theme
 * switch applies at once, even if the dialog is cancelled later.
 */
void ui_settings_dialog(cui_ctx *ui, app_ui *s);

