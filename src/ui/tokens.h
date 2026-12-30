/**
 * \file tokens.h
 * \brief Central layout and theme tokens for the Snag UI.
 *
 * Views read spacing, radii and panel sizes from here instead of embedding
 * magic numbers. Colors stay in CUI's theme tokens; this file only owns the
 * shared geometry and the app-level window chrome override.
 */
#pragma once

#include <cui/cui.h>

namespace ui_tokens {

inline constexpr float space_1 = 4;
inline constexpr float space_2 = 8;
inline constexpr float space_3 = 12;
inline constexpr float space_4 = 16;
inline constexpr float space_6 = 24;
inline constexpr float space_8 = 32;

inline constexpr float radius_sm = 6;
inline constexpr float radius_md = 10;
inline constexpr float radius_lg = 14;
inline constexpr float radius_xl = 20;
inline constexpr float radius_pill = 9999;

inline constexpr float window_margin = space_2;
inline constexpr float panel_gap = space_4;
inline constexpr float panel_padding = space_4;

inline constexpr float sidebar_width = 224;
inline constexpr float sidebar_min_width = 180;
inline constexpr float sidebar_max_width = 320;
inline constexpr float detail_width = 356;
inline constexpr float queue_min_width = 700;

inline constexpr float nav_row_height = 36;
inline constexpr float badge_height = 24;

}  // namespace ui_tokens

/**
 * \brief Apply the saved theme, canvas color, raised shadow and native chrome.
 *
 * \param ui window context
 * \param applied_mode last theme mode applied, updated when the mode changes
 * \param theme_mode requested mode: 0 light, 1 dark, 2 follow the system
 */
void ui_apply_theme(cui_ctx *ui, int *applied_mode, int theme_mode);
