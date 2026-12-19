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
 * \brief Color the speed gauge: green for idle or low, amber mid, red high.
 */
static cui_color speed_gauge_color(double bytes_per_s) {
    if (bytes_per_s >= 50e6) return CUI_COLOR_DANGER;
    if (bytes_per_s >= 10e6) return CUI_COLOR_WARNING;
    return CUI_COLOR_SUCCESS;
}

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
 * \brief Progress cell: a bar plus a line of text under it.
 */
static void progress_cell(cui_ctx *ui, const job *j) {
    char line[64];
    cui_tone tone = CUI_TONE_ACCENT;
    bool spinner = false;
    switch (j->state) {
    case JOB_DOWNLOADING: tone = CUI_TONE_ACCENT; break;
    case JOB_MERGING: tone = CUI_TONE_WARNING; spinner = true; break;
    case JOB_PAUSED: tone = CUI_TONE_NEUTRAL; break;
    case JOB_DONE: tone = CUI_TONE_SUCCESS; break;
    case JOB_FAILED: tone = CUI_TONE_DANGER; break;
    case JOB_QUEUED: tone = CUI_TONE_NEUTRAL; break;
    }

    if (j->state == JOB_DOWNLOADING && j->size_bytes > 0 && j->eta_seconds >= 0)
        snprintf(line, sizeof line, "%d%% · %d:%02d left",
                 (int)(j->progress * 100), j->eta_seconds / 60, j->eta_seconds % 60);
    else if (j->state == JOB_DOWNLOADING && j->size_bytes > 0)
        snprintf(line, sizeof line, "%d%%", (int)(j->progress * 100));
    else if (j->state == JOB_DOWNLOADING)
        snprintf(line, sizeof line, "%.1f MB", j->done_bytes / 1e6);
    else if (j->state == JOB_DONE)
        snprintf(line, sizeof line, "100%% · done");
    else
        snprintf(line, sizeof line, "— MB/s");

    /* no total size yet: a moving bar reads better than an empty one */
    bool moving = spinner || (j->state == JOB_DOWNLOADING && j->size_bytes <= 0);

    cui_column(ui, .width = CUI_FILL, .gap = 4) {
        cui_progress(ui, j->progress,
                     .indeterminate = moving, .tone = tone, .height = 5);
        cui_text(ui, line, .color = CUI_COLOR_TEXT_MUTED, .nowrap = true);
    }
}

/**
 * \brief Leading glyph for a state.
 */
static const char *state_icon(job_state st) {
    switch (st) {
    case JOB_DOWNLOADING: return CUI_ICON_DOWNLOAD;
    case JOB_MERGING: return CUI_ICON_LOADER_CIRCLE;
    case JOB_PAUSED: return CUI_ICON_PAUSE;
    case JOB_DONE: return CUI_ICON_CIRCLE_CHECK;
    case JOB_FAILED: return CUI_ICON_CIRCLE_ALERT;
    default: return CUI_ICON_CIRCLE;
    }
}

/**
 * \brief Semantic icon color, same mapping as the sidebar filters.
 */
static cui_color state_color(job_state st) {
    switch (st) {
    case JOB_DOWNLOADING: return CUI_COLOR_ACCENT;
    case JOB_MERGING: return CUI_COLOR_WARNING;
    case JOB_PAUSED: return CUI_COLOR_WARNING;
    case JOB_DONE: return CUI_COLOR_SUCCESS;
    case JOB_FAILED: return CUI_COLOR_DANGER;
    default: return CUI_COLOR_TEXT_MUTED;
    }
}

/**
 * \brief Status badge for one job.
 */
static void status_cell(cui_ctx *ui, const job *j) {
    cui_tone tone = CUI_TONE_NEUTRAL;
    switch (j->state) {
    case JOB_DOWNLOADING: tone = CUI_TONE_ACCENT; break;
    case JOB_MERGING: tone = CUI_TONE_WARNING; break;
    case JOB_DONE: tone = CUI_TONE_SUCCESS; break;
    case JOB_FAILED: tone = CUI_TONE_DANGER; break;
    default: tone = CUI_TONE_NEUTRAL; break;
    }
    cui_badge(ui, job_state_label(j->state), .tone = tone, .dot = true);
}


