/**
 * \file widgets.h
 * \brief Small shared UI pieces used by more than one panel.
 */
#pragma once

#include <cui/cui.h>

/**
 * \brief Neutral pill with a colored status dot and a short label.
 *
 * \param ui window context
 * \param label short status text
 * \param dot_color semantic dot color for the state
 */
void ui_status_pill(cui_ctx *ui, const char *label, cui_color dot_color);

/**
 * \brief Fill the remaining row width with a native window drag handle.
 *
 * \param id stable id for the handle inside the current id scope
 */
void ui_window_drag_area(cui_ctx *ui, const char *id);
