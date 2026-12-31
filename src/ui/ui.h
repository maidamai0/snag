/**
 * \file ui.h
 * \brief Screen state and the panel draw functions. The window thread owns all
 *        of it; nothing here is shared with the manager thread.
 */
#pragma once

#include <cui/cui.h>
#include <stdbool.h>

#include "deps.h"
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
 * \brief Add download dialog state and its background format probe.
 */
typedef struct {
    char url[512];
    int format_idx;
    int folder_idx;
    bool open;                  /**< the dialog is being drawn */
    bool was_open;              /**< open in the previous frame */
    unsigned seq;               /**< open counter: fresh input id so autofocus runs */
    bool want_add;              /**< the dialog was submitted */
    char probe_url[512];        /**< URL the active probe was started for */
    unsigned probe_gen;         /**< nonzero while a format probe owns the slot */
    bool want_browser;          /**< open the picker without submitting */
    dl_formats_snapshot probe;  /**< only valid for probe_url */
} ui_add_state;

/**
 * \brief Settings dialog state and the settings mirrored from the manager.
 */
typedef struct {
    bool open;                  /**< the dialog is being drawn */
    bool want_open;             /**< the gear was clicked; main opens the dialog */
    bool want_save;             /**< Save was clicked */
    dl_settings editing;        /**< the dialog's working copy */
    char out_dir[DL_SETTINGS_OUT_DIR]; /**< current settings, mirrored each frame */
} ui_settings_state;

/**
 * \brief Setup dialog state and the last external tool scan.
 */
typedef struct {
    dl_tool_status tools;       /**< last dependency scan */
    bool open;                  /**< the setup dialog is being drawn */
    bool want_open;             /**< sidebar asked to re-scan and open the dialog */
    bool want_check;            /**< Check again was clicked */
} ui_setup_state;

/**
 * \brief Actions the panels ask main to carry out after drawing.
 *
 * Index fields refer to the jobs snapshot drawn in the same frame; -1 means
 * no request.
 */
typedef struct {
    bool pause_all;
    bool clear_finished;
    bool batch_pause;           /**< pause every selected job */
    bool batch_resume;          /**< resume every selected job */
    int browser_id;             /**< failed job to open in WebView, or zero */
    bool batch_retry;           /**< retry every selected job */
    bool batch_cancel;          /**< remove every selected job */
    int reveal;                 /**< job index to reveal, or -1 */
    int pause;                  /**< job index, or -1 */
    int resume;
    int retry;
    int cancel;
} ui_action_wants;

/**
 * \brief Everything the window thread keeps between frames.
 *
 * Panels never call the manager directly for actions; they set fields in
 * wants and main carries them out after drawing.
 */
typedef struct {
    job_list *jobs;             /**< read-only view for the frame */
    int tab;                    /**< DL_FILTER_* */
    int selected;               /**< focused row for the detail pane */
    int selected_ids[DL_MAX_JOBS]; /**< job ids marked for batch actions */
    int selected_count;
    int select_anchor;          /**< job id where a shift-click range starts, 0 when none */
    unsigned seen_done;         /**< last done_count the toast has already shown */
    int theme_mode;             /**< theme currently applied: 0 light, 1 dark, 2 system */
    float sidebar_width;        /**< current sidebar width in logical points */
    bool sidebar_collapsed;     /**< true when the sidebar is hidden */
    bool sidebar_dragging;      /**< true while dragging the sidebar resize edge */
    char search[128];
    ui_add_state add;
    struct {
        int id;                 /**< Only one filename prompt can be active. */
        int request;            /**< Reopen a deferred row from its menu. */
        unsigned seq;
        char name[256];
        char error[160];
        int later[DL_MAX_JOBS]; /**< Deferred rows can reopen via the ⋯ menu. */
        int count;
    } rename;
    ui_settings_state settings;
    ui_setup_state setup;
    ui_action_wants wants;
} app_ui;

/**
 * \brief True when a job state passes a sidebar filter.
 */
bool ui_filter_matches(int filter, job_state state);

/**
 * \brief True when the job id is marked for batch actions.
 */
bool ui_selection_has(const app_ui *s, int id);

/**
 * \brief Mark or unmark one job id for batch actions.
 *
 * Ignores ids that are already in the requested state. The selection holds
 * at most DL_MAX_JOBS ids; adding past that is ignored.
 */
void ui_selection_set(app_ui *s, int id, bool on);

/**
 * \brief Drop every selected job id and the shift-click anchor.
 */
void ui_selection_clear(app_ui *s);

/**
 * \brief Drop selected ids that left the queue or the current filter/search.
 */
void ui_selection_prune(app_ui *s);

/**
 * \brief Select every job visible under the active filter and search text.
 */
void ui_selection_select_all_visible(app_ui *s);

/**
 * \brief True when a job passes the active sidebar filter and search text.
 */
bool ui_job_visible(const app_ui *s, const job *j);

/**
 * \brief True when the detail pane should be drawn for the current selection.
 *
 * The pane hides when the library is empty, the selection is invalid, or the
 * selected job is filtered out of the list.
 */
bool ui_detail_visible(const app_ui *s);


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
 * \brief Draw the compact live speed gauge and rate text.
 *
 * Non-interactive, so it can live in the macOS unified title bar band or in
 * the queue header when there is no overlapping title bar.
 */
void ui_speed_readout(cui_ctx *ui, const app_ui *s);

/**
 * \brief Draw the search field, Pause all, Clear finished, and Add download controls.
 */
void ui_queue_actions(cui_ctx *ui, app_ui *s);

/**
 * \brief Draw the detail pane for s->selected, with thumbnail and log.
 *
 * Loads and caches one thumbnail texture for the selected job; safe to call
 * every frame. Does nothing to the manager besides setting want_* fields.
 */
void ui_detail(cui_ctx *ui, app_ui *s);


/**
 * \brief Draw the setup dialog while s->setup_open is true.
 *
 * Lists required tools with Found or Missing status and the platform install
 * command for missing ones. Check again sets want_check_tools; Later closes.
 */
void ui_setup_dialog(cui_ctx *ui, app_ui *s);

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

