/**
 * \file cui_cpp.h
 * \brief C++20 forms of the CUI named-argument and block macros.
 *
 * CUI's own macros are C99 compound literals and are not defined in C++.
 * These expand to the `_ex` calls and `_begin`/`_end` pairs with C++20
 * designated initializers, so the call sites stay the same. Designated
 * initializers must follow the struct declaration order.
 */
#pragma once

#include <cui/cui.h>

/**
 * \brief Borrow a temporary options struct as a pointer for the CUI call.
 */
template <typename T>
static inline const T *dl_opts(const T &value) {
    return &value;
}

#define DL__CAT2(a, b) a##b
#define DL__CAT(a, b) DL__CAT2(a, b)
#define DL__V DL__CAT(dl__scope_, __LINE__)
#define DL__SCOPE(begin, end) \
    for (bool DL__V = ((void)(begin), true); DL__V; DL__V = false, (end))
#define DL__SCOPE_IF(begin, end) \
    for (bool DL__V = (begin); DL__V; DL__V = false, (end))

#define cui_box(ui, ...) \
    DL__SCOPE(cui_box_begin((ui), dl_opts(cui_box{ __VA_ARGS__ })), cui_box_end(ui))
#define cui_row(ui, ...) \
    DL__SCOPE(cui_row_begin((ui), dl_opts(cui_box{ __VA_ARGS__ })), cui_box_end(ui))
#define cui_column(ui, ...) \
    DL__SCOPE(cui_column_begin((ui), dl_opts(cui_box{ __VA_ARGS__ })), cui_box_end(ui))
#define cui_scroll(ui, ...) \
    DL__SCOPE(cui_scroll_begin((ui), dl_opts(cui_scroll_opts{ __VA_ARGS__ })), cui_scroll_end(ui))
#define cui_text(ui, text, ...) \
    cui_text_ex((ui), (text), dl_opts(cui_text_opts{ __VA_ARGS__ }))
#define cui_button(ui, label, ...) \
    cui_button_ex((ui), (label), dl_opts(cui_button_opts{ __VA_ARGS__ }))
#define cui_icon_button(ui, icon, ...) \
    cui_icon_button_ex((ui), (icon), dl_opts(cui_button_opts{ __VA_ARGS__ }))
#define cui_slider(ui, label, v, lo, hi, ...) \
    cui_slider_ex((ui), (label), (v), (lo), (hi), dl_opts(cui_slider_opts{ __VA_ARGS__ }))
#define cui_input(ui, id, buf, cap, ...) \
    cui_input_ex((ui), (id), (buf), (cap), dl_opts(cui_input_opts{ __VA_ARGS__ }))
#define cui_search(ui, id, buf, cap, ...) \
    cui_search_ex((ui), (id), (buf), (cap), dl_opts(cui_input_opts{ __VA_ARGS__ }))
#define cui_number(ui, id, v, lo, hi, ...) \
    cui_number_ex((ui), (id), (v), (lo), (hi), dl_opts(cui_number_opts{ __VA_ARGS__ }))
#define cui_select(ui, id, items, n, idx, ...) \
    cui_select_ex((ui), (id), (items), (n), (idx), dl_opts(cui_select_opts{ __VA_ARGS__ }))
#define cui_menu(ui, label, ...) \
    DL__SCOPE_IF(cui_menu_begin((ui), (label), dl_opts(cui_menu_opts{ __VA_ARGS__ })), cui_menu_end(ui))
#define cui_menu_item(ui, label, ...) \
    cui_menu_item_ex((ui), (label), dl_opts(cui_menu_item_opts{ __VA_ARGS__ }))
#define cui_dialog(ui, title, open, ...) \
    DL__SCOPE_IF(cui_dialog_begin((ui), (title), (open), dl_opts(cui_dialog_opts{ __VA_ARGS__ })), cui_dialog_end(ui))
#define cui_dialog_footer(ui) \
    DL__SCOPE(cui_dialog_footer_begin(ui), cui_dialog_footer_end(ui))
#define cui_toast(ui, title, ...) \
    cui_toast_ex((ui), (title), dl_opts(cui_toast_opts{ __VA_ARGS__ }))
#define cui_progress(ui, value, ...) \
    cui_progress_ex((ui), (value), dl_opts(cui_progress_opts{ __VA_ARGS__ }))
#define cui_spinner(ui, size, ...) \
    cui_spinner_ex((ui), (size), dl_opts(cui_spinner_opts{ __VA_ARGS__ }))
#define cui_badge(ui, text, ...) \
    cui_badge_ex((ui), (text), dl_opts(cui_badge_opts{ __VA_ARGS__ }))
#define cui_empty_state(ui, title, ...) \
    cui_empty_state_ex((ui), (title), dl_opts(cui_empty_opts{ __VA_ARGS__ }))
