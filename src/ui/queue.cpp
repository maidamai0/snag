/**
 * \file queue.c
 * \brief The queue panel: header controls, the job list, and per-row actions.
 */
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ui.h"
#include "cui_cpp.h"
#include "job_presentation.h"
#include "platform/mac_theme.h"
#include "tokens.h"
#include "widgets.h"

namespace tok = ui_tokens;

/**
 * \brief Case-insensitive substring test.
 */
static bool contains_ci(const char *hay, const char *needle) {
    if (!needle[0]) return true;
    size_t n = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t k = 0;
        while (k < n && p[k] && tolower((unsigned char)p[k]) == tolower((unsigned char)needle[k]))
            k++;
        if (k == n) return true;
    }
    return false;
}

/**
 * \brief Format a byte count as a short size string.
 */
static void fmt_size(char *buf, size_t cap, double bytes) {
    if (bytes < 0) { snprintf(buf, cap, "—"); return; }
    if (bytes >= 1e9) snprintf(buf, cap, "%.2f GB", bytes / 1e9);
    else if (bytes >= 1e6) snprintf(buf, cap, "%.0f MB", bytes / 1e6);
    else if (bytes >= 1e3) snprintf(buf, cap, "%.0f KB", bytes / 1e3);
    else snprintf(buf, cap, "%.0f B", bytes);
}

/**
 * \brief Format a byte rate as a short speed string.
 */
static void fmt_speed(char *buf, size_t cap, double bytes_per_s) {
    if (bytes_per_s <= 0) { snprintf(buf, cap, "— MB/s"); return; }
    if (bytes_per_s >= 1e6) snprintf(buf, cap, "%.1f MB/s", bytes_per_s / 1e6);
    else snprintf(buf, cap, "%.0f KB/s", bytes_per_s / 1e3);
}


/**
 * \brief Input for the total-speed gauge painter.
 */
typedef struct gauge_data {
    cui_color color;   /**< arc and needle color, chosen from the total rate */
} gauge_data;

/**
 * \brief Paint a 240-degree speedometer arc with a needle.
 *
 * Coordinates follow the 24-unit Lucide gauge grid so the stroke scales with
 * the canvas box.
 */
static void paint_gauge(cui_ctx *ui, cui_rect r, void *user) {
    const gauge_data *d = (const gauge_data *)user;
    float s = (r.w < r.h ? r.w : r.h) / 24.0f;
    if (s <= 0) return;
    cui_vec2 c = { r.x + 12.0f * s, r.y + 14.0f * s };
    const float pi = 3.14159265358979323846f;
    float a0 = 150.0f * pi / 180.0f;
    float a1 = 390.0f * pi / 180.0f;
    float thick = 2.0f * s;
    cui_draw_arc(ui, c, 10.0f * s, a0, a1, thick, d->color);
    cui_vec2 hand = { c.x + 4.0f * s, c.y - 4.0f * s };
    cui_draw_line(ui, c, hand, thick, d->color);
    float cap = thick * 0.5f;
    cui_vec2 e0 = { c.x + 10.0f * s * (float)cos(a0), c.y + 10.0f * s * (float)sin(a0) };
    cui_vec2 e1 = { c.x + 10.0f * s * (float)cos(a1), c.y + 10.0f * s * (float)sin(a1) };
    cui_draw_circle(ui, e0, cap, d->color);
    cui_draw_circle(ui, e1, cap, d->color);
    cui_draw_circle(ui, hand, cap, d->color);
}


/**
 * \brief Short line under the progress bar, chosen from the job state.
 */
static void progress_text(const job *j, char *line, size_t cap) {
    if (j->state == JOB_DOWNLOADING && j->size_bytes > 0 && j->eta_seconds >= 0)
        snprintf(line, cap, "%d%% · %d:%02d left",
                 (int)(j->progress * 100), j->eta_seconds / 60, j->eta_seconds % 60);
    else if (j->state == JOB_DOWNLOADING && j->size_bytes > 0)
        snprintf(line, cap, "%d%%", (int)(j->progress * 100));
    else if (j->state == JOB_DOWNLOADING)
        snprintf(line, cap, "%.1f MB", j->done_bytes / 1e6);
    else if (j->state == JOB_DONE)
        snprintf(line, cap, "100%% · done");
    else
        snprintf(line, cap, "— MB/s");
}

/**
 * \brief Progress cell: a bar plus a line of text under it.
 */