/**
 * \brief Whether a job passes the sidebar filter and the search field.
 */
static bool row_visible(const app_ui *s, const job *j) {
    if (!ui_filter_matches(s->tab, j->state)) return false;
    return contains_ci(j->title, s->search) || contains_ci(j->url, s->search);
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
            s->want_pause = index;
        break;
    case JOB_PAUSED:
        if (cui_icon_button(ui, CUI_ICON_PLAY, .variant = CUI_BUTTON_GHOST,
                            .size = CUI_SIZE_SM, .tooltip = "Resume"))
            s->want_resume = index;
        break;
    case JOB_FAILED:
        if (cui_icon_button(ui, CUI_ICON_REFRESH_CW, .variant = CUI_BUTTON_GHOST,
                            .size = CUI_SIZE_SM, .tooltip = "Retry"))
            s->want_retry = index;
        break;
    case JOB_DONE:
        if (cui_icon_button(ui, CUI_ICON_FOLDER_OPEN, .variant = CUI_BUTTON_GHOST,
                            .size = CUI_SIZE_SM, .tooltip = "Open folder"))
            s->want_open = index;
        break;
    case JOB_QUEUED:
        if (cui_icon_button(ui, CUI_ICON_X, .variant = CUI_BUTTON_GHOST,
                            .size = CUI_SIZE_SM, .tooltip = "Remove from queue",
                            .color = CUI_COLOR_DANGER))
            s->want_cancel = index;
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
                    s->want_pause = index;
            } else if (j->state == JOB_PAUSED) {
                if (cui_menu_item(ui, "Resume", .icon = CUI_ICON_PLAY))
                    s->want_resume = index;
            } else if (j->state == JOB_FAILED) {
                if (cui_menu_item(ui, "Retry", .icon = CUI_ICON_REFRESH_CW))
                    s->want_retry = index;
            }
            if (cui_menu_item(ui, "Open folder", .icon = CUI_ICON_FOLDER_OPEN))
                s->want_open = index;
            if (cui_menu_item(ui, "Copy link", .icon = CUI_ICON_COPY)) {
                cui_set_clipboard_text(ui, j->url);
                cui_toast(ui, "Link copied", .tone = CUI_TONE_SUCCESS);
            }
            cui_menu_separator(ui);
            const char *remove = j->state == JOB_QUEUED ? "Remove from queue"
                               : (j->state == JOB_DONE || j->state == JOB_FAILED)
                                     ? "Remove from list" : "Cancel and delete part";
            if (cui_menu_item(ui, remove, .icon = CUI_ICON_TRASH_2, .danger = true))
                s->want_cancel = index;
        }
    }
}


/**
 * \brief Row background data: selected fill, hover fill, or a hairline.
 */
typedef struct { bool hovered, selected, last; } row_bg;

/**
 * \brief Paint the row background; inset so stacked rows keep air between them.
 */
static void paint_row(cui_ctx *ui, cui_rect r, void *user) {
    row_bg *b = static_cast<row_bg *>(user);
    cui_rect fill = { r.x, r.y + 4, r.w, r.h - 8 };
    if (b->selected)
        cui_draw_rect(ui, fill, CUI_CORNERS(8), cui_token_color(ui, CUI_TOKEN_ACTIVE));
    else if (b->hovered)
        cui_draw_rect(ui, fill, CUI_CORNERS(8), cui_token_color(ui, CUI_TOKEN_HOVER));
    else if (!b->last)
        cui_draw_rect(ui, cui_rect{ r.x + 10, r.y + r.h - 1, r.w - 20, 1 },
                      CUI_CORNERS(0), cui_token_color(ui, CUI_TOKEN_BORDER_SUBTLE));
}

/**
 * \brief One row of the list: icon, name, progress, size, speed, status, actions.
 */
