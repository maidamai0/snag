/**
 * \file addbar.c
 * \brief The Add download dialog: link, format, folder, and the hint line.
 */
#include <stdio.h>

#include "ui.h"
#include "cui_cpp.h"

/**
 * \brief The format labels come from the one list the manager also uses.
 *
 * \param count receives the number of labels
 * \return array of labels valid for the life of the process
 */
static const char *const *format_labels(int *count) {
    static const char *labels[8];
    static int cached = -1;
    if (cached < 0) {
        int n = 0;
        const dl_format *f = jobs_formats(&n);
        for (int i = 0; i < n && i < 8; i++) labels[i] = f[i].label;
        cached = n;
    }
    *count = cached;
    return labels;
}


/**
 * \brief Draw the Add download dialog while s->add_open is true.
 *
 * Enter in the link field or "Add to queue" sets s->want_add and closes.
 * Closing any other way leaves the URL in place. Each open uses a fresh input
 * id so CUI's autofocus runs again.
 */
void ui_add_dialog(cui_ctx *ui, app_ui *s) {
    if (!s->add_open) return;

    int nformats = 0;
    const char *const *formats = format_labels(&nformats);
    const char *folders[] = { s->out_dir[0] ? s->out_dir : "~/Downloads", "~/Movies" };
    if (s->folder_idx > 1) s->folder_idx = 0;

    cui_dialog(ui, "Add download", &s->add_open, .width = 480) {
        cui_column(ui, .width = CUI_FILL, .gap = 14) {
            /* fresh id each open: autofocus runs when the field state is created */
            char url_id[32];
            snprintf(url_id, sizeof url_id, "add-url-%u", s->add_seq);
            int typed = cui_input(ui, url_id, s->url, sizeof s->url,
                                  .label = "Link", .placeholder = "Paste a video link…",
                                  .autofocus = true, .width = CUI_FILL);
            cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_END) {
                cui_select(ui, "add-format", formats, nformats, &s->format_idx,
                           .label = "Format", .width = CUI_FILL);
                cui_select(ui, "add-folder", folders, 2, &s->folder_idx,
                           .label = "Save to", .width = CUI_FILL);
            }
            cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER) {
                cui_kbd(ui, "Enter");
                cui_text(ui, "add", .color = CUI_COLOR_TEXT_MUTED);
                cui_kbd(ui, "Esc");
                cui_text(ui, "close", .color = CUI_COLOR_TEXT_MUTED);
                cui_kbd(ui, "⌘V");
                cui_text(ui, "paste a link from anywhere", .color = CUI_COLOR_TEXT_MUTED);
            }
            if (typed & CUI_SUBMITTED) {
                s->want_add = true;
                s->add_open = false;
            }
        }
        cui_dialog_footer(ui) {
            if (cui_button(ui, "Cancel")) s->add_open = false;
            if (cui_button(ui, "Add to queue", .variant = CUI_BUTTON_PRIMARY,
                           .disabled = !s->url[0])) {
                s->want_add = true;
                s->add_open = false;
            }
        }
    }
}