static void progress_cell(cui_ctx *ui, const job *j) {
    char line[64];
    progress_text(j, line, sizeof line);
    /* no total size yet: a moving bar reads better than an empty one */
    bool moving = j->state == JOB_MERGING ||
                  (j->state == JOB_DOWNLOADING && j->size_bytes <= 0);

    cui_column(ui, .width = CUI_FILL, .gap = tok::space_1) {
        cui_progress(ui, j->progress,
                     .indeterminate = moving, .tone = ui_job_tone(j->state), .height = 5);
        cui_text(ui, line, .size = 12, .color = CUI_COLOR_TEXT_MUTED,
                 .nowrap = true, .tabular = true);
    }
}

/**
 * \brief Status badge for one job.
 */
static void status_cell(cui_ctx *ui, const job *j) {
    ui_status_pill(ui, job_state_label(j->state), ui_job_color(j->state));
}


/**
 * \brief Whether a job passes the sidebar filter and the search field.
 */
bool ui_job_visible(const app_ui *s, const job *j) {
    if (!ui_filter_matches(s->tab, j->state)) return false;
    return contains_ci(j->title, s->search) || contains_ci(j->url, s->search);
}

/**
 * \brief Position of a job id in the selection list, or -1.
 */
static int selection_index(const app_ui *s, int id) {
    for (int i = 0; i < s->selected_count; i++)
        if (s->selected_ids[i] == id) return i;
    return -1;
}

bool ui_selection_has(const app_ui *s, int id) {
    return selection_index(s, id) >= 0;
}

void ui_selection_set(app_ui *s, int id, bool on) {
    int idx = selection_index(s, id);
    if (on && idx < 0 && s->selected_count < DL_MAX_JOBS)
        s->selected_ids[s->selected_count++] = id;
    else if (!on && idx >= 0)
        s->selected_ids[idx] = s->selected_ids[--s->selected_count];
}

void ui_selection_clear(app_ui *s) {
    s->selected_count = 0;
    s->select_anchor = 0;
}

void ui_selection_prune(app_ui *s) {
    int kept = 0;
    bool anchor_kept = false;
    for (int i = 0; i < s->selected_count; i++) {
        int id = s->selected_ids[i];
        const job *j = NULL;
        for (int k = 0; k < s->jobs->count; k++) {
            if (s->jobs->items[k].id == id) { j = &s->jobs->items[k]; break; }
        }
        if (!j || !ui_job_visible(s, j)) continue;
        s->selected_ids[kept++] = id;
        if (id == s->select_anchor) anchor_kept = true;
    }
    s->selected_count = kept;
    if (!anchor_kept) s->select_anchor = 0;
}

void ui_selection_select_all_visible(app_ui *s) {
    ui_selection_clear(s);
    for (int i = 0; i < s->jobs->count; i++) {
        const job *j = &s->jobs->items[i];
        if (ui_job_visible(s, j)) ui_selection_set(s, j->id, true);
    }
}

/**
 * \brief Position of a job id in the snapshot, or -1.
 */
static int job_index_by_id(const app_ui *s, int id) {
    for (int i = 0; i < s->jobs->count; i++)
        if (s->jobs->items[i].id == id) return i;
    return -1;
}

/**
 * \brief Mark every visible row between the anchor and target as selected.
 */
static void select_range(app_ui *s, int anchor_id, int target_index) {
    int from = job_index_by_id(s, anchor_id);
    if (from < 0) from = target_index;
    int lo = from < target_index ? from : target_index;
    int hi = from < target_index ? target_index : from;
    ui_selection_clear(s);
    for (int i = lo; i <= hi; i++) {
        const job *j = &s->jobs->items[i];
        if (ui_job_visible(s, j)) ui_selection_set(s, j->id, true);
    }
    s->select_anchor = anchor_id;
}

/**
 * \brief Row click: plain selects one, primary toggles, shift extends a range.
 */
static void handle_row_click(cui_ctx *ui, app_ui *s, const job *j, int index) {
    int mods = cui_key_mods(ui);
    if (mods & CUI_MOD_PRIMARY) {
        ui_selection_set(s, j->id, !ui_selection_has(s, j->id));
        s->select_anchor = j->id;
    } else if (mods & CUI_MOD_SHIFT) {
        select_range(s, s->select_anchor, index);
    } else {
        ui_selection_clear(s);
        ui_selection_set(s, j->id, true);
        s->select_anchor = j->id;
    }
    s->selected = index;
}

/**
 * \brief True when the detail pane has a visible selected job to show.
 */
