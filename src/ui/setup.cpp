/**
 * \file setup.c
 * \brief The setup dialog shown when external tools are missing.
 */
#include <stdio.h>

#include "deps.h"
#include "ui.h"
#include "cui_cpp.h"
#include "tokens.h"
#include "widgets.h"

namespace tok = ui_tokens;

/**
 * \brief Draw one tool row: name, purpose, status and install command.
 *
 * Found tools show their executable path; missing tools show the
 * platform-specific install command with a copy button.
 */
static void tool_row(cui_ctx *ui, const dl_tool *t) {
    bool missing = t->path[0] == '\0';
    cui_column(ui, .width = CUI_FILL, .pad_x = tok::space_4, .pad_y = tok::space_3,
               .gap = tok::space_2) {
        cui_row(ui, .width = CUI_FILL, .gap = tok::space_2, .align = CUI_ALIGN_CENTER) {
            cui_text(ui, t->name, .font = CUI_FONT_MEDIUM, .size = 14);
            cui_text(ui, t->purpose, .size = 12, .color = CUI_COLOR_TEXT_MUTED,
                     .nowrap = true, .width = CUI_FILL);
            ui_status_pill(ui, missing ? "Missing" : "Found",
                           missing ? CUI_COLOR_WARNING : CUI_COLOR_SUCCESS);
        }
        if (missing) {
            const char *cmd = deps_install_command(t->name);
            char copy_id[64];
            snprintf(copy_id, sizeof copy_id, "setup-copy-%s", t->name);
            cui_row(ui, .width = CUI_FILL, .pad_x = tok::space_3, .pad_y = tok::space_2,
                    .gap = tok::space_2, .align = CUI_ALIGN_CENTER,
                    .bg = CUI_COLOR_SURFACE,
                    .radius = tok::radius_md) {
                cui_text(ui, "$", .font = CUI_FONT_MONO, .size = 12,
                         .color = CUI_COLOR_TEXT_MUTED);
                cui_text(ui, cmd, .font = CUI_FONT_MONO, .size = 12,
                         .color = CUI_COLOR_TEXT_SECONDARY,
                         .nowrap = true, .width = CUI_FILL);
                cui_copy_button(ui, copy_id, cmd);
            }
        } else {
            cui_text(ui, t->path, .font = CUI_FONT_MONO, .size = 12,
                     .color = CUI_COLOR_TEXT_MUTED, .nowrap = true);
        }
    }
}

/**
 * \brief Copy all missing install commands, one per line, to the clipboard.
 */
static void copy_all_commands(cui_ctx *ui, const dl_tool_status *st) {
    char all[2048];
    size_t len = 0;
    all[0] = '\0';
    for (int i = 0; i < st->count; i++) {
        if (st->items[i].path[0]) continue;
        const char *cmd = deps_install_command(st->items[i].name);
        if (!cmd[0]) continue;
        int n = snprintf(all + len, sizeof all - len, "%s%s", len ? "\n" : "", cmd);
        if (n < 0 || (size_t)n >= sizeof all - len) break;
        len += (size_t)n;
    }
    if (len == 0) return;
    cui_set_clipboard_text(ui, all);
    cui_toast(ui, "Install commands copied", .tone = CUI_TONE_SUCCESS);
}

/**
 * \brief Draw the setup dialog while s->setup.open is true.
 *
 * Shows each required tool with Found or Missing status. Missing tools get
 * the current platform's install command and a copy button. Check again
 * asks main to re-scan PATH; Later closes the dialog.
 */
void ui_setup_dialog(cui_ctx *ui, app_ui *s) {
    if (!s->setup.open) return;

    char desc[160];
    if (s->setup.tools.missing == 1) {
        snprintf(desc, sizeof desc, "1 tool is missing on PATH. Install it, then check again.");
    } else if (s->setup.tools.missing > 1) {
        snprintf(desc, sizeof desc, "%d tools are missing on PATH. Install them, then check again.",
                 s->setup.tools.missing);
    } else {
        snprintf(desc, sizeof desc, "All required tools are installed.");
    }

    cui_dialog(ui, "Install missing tools", &s->setup.open,
               .description = desc, .width = 560, .persistent = true) {
        cui_column(ui, .width = CUI_FILL, .gap = tok::space_4) {
            cui_column(ui, .width = CUI_FILL, .bg = CUI_COLOR_SURFACE_MUTED,
                       .radius = tok::radius_lg, .clip = true) {
                for (int i = 0; i < s->setup.tools.count; i++) {
                    if (i > 0) cui_separator(ui);
                    tool_row(ui, &s->setup.tools.items[i]);
                }
            }
            cui_box(ui, .width = CUI_FILL, .pad = tok::space_3,
                    .bg = CUI_COLOR_SURFACE_MUTED,
                    .radius = tok::radius_md) {
                cui_text(ui, "After installing, click Check again. Snag searches your shell and package manager paths.",
                         .size = 12, .color = CUI_COLOR_TEXT_SECONDARY);
            }
        }
        cui_dialog_footer(ui) {
            if (cui_button(ui, "Later", .variant = CUI_BUTTON_GHOST))
                s->setup.open = false;
            if (cui_button(ui, "Copy commands", .icon = CUI_ICON_COPY))
                copy_all_commands(ui, &s->setup.tools);
            if (cui_button(ui, "Check again", .variant = CUI_BUTTON_PRIMARY,
                           .icon = CUI_ICON_REFRESH_CW))
                s->setup.want_check = true;
        }
    }
}
