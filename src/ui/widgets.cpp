/**
 * \file widgets.cpp
 * \brief Small shared UI pieces used by more than one panel.
 */
#include "widgets.h"

#include "cui_cpp.h"
#include "platform/mac_theme.h"
#include "tokens.h"

namespace tok = ui_tokens;

void ui_status_pill(cui_ctx *ui, const char *label, cui_color dot_color) {
    cui_row(ui, .height = CUI_PX(tok::badge_height), .pad_x = tok::space_2, .gap = tok::space_2,
            .align = CUI_ALIGN_CENTER, .bg = CUI_COLOR_SURFACE_MUTED,
            .border_color = CUI_COLOR_BORDER_SUBTLE, .border = 1,
            .radius = tok::radius_pill) {
        cui_box(ui, .width = CUI_PX(6), .height = CUI_PX(6), .bg = dot_color,
                .radius = 3);
        cui_text(ui, label, .font = CUI_FONT_MEDIUM, .size = 12,
                 .color = CUI_COLOR_TEXT_SECONDARY, .nowrap = true);
    }
}

/**
 * \brief Paint nothing; the drag canvas only provides a hit target.
 */
static void paint_drag_area(cui_ctx *ui, cui_rect r, void *user) {
    (void)ui; (void)r; (void)user;
}

void ui_window_drag_area(cui_ctx *ui, const char *id) {
    cui_canvas_result res = cui_canvas(ui, id, CUI_FILL, CUI_PX(24),
                                       paint_drag_area, NULL, 0);
    if (res.pressed) mac_theme_begin_window_drag();
}