bool ui_detail_visible(const app_ui *s) {
    if (s->jobs->count == 0 || s->selected < 0 || s->selected >= s->jobs->count)
        return false;
    return ui_job_visible(s, &s->jobs->items[s->selected]);
}

/**
 * \brief Total speed of all running jobs.
 */
static double total_speed(const app_ui *s) {
    double speed = 0;
    for (int i = 0; i < s->jobs->count; i++) {
        const job *j = &s->jobs->items[i];
        if (j->state == JOB_DOWNLOADING || j->state == JOB_MERGING) speed += j->speed;
    }
    return speed;
}


/**
 * \brief The contextual quick action: one icon button, always visible.
 */
static void quick_action(cui_ctx *ui, app_ui *s, const job *j, int index) {
    switch (j->state) {
    case JOB_DOWNLOADING:
    case JOB_MERGING:
        if (cui_icon_button(ui, CUI_ICON_PAUSE, .variant = CUI_BUTTON_GHOST,
                            .size = CUI_SIZE_SM, .tooltip = "Pause"))
            s->wants.pause = index;
        break;
    case JOB_PAUSED:
        if (cui_icon_button(ui, CUI_ICON_PLAY, .variant = CUI_BUTTON_GHOST,
                            .size = CUI_SIZE_SM, .tooltip = "Resume"))
            s->wants.resume = index;
        break;
    case JOB_FAILED:
        if (cui_icon_button(ui, CUI_ICON_REFRESH_CW, .variant = CUI_BUTTON_GHOST,
                            .size = CUI_SIZE_SM, .tooltip = "Retry"))
            s->wants.retry = index;
        break;
    case JOB_DONE:
        if (cui_icon_button(ui, CUI_ICON_FOLDER_OPEN, .variant = CUI_BUTTON_GHOST,
                            .size = CUI_SIZE_SM, .tooltip = "Open folder"))
            s->wants.reveal = index;
        break;
    case JOB_QUEUED:
        if (cui_icon_button(ui, CUI_ICON_X, .variant = CUI_BUTTON_GHOST,
                            .size = CUI_SIZE_SM, .tooltip = "Remove from queue",
                            .color = CUI_COLOR_DANGER))
            s->wants.cancel = index;
        break;
    }
}

/**
 * \brief The row action cell: quick action plus the full menu.
 *
 * The caller must already be inside this row's id scope so the buttons and
 * the menu of each row keep their own state.
 */
static void row_actions(cui_ctx *ui, app_ui *s, const job *j, int index) {
    cui_row(ui, .width = CUI_FILL, .gap = 2,
            .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_END) {
        quick_action(ui, s, j, index);
        cui_menu(ui, "More actions", .variant = CUI_BUTTON_GHOST,
                 .placement = CUI_PLACE_BOTTOM_END, .icon_only = true) {
            if (j->state == JOB_DOWNLOADING || j->state == JOB_MERGING) {
                if (cui_menu_item(ui, "Pause", .icon = CUI_ICON_PAUSE))
                    s->wants.pause = index;
            } else if (j->state == JOB_PAUSED) {
                if (cui_menu_item(ui, "Resume", .icon = CUI_ICON_PLAY))
                    s->wants.resume = index;
            } else if (j->state == JOB_FAILED) {
                if (cui_menu_item(ui, "Retry", .icon = CUI_ICON_REFRESH_CW))
                    s->wants.retry = index;
            }
            if (cui_menu_item(ui, "Open folder", .icon = CUI_ICON_FOLDER_OPEN))
                s->wants.reveal = index;
            if (cui_menu_item(ui, "Copy link", .icon = CUI_ICON_COPY)) {
                cui_set_clipboard_text(ui, j->url);
                cui_toast(ui, "Link copied", .tone = CUI_TONE_SUCCESS);
            }
            cui_menu_separator(ui);
            const char *remove = j->state == JOB_QUEUED ? "Remove from queue"
                               : (j->state == JOB_DONE || j->state == JOB_FAILED)
                                     ? "Remove from list" : "Cancel and delete part";
            if (cui_menu_item(ui, remove, .icon = CUI_ICON_TRASH_2, .danger = true))
                s->wants.cancel = index;
        }
    }
}


/**
 * \brief Row background data: focus fill, batch-selected tint or hover fill.
 */
typedef struct { bool hovered, selected, checked; } row_bg;

/**
 * \brief Paint the row background; inset so stacked rows keep air between them.
 */
