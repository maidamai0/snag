/**
 * \file tokens.cpp
 * \brief App-level theme overrides that keep the canvas and title bar in step.
 */
#include "tokens.h"

#include <cui/cui_app.h>

#include "platform/mac_theme.h"

void ui_apply_theme(cui_ctx *ui, int *applied_mode, int theme_mode) {
    if (*applied_mode != theme_mode) {
        *applied_mode = theme_mode;
        if (theme_mode == 2) {
            cui_app_follow_system_theme(NULL, true);
        } else {
            cui_app_follow_system_theme(NULL, false);
            cui_set_theme(ui, theme_mode == 0 ? CUI_THEME_LIGHT : CUI_THEME_DARK);
        }
    }
    /* Canvas takes the native window/title bar color so both read as one surface. */
    bool dark = cui_get_theme_mode(ui) == CUI_THEME_DARK;
    cui_theme *t = cui_theme_get(ui);
    t->colors[CUI_TOKEN_BACKGROUND] = mac_theme_window_bg(dark);
    t->shadow_raised[0] = cui_shadow{ 2, 8, 0, dark ? 0.35f : 0.08f };
    t->shadow_raised[1] = cui_shadow{ 0, 2, 0, dark ? 0.18f : 0.04f };
    mac_theme_sync(ui, theme_mode);
}
