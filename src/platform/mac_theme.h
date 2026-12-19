/**
 * \file mac_theme.h
 * \brief Keep the native macOS window chrome in step with the CUI theme.
 */
#pragma once

#include <cui/cui.h>
#include <stdbool.h>

/**
 * \brief The system window/title bar background for light or dark appearance.
 *
 * The app paints its window canvas in this color so the canvas and the native
 * title bar read as one surface. Falls back to the standard macOS values on
 * other platforms.
 *
 * \param dark true for the dark appearance
 * \return resolved sRGB background color
 */
cui_color mac_theme_window_bg(bool dark);

/**
 * \brief Match the NSWindow appearance and background to the applied theme.
 *
 * mode 0 light, 1 dark, 2 follow the system (window appearance left to macOS).
 * Cheap to call every frame: it only touches the window when the mode or the
 * resolved theme changes. No-op on other platforms.
 *
 * \param ui CUI context, read for the current resolved theme mode
 * \param mode 0 light, 1 dark, 2 system
 */
void mac_theme_sync(cui_ctx *ui, int mode);

