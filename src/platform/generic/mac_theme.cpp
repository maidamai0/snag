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
