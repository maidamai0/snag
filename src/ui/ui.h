/**
 * \file ui.h
 * \brief Screen state and the panel draw functions. The window thread owns all
 *        of it; nothing here is shared with the manager thread.
 */
#ifndef DL_UI_H
#define DL_UI_H

#include <cui/cui.h>
#include <stdbool.h>

#include "jobs.h"

/** Sidebar filters. Order matches the nav items. */
enum {
    DL_FILTER_ALL = 0,
    DL_FILTER_DOWNLOADING,
    DL_FILTER_QUEUED,
    DL_FILTER_PAUSED,
    DL_FILTER_DONE,
    DL_FILTER_FAILED,
    DL_FILTER_COUNT,
};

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
    /* actions the panels request this frame; main.c carries them out */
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

/** True when a job state passes a sidebar filter. */
bool ui_filter_matches(int filter, job_state state);

void ui_sidebar(cui_ctx *ui, app_ui *s);
void ui_queue(cui_ctx *ui, app_ui *s);
void ui_detail(cui_ctx *ui, app_ui *s);
void ui_add_dialog(cui_ctx *ui, app_ui *s);
void ui_settings_dialog(cui_ctx *ui, app_ui *s);

#endif /* DL_UI_H */