static void job_row(cui_ctx *ui, app_ui *s, const job *j, int index, bool last) {
    cui_push_id_int(ui, j->id);
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL) {
        bool *hover = static_cast<bool *>(cui_state(ui, cui_make_id(ui, "row-bg"), sizeof(bool)));
        row_bg bg = { *hover, s->selected == index, last };
        cui_canvas_result res = cui_canvas(ui, "row-bg", CUI_FILL, CUI_FILL,
                                           paint_row, &bg, sizeof bg);
        *hover = res.hovered;
        if (res.clicked) s->selected = index;

        cui_row(ui, .width = CUI_FILL, .pad_x = 8, .pad_y = 8, .gap = 10,
                .align = CUI_ALIGN_CENTER) {
            cui_box(ui, .width = CUI_PX(24), .align = CUI_ALIGN_CENTER) {
                cui_icon(ui, state_icon(j->state), 16, state_color(j->state));
            }

            cui_column(ui, .width = CUI_FILL, .gap = 0, .justify = CUI_JUSTIFY_CENTER) {
                cui_text(ui, j->title, .nowrap = true);
                if (j->source[0])
                    cui_text(ui, j->source, .color = CUI_COLOR_TEXT_MUTED, .nowrap = true);
            }

            cui_box(ui, .width = CUI_PX(140)) { progress_cell(ui, j); }

            char buf[32];
            fmt_size(buf, sizeof buf, j->size_bytes);
            cui_text(ui, buf,
                     .color = CUI_COLOR_TEXT_SECONDARY, .align = CUI_TEXT_RIGHT, .nowrap = true, .tabular = true, .width = CUI_PX(68));

            fmt_speed(buf, sizeof buf, j->state == JOB_DOWNLOADING ? j->speed : 0);
            cui_text(ui, buf,
                     .color = CUI_COLOR_TEXT_SECONDARY, .align = CUI_TEXT_RIGHT, .nowrap = true, .tabular = true, .width = CUI_PX(74));

            cui_box(ui, .width = CUI_PX(104), .align = CUI_ALIGN_START) { status_cell(ui, j); }

            cui_box(ui, .width = CUI_PX(72)) { row_actions(ui, s, j, index); }
        }
    }
    cui_pop_id(ui);
}


/**
 * \brief The queue panel: header controls and the job list.
 */
void ui_queue(cui_ctx *ui, app_ui *s) {
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .min_width = 700,
               .min_height = 420,
               .pad = 0, .bg = CUI_COLOR_SURFACE, .border = 1, .radius = 14, .elevation = CUI_ELEVATION_RAISED, .clip = true) {
        cui_row(ui, .width = CUI_FILL, .pad_x = 14, .pad_y = 12, .gap = 10,
                .align = CUI_ALIGN_CENTER) {
            double speed = total_speed(s);
            gauge_data gd = { speed_gauge_color(speed) };
            cui_row(ui, .gap = 7, .align = CUI_ALIGN_CENTER) {
                cui_canvas(ui, "total-speed-gauge", CUI_PX(17), CUI_PX(17),
                           paint_gauge, &gd, sizeof gd);
                cui_textf(ui, "%.1f MB/s", speed / 1e6);
            }
            cui_spacer(ui);
            cui_search(ui, "queue-search", s->search, sizeof s->search,
                       .placeholder = "Search downloads…",
                       .size = CUI_SIZE_SM, .width = CUI_PX(190));
            if (cui_button(ui, "Pause all", .variant = CUI_BUTTON_GHOST, .size = CUI_SIZE_SM))
                s->want_pause_all = true;
            if (cui_button(ui, "Clear finished", .variant = CUI_BUTTON_GHOST,
                           .size = CUI_SIZE_SM))
                s->want_clear_finished = true;
            if (cui_button(ui, "Add download", .variant = CUI_BUTTON_PRIMARY,
                           .size = CUI_SIZE_SM, .icon = CUI_ICON_PLUS, .tooltip = "Add download",
                           .shortcut = "⌘N"))
                s->add_open = true;
        }
        cui_separator(ui);

        int last = -1;
        for (int i = 0; i < s->jobs->count; i++)
            if (row_visible(s, &s->jobs->items[i])) last = i;

        cui_scroll(ui, .id = "queue-list", .width = CUI_FILL, .height = CUI_FILL,
                   .gap = 0, .fade_edges = true) {
            cui_column(ui, .width = CUI_FILL, .pad_x = 8, .gap = 0) {
                for (int i = 0; i < s->jobs->count; i++) {
                    const job *j = &s->jobs->items[i];
                    if (!row_visible(s, j)) continue;
                    job_row(ui, s, j, i, i == last);
                }
            }
        }
    }
}