static void paint_row(cui_ctx *ui, cui_rect r, void *user) {
    row_bg *b = static_cast<row_bg *>(user);
    cui_rect fill = { r.x, r.y + 2, r.w, r.h - 4 };
    if (b->selected || b->checked) {
        cui_draw_rect(ui, fill, CUI_CORNERS(tok::radius_md),
                      cui_token_color(ui, CUI_TOKEN_ACCENT_SUBTLE));
        cui_rect bar = { r.x, r.y + 12, 3, r.h - 24 };
        cui_draw_rect(ui, bar, CUI_CORNERS(tok::radius_pill),
                      cui_token_color(ui, CUI_TOKEN_ACCENT));
    } else if (b->hovered) {
        cui_draw_rect(ui, fill, CUI_CORNERS(tok::radius_md),
                      cui_token_color(ui, CUI_TOKEN_HOVER));
    }
}

/**
 * \brief State icon, title and source line of a row.
 */
static void row_identity(cui_ctx *ui, const job *j) {
    cui_box(ui, .width = CUI_PX(28), .align = CUI_ALIGN_CENTER) {
        cui_icon(ui, ui_job_icon(j->state), 18, ui_job_color(j->state));
    }
    cui_column(ui, .width = CUI_FILL, .gap = 2, .justify = CUI_JUSTIFY_CENTER) {
        cui_text(ui, j->title, .font = CUI_FONT_MEDIUM, .nowrap = true);
        if (j->source[0])
            cui_text(ui, j->source, .size = 12, .color = CUI_COLOR_TEXT_MUTED,
                     .nowrap = true);
    }
}

/**
 * \brief Progress, size, speed and status cells of a row.
 */
static void row_metrics(cui_ctx *ui, const job *j) {
    cui_box(ui, .width = CUI_PX(150)) { progress_cell(ui, j); }

    char buf[32];
    fmt_size(buf, sizeof buf, j->size_bytes);
    cui_text(ui, buf,
             .color = CUI_COLOR_TEXT_SECONDARY, .align = CUI_TEXT_RIGHT, .nowrap = true,
             .tabular = true, .width = CUI_PX(64));

    fmt_speed(buf, sizeof buf, j->state == JOB_DOWNLOADING ? j->speed : 0);
    cui_text(ui, buf,
             .color = CUI_COLOR_TEXT_SECONDARY, .align = CUI_TEXT_RIGHT, .nowrap = true,
             .tabular = true, .width = CUI_PX(76));

    cui_box(ui, .width = CUI_PX(104), .align = CUI_ALIGN_START) { status_cell(ui, j); }
}

/**
 * \brief One row of the list: icon, name, progress, size, speed, status, actions.
 */
static void job_row(cui_ctx *ui, app_ui *s, const job *j, int index) {
    bool checked = ui_selection_has(s, j->id);
    cui_push_id_int(ui, j->id);
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL) {
        bool *hover = static_cast<bool *>(cui_state(ui, cui_make_id(ui, "row-bg"), sizeof(bool)));
        row_bg bg = { *hover, s->selected == index, checked };
        cui_canvas_result res = cui_canvas(ui, "row-bg", CUI_FILL, CUI_FILL,
                                           paint_row, &bg, sizeof bg);
        *hover = res.hovered;
        if (res.clicked) handle_row_click(ui, s, j, index);

        cui_row(ui, .width = CUI_FILL, .min_height = 64,
                .pad_x = tok::space_4, .pad_y = tok::space_3,
                .gap = tok::space_3, .align = CUI_ALIGN_CENTER) {
            row_identity(ui, j);
            row_metrics(ui, j);
            cui_box(ui, .width = CUI_PX(64)) { row_actions(ui, s, j, index); }
        }
    }
    cui_pop_id(ui);
}


/**
 * \brief Live total download speed gauge and tabular rate readout.
 */
void ui_speed_readout(cui_ctx *ui, const app_ui *s) {
    double speed = total_speed(s);
    gauge_data gd = { CUI_COLOR_ACCENT };
    char speed_text[32];
    snprintf(speed_text, sizeof speed_text, "%.1f MB/s", speed / 1e6);
    cui_row(ui, .gap = tok::space_2, .align = CUI_ALIGN_CENTER) {
        cui_canvas(ui, "total-speed-gauge", CUI_PX(16), CUI_PX(16),
                   paint_gauge, &gd, sizeof gd);
        cui_text(ui, speed_text, .size = 13, .color = CUI_COLOR_TEXT_SECONDARY,
                 .nowrap = true, .tabular = true);
    }
}

