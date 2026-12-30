/**
 * \file mac_theme.cpp
 * \brief Fallback window chrome theme hooks for platforms without AppKit.
 *
 * CUI v1.5.0 sets NSWindow.appearance once when the window is created and
 * never updates it from cui_set_theme(), so switching to light inside a
 * window created dark left a dark title bar. These runtime calls change only
 * the window's appearance and background color; the content stays CUI's work.
 */
#include "platform/mac_theme.h"

#include <cui/cui_app.h>

/**
 * \brief Fallback background color on platforms without AppKit.
 */
cui_color mac_theme_window_bg(bool dark) {
    return dark ? cui_color{ 30, 30, 30, 255 } : cui_color{ 255, 255, 255, 255 };
}

/**
 * \brief No-op on platforms without AppKit.
 */
void mac_theme_sync(cui_ctx *ui, int mode) { (void)ui; (void)mode; }

/**
 * \brief No overlapping transparent title bar on platforms without AppKit.
 */
float mac_theme_titlebar_height() { return 0.0f; }

/**
 * \brief No native toolbar sidebar button on platforms without AppKit.
 */
bool mac_theme_consume_sidebar_toggle() { return false; }

/**
 * \brief No overlapping title bar controls on platforms without AppKit.
 */
void mac_theme_set_titlebar_controls_rect(cui_rect r) { (void)r; }

/**
 * \brief No custom window drag on platforms without AppKit.
 */
void mac_theme_begin_window_drag(void) {}
