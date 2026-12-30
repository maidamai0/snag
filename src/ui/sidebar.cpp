/**
 * \file chrome.c
 * \brief The sidebar panel: filter nav with counts and Settings.
 */
#include <stdio.h>

#include "ui.h"
#include "cui_cpp.h"
#include "job_presentation.h"
#include "tokens.h"
#include "widgets.h"

namespace tok = ui_tokens;

/**
 * \brief True when a job state passes a sidebar filter.
 */
bool ui_filter_matches(int filter, job_state state) {
    switch (filter) {
    case DL_FILTER_DOWNLOADING:
        return state == JOB_DOWNLOADING || state == JOB_MERGING;
    case DL_FILTER_QUEUED: return state == JOB_QUEUED;
    case DL_FILTER_PAUSED: return state == JOB_PAUSED;
    case DL_FILTER_DONE: return state == JOB_DONE;
    case DL_FILTER_FAILED: return state == JOB_FAILED;
    default: return true;
    }
}

/**
 * \brief Count of jobs that pass a filter, as text for the nav badge.
 */
static void filter_count(const app_ui *s, int filter, char *buf, size_t cap) {
    int n = 0;
    for (int i = 0; i < s->jobs->count; i++)
        if (ui_filter_matches(filter, s->jobs->items[i].state)) n++;
    snprintf(buf, cap, "%d", n);
}


/**
 * \brief Paint data for a sidebar row: selected fill or hover fill.
 */
typedef struct { bool hovered, selected; } nav_bg;

/**
 * \brief Paint the sidebar row background for hover and selection.
 */
static void paint_nav_bg(cui_ctx *ui, cui_rect r, void *user) {
    nav_bg *b = static_cast<nav_bg *>(user);
    if (b->selected)
        cui_draw_rect(ui, r, CUI_CORNERS(tok::radius_md), cui_token_color(ui, CUI_TOKEN_ACCENT_SUBTLE));
    else if (b->hovered)
        cui_draw_rect(ui, r, CUI_CORNERS(tok::radius_md), cui_token_color(ui, CUI_TOKEN_HOVER));
}

/**
 * \brief One sidebar nav row with its own icon color.
 *
 * cui_nav_item paints the icon in the text color, so this draws the row the
 * same way with a canvas background and keeps the semantic icon colors.
 * \return true on the frame the row is clicked
 */
static bool nav_item(cui_ctx *ui, const char *label, const char *icon,
                     const char *badge, cui_color icon_color, bool selected) {
    cui_push_id(ui, label);
    bool clicked = false;
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL) {
        bool *hover = static_cast<bool *>(cui_state(ui, cui_make_id(ui, "bg"), sizeof(bool)));
        nav_bg bg = { *hover, selected };
        cui_canvas_result res = cui_canvas(ui, "bg", CUI_FILL, CUI_FILL,
                                           paint_nav_bg, &bg, sizeof bg);
        *hover = res.hovered;
        clicked = res.clicked;
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(tok::nav_row_height),
                .pad_x = tok::space_3, .gap = tok::space_2, .align = CUI_ALIGN_CENTER) {
            cui_icon(ui, icon, 16, icon_color);
            cui_text(ui, label,
                     .color = selected ? CUI_COLOR_ACCENT : CUI_COLOR_TEXT_SECONDARY,
                     .nowrap = true, .width = CUI_FILL);
            if (badge)
                cui_text(ui, badge,
                         .color = selected ? CUI_COLOR_ACCENT : CUI_COLOR_TEXT_MUTED,
                         .nowrap = true, .tabular = true);
        }
    }
    cui_pop_id(ui);
    return clicked;
}


/**
 * \brief The floating sidebar: custom window controls, filters, Settings.
 */
void ui_sidebar(cui_ctx *ui, app_ui *s) {
    char counts[DL_FILTER_COUNT][16];
    for (int f = 0; f < DL_FILTER_COUNT; f++) filter_count(s, f, counts[f], sizeof counts[f]);

    float width = s->sidebar_width > 0.0f ? s->sidebar_width : tok::sidebar_width;
    cui_color panel_bg = cui_token_color(ui, CUI_TOKEN_SURFACE_MUTED);
    panel_bg.a = 220;

    cui_column(ui, .width = CUI_PX(width), .height = CUI_FILL,
               .min_width = tok::sidebar_min_width,
               .pad = tok::space_4, .gap = tok::space_1,
               .bg = panel_bg,
               .border_color = CUI_COLOR_BORDER_SUBTLE, .border = 1,
               .radius = tok::radius_lg,
               .elevation = CUI_ELEVATION_RAISED) {
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(28),
                .pad_x = tok::space_2, .align = CUI_ALIGN_CENTER) {
            ui_window_drag_area(ui, "sidebar-drag");
        }
        cui_nav_section(ui, "Library");
        for (int f = 0; f < DL_FILTER_COUNT; f++) {
            cui_color icon_color = s->tab == f ? CUI_COLOR_ACCENT : CUI_COLOR_TEXT_MUTED;
            if (nav_item(ui, ui_filter_label(f), ui_filter_icon(f), counts[f],
                         icon_color, s->tab == f))
                s->tab = f;
        }

        cui_spacer(ui);
        cui_separator(ui);
        if (s->setup.tools.missing > 0) {
            char badge[16];
            snprintf(badge, sizeof badge, "%d", s->setup.tools.missing);
            if (nav_item(ui, "Setup", CUI_ICON_CIRCLE_ALERT, badge,
                         CUI_COLOR_TEXT_MUTED, false))
                s->setup.want_open = true;
        }
        if (nav_item(ui, "Settings", CUI_ICON_SETTINGS, NULL,
                     CUI_COLOR_TEXT_MUTED, false))
            s->settings.want_open = true;
    }
}