/**
 * \brief Search box, bulk queue actions, and Add download primary button.
 */
void ui_queue_actions(cui_ctx *ui, app_ui *s) {
    cui_search(ui, "queue-search", s->search, sizeof s->search,
               .placeholder = "Search downloads…",
               .size = CUI_SIZE_SM, .width = CUI_PX(200));
    if (cui_button(ui, "Pause all", .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM))
        s->wants.pause_all = true;
    if (cui_button(ui, "Clear finished", .variant = CUI_BUTTON_GHOST,
                   .size = CUI_SIZE_SM))
        s->wants.clear_finished = true;
    if (cui_button(ui, "Add download", .variant = CUI_BUTTON_PRIMARY,
                   .size = CUI_SIZE_SM, .icon = CUI_ICON_PLUS, .tooltip = "Add download",
                   .shortcut = "⌘N"))
        s->add.open = true;
}

/**
 * \brief Count of jobs visible under the active filter and search text.
 */
static int visible_count(const app_ui *s) {
    int n = 0;
    for (int i = 0; i < s->jobs->count; i++)
        if (ui_job_visible(s, &s->jobs->items[i])) n++;
    return n;
}

/**
 * \brief List toolbar: title, live summary, search and bulk actions.
 */
static void queue_toolbar(cui_ctx *ui, app_ui *s) {
    int n = visible_count(s);
    double speed = total_speed(s);
    char summary[64];
    snprintf(summary, sizeof summary, "%d %s · %.1f MB/s",
             n, n == 1 ? "item" : "items", speed / 1e6);

    cui_row(ui, .width = CUI_FILL, .pad_top = tok::space_4,
            .pad_bottom = tok::space_4, .gap = tok::space_3,
            .align = CUI_ALIGN_CENTER) {
        if (s->sidebar_collapsed) {
            if (cui_icon_button(ui, CUI_ICON_PANEL_LEFT,
                                .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM,
                                .tooltip = "Show sidebar (⌘\\)"))
                s->sidebar_collapsed = false;
            cui_gap(ui, tok::space_2);
        }
        cui_column(ui, .gap = 2, .justify = CUI_JUSTIFY_CENTER) {
            cui_text(ui, ui_filter_label(s->tab),
                     .font = CUI_FONT_MEDIUM, .size = 20, .nowrap = true);
            cui_text(ui, summary, .size = 12, .color = CUI_COLOR_TEXT_MUTED,
                     .nowrap = true, .tabular = true);
        }
        ui_window_drag_area(ui, "toolbar-drag");
        ui_queue_actions(ui, s);
    }
}

/**
 * \brief Title, description and icon for an empty queue view.
 */
static void queue_empty_text(const app_ui *s, const char **title,
                             const char **desc, const char **icon) {
    *icon = CUI_ICON_LIST;
    if (s->jobs->count == 0) {
        *title = "No downloads yet";
        *desc = "Paste a video link to start. Press ⌘N or use Add download.";
        *icon = CUI_ICON_DOWNLOAD;
        return;
    }
    if (s->search[0]) {
        *title = "No matches";
        *desc = "Try another search.";
        *icon = CUI_ICON_SEARCH;
        return;
    }
    switch (s->tab) {
    case DL_FILTER_DOWNLOADING:
        *title = "No downloads running";
        *desc = "Started downloads appear here.";
        *icon = CUI_ICON_DOWNLOAD;
        break;
    case DL_FILTER_QUEUED:
        *title = "Nothing queued";
        *desc = "New links wait here.";
        *icon = CUI_ICON_CLOCK;
        break;
    case DL_FILTER_PAUSED:
        *title = "Nothing paused";
        *desc = "Paused downloads appear here.";
        *icon = CUI_ICON_PAUSE;
        break;
    case DL_FILTER_DONE:
        *title = "No finished downloads";
        *desc = "Completed downloads appear here.";
        *icon = CUI_ICON_CIRCLE_CHECK;
        break;
    case DL_FILTER_FAILED:
        *title = "No failed downloads";
        *desc = "Everything in this filter is clear.";
        *icon = CUI_ICON_CIRCLE_ALERT;
        break;
    default:
        *title = "No downloads";
        *desc = "Nothing in this view.";
        *icon = CUI_ICON_DOWNLOAD;
        break;
    }
}

/**
 * \brief Bottom bar shown while rows are marked for batch actions.
 */
