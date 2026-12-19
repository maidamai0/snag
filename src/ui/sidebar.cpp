/**
 * \file chrome.c
 * \brief The sidebar panel: filter nav with counts and Settings.
 */
#include <stdio.h>

#include "ui.h"
#include "cui_cpp.h"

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
        cui_draw_rect(ui, r, CUI_CORNERS(8), cui_token_color(ui, CUI_TOKEN_ACTIVE));
    else if (b->hovered)
        cui_draw_rect(ui, r, CUI_CORNERS(8), cui_token_color(ui, CUI_TOKEN_HOVER));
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
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(34), .pad_x = 10, .gap = 10,
                .align = CUI_ALIGN_CENTER) {
            cui_icon(ui, icon, 16, icon_color);
            cui_text(ui, label,
                     .color = selected ? CUI_COLOR_FOREGROUND : CUI_COLOR_TEXT_SECONDARY, .nowrap = true, .width = CUI_FILL);
            if (badge)
                cui_text(ui, badge,
                         .color = selected ? CUI_COLOR_TEXT_SECONDARY : CUI_COLOR_TEXT_MUTED, .nowrap = true, .tabular = true);
        }
    }
    cui_pop_id(ui);
    return clicked;
}


/**
 * \brief The sidebar: Library filters with semantic icon colors, Settings.
 *
 * An inset rounded panel with the window background around it. Clicks on the
 * filters update s->tab; Settings sets s->want_settings for the next frame.
 */
void ui_sidebar(cui_ctx *ui, app_ui *s) {
    static const char *icons[DL_FILTER_COUNT] = {
        CUI_ICON_DOWNLOAD, CUI_ICON_DOWNLOAD, CUI_ICON_CLOCK,
        CUI_ICON_PAUSE, CUI_ICON_CIRCLE_CHECK, CUI_ICON_CIRCLE_ALERT,
    };
    static const char *labels[DL_FILTER_COUNT] = {
        "All downloads", "Downloading", "Queued", "Paused", "Done", "Failed",
    };
    static const cui_color colors[DL_FILTER_COUNT] = {
        CUI_COLOR_ACCENT, CUI_COLOR_ACCENT, CUI_COLOR_TEXT_MUTED,
        CUI_COLOR_WARNING, CUI_COLOR_SUCCESS, CUI_COLOR_DANGER,
    };
    char counts[DL_FILTER_COUNT][16];
    for (int f = 0; f < DL_FILTER_COUNT; f++) filter_count(s, f, counts[f], sizeof counts[f]);

    cui_column(ui, .width = CUI_PX(224), .height = CUI_FILL, .min_width = 224,
               .pad = 10, .gap = 2,
               .bg = CUI_COLOR_SURFACE_MUTED,
               .border_color = CUI_COLOR_BORDER_SUBTLE, .border = 1, .radius = 12, .elevation = CUI_ELEVATION_RAISED) {
        cui_nav_section(ui, "Library");
        for (int f = 0; f < DL_FILTER_COUNT; f++) {
            if (nav_item(ui, labels[f], icons[f], counts[f], colors[f], s->tab == f))
                s->tab = f;
        }

        cui_spacer(ui);
        cui_separator(ui);
        if (s->tools.missing > 0) {
            char badge[16];
            snprintf(badge, sizeof badge, "%d", s->tools.missing);
            if (nav_item(ui, "Setup", CUI_ICON_CIRCLE_ALERT, badge,
                         CUI_COLOR_WARNING, false))
                s->want_setup = true;
        }
        if (nav_item(ui, "Settings", CUI_ICON_SETTINGS, NULL,
                     CUI_COLOR_TEXT_MUTED, false))
            s->want_settings = true;
    }
}