static void batch_bar(cui_ctx *ui, app_ui *s) {
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(72),
            .pad_bottom = tok::space_6, .align = CUI_ALIGN_END,
            .justify = CUI_JUSTIFY_CENTER) {
        if (s->selected_count < 2) {
            cui_box(ui, .width = CUI_PX(1), .height = CUI_PX(1));
        } else {
            bool any_running = false, any_paused = false, any_failed = false;
            for (int i = 0; i < s->selected_count; i++) {
                int idx = job_index_by_id(s, s->selected_ids[i]);
                if (idx < 0) continue;
                job_state st = s->jobs->items[idx].state;
                if (st == JOB_DOWNLOADING || st == JOB_MERGING) any_running = true;
                if (st == JOB_PAUSED) any_paused = true;
                if (st == JOB_FAILED) any_failed = true;
            }
            cui_color pill_bg = cui_token_color(ui, CUI_TOKEN_SURFACE_RAISED);
            pill_bg.a = 236;
            cui_row(ui, .height = CUI_PX(48), .pad_x = tok::space_4,
                    .gap = tok::space_2, .align = CUI_ALIGN_CENTER,
                    .bg = pill_bg,
                    .border_color = CUI_COLOR_BORDER_SUBTLE, .border = 1,
                    .radius = tok::radius_lg,
                    .elevation = CUI_ELEVATION_FLOATING) {
                char count[32];
                snprintf(count, sizeof count, "%d selected", s->selected_count);
                cui_text(ui, count, .font = CUI_FONT_MEDIUM, .size = 13,
                         .nowrap = true, .tabular = true);
                if (cui_icon_button(ui, CUI_ICON_X, .variant = CUI_BUTTON_GHOST,
                                    .size = CUI_SIZE_SM, .tooltip = "Clear selection"))
                    ui_selection_clear(s);
                cui_box(ui, .width = CUI_PX(1), .height = CUI_PX(20),
                        .bg = CUI_COLOR_BORDER_SUBTLE);
                if (any_running && cui_button(ui, "Pause", .variant = CUI_BUTTON_GHOST,
                                              .size = CUI_SIZE_SM, .icon = CUI_ICON_PAUSE))
                    s->wants.batch_pause = true;
                if (any_paused && cui_button(ui, "Resume", .variant = CUI_BUTTON_GHOST,
                                             .size = CUI_SIZE_SM, .icon = CUI_ICON_PLAY))
                    s->wants.batch_resume = true;
                if (any_failed && cui_button(ui, "Retry", .variant = CUI_BUTTON_GHOST,
                                             .size = CUI_SIZE_SM,
                                             .icon = CUI_ICON_REFRESH_CW))
                    s->wants.batch_retry = true;
                if (cui_button(ui, "Remove", .variant = CUI_BUTTON_GHOST,
                               .size = CUI_SIZE_SM, .icon = CUI_ICON_TRASH_2,
                               .color = CUI_COLOR_DANGER))
                    s->wants.batch_cancel = true;
            }
        }
    }
}

/**
 * \brief Scrollable filtered job list, or its empty-state text.
 */
static void queue_list(cui_ctx *ui, app_ui *s) {
    int visible = 0;
    for (int i = 0; i < s->jobs->count; i++)
        if (ui_job_visible(s, &s->jobs->items[i])) visible++;

    if (visible == 0) {
        const char *title, *desc, *icon;
        queue_empty_text(s, &title, &desc, &icon);
        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .pad = tok::space_6,
                   .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER) {
            cui_empty_state(ui, title, .icon = icon, .description = desc);
        }
        return;
    }

    cui_scroll(ui, .id = "queue-list", .width = CUI_FILL, .height = CUI_FILL,
               .gap = 0, .fade_edges = true) {
        cui_column(ui, .width = CUI_FILL, .pad_x = 0, .gap = tok::space_1) {
            for (int i = 0; i < s->jobs->count; i++) {
                const job *j = &s->jobs->items[i];
                if (!ui_job_visible(s, j)) continue;
                job_row(ui, s, j, i);
            }
        }
    }
}

/**
 * \brief The queue panel: header controls and the job list.
 */
void ui_queue(cui_ctx *ui, app_ui *s) {
    ui_selection_prune(s);
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL,
               .min_width = tok::queue_min_width, .min_height = 420,
               .pad = 0, .clip = true) {
        queue_toolbar(ui, s);
        queue_list(ui, s);
        batch_bar(ui, s);
    }
}
