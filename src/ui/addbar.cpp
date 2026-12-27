/**
 * \file addbar.cpp
 * \brief The Add download dialog: link, probed formats, folder, and hints.
 */
#include <stdio.h>
#include <string.h>

#include "ui.h"
#include "cui_cpp.h"
#include "tokens.h"

namespace tok = ui_tokens;

/**
 * \brief True when the input looks like a web link worth probing.
 */
static bool is_http_url(const char *url) {
    return strncmp(url, "http://", 7) == 0 || strncmp(url, "https://", 8) == 0;
}

/**
 * \brief Start a probe when the URL changed, or cancel when the field clears.
 */
static void sync_probe(cui_ctx *ui, app_ui *s) {
    if (strcmp(s->add.probe_url, s->add.url) != 0) {
        if (s->add.probe_gen) jobs_probe_cancel(s->add.probe_gen);
        s->add.probe_gen = 0;
        s->add.probe_state = DL_PROBE_IDLE;
        s->add.probe_count = 0;
        s->add.format_idx = 0;
        snprintf(s->add.probe_url, sizeof s->add.probe_url, "%s", s->add.url);
        if (is_http_url(s->add.url)) {
            s->add.probe_gen = jobs_probe_start(s->add.url, NULL, NULL);
            s->add.probe_state = DL_PROBE_RUNNING;
        } else if (s->add.url[0]) {
            s->add.probe_state = DL_PROBE_FAILED;
        }
    }
    if (!s->add.probe_gen) return;
    dl_formats_snapshot snap{};
    if (!jobs_probe_get(s->add.probe_gen, &snap)) return;
    if (s->add.probe_state == DL_PROBE_RUNNING && snap.state != DL_PROBE_RUNNING) {
        s->add.probe_state = snap.state;
        s->add.probe_count = snap.count;
        if (snap.count > 0) memcpy(s->add.probe_items, snap.items, sizeof snap.items[0] * (size_t)snap.count);
        if (s->add.format_idx >= s->add.probe_count) s->add.format_idx = 0;
        (void)ui;
    }
}


/**
 * \brief Draw the Add download dialog while s->add.open is true.
 *
 * The format list is filled by a background probe of the pasted link. Add is
 * blocked while the probe runs; a failed probe falls back to Best available.
 */
void ui_add_dialog(cui_ctx *ui, app_ui *s) {
    if (!s->add.open) return;
    sync_probe(ui, s);

    const char *folders[] = { s->settings.out_dir[0] ? s->settings.out_dir : "~/Downloads", "~/Movies" };
    if (s->add.folder_idx > 1) s->add.folder_idx = 0;

    const char *labels[DL_PROBE_MAX_FORMATS + 1];
    int nformats = 0;
    bool probing = s->add.url[0] && s->add.probe_state == DL_PROBE_RUNNING;
    if (probing) {
        labels[nformats++] = "Reading formats…";
        s->add.format_idx = 0;
    } else if (s->add.probe_state == DL_PROBE_READY && s->add.probe_count > 0) {
        for (int i = 0; i < s->add.probe_count; i++) labels[nformats++] = s->add.probe_items[i].label;
    } else {
        labels[nformats++] = "Best available";
        s->add.format_idx = 0;
    }
    bool ready = !s->add.url[0] || s->add.probe_state == DL_PROBE_READY ||
                 s->add.probe_state == DL_PROBE_FAILED;

    cui_dialog(ui, "Add download", &s->add.open, .width = 480) {
        cui_column(ui, .width = CUI_FILL, .gap = tok::space_4) {
            char url_id[32];
            snprintf(url_id, sizeof url_id, "add-url-%u", s->add.seq);
            int typed = cui_input(ui, url_id, s->add.url, sizeof s->add.url,
                                  .label = "Link", .placeholder = "Paste a video link…",
                                  .autofocus = true, .width = CUI_FILL);
            if (typed & CUI_CHANGED) {
                if (s->add.probe_gen) {
                    jobs_probe_cancel(s->add.probe_gen);
                    s->add.probe_gen = 0;
                }
                s->add.probe_state = DL_PROBE_IDLE;
                s->add.probe_count = 0;
                s->add.probe_url[0] = '\0';
            }
            cui_row(ui, .width = CUI_FILL, .gap = tok::space_3, .align = CUI_ALIGN_END) {
                bool format_disabled = !s->add.url[0] || probing ||
                                       s->add.probe_state == DL_PROBE_IDLE;
                cui_select(ui, "add-format", labels, nformats, &s->add.format_idx,
                           .label = "Format", .disabled = format_disabled,
                           .width = CUI_FILL);
                cui_select(ui, "add-folder", folders, 2, &s->add.folder_idx,
                           .label = "Save to", .width = CUI_FILL);
            }
            if (probing) {
                cui_row(ui, .gap = tok::space_2, .align = CUI_ALIGN_CENTER) {
                    cui_spinner(ui, 14, .style = CUI_SPINNER_COMET);
                    cui_text(ui, "Reading formats from this link…", .size = 12,
                             .color = CUI_COLOR_TEXT_MUTED, .nowrap = true);
                }
            } else if (s->add.url[0] && s->add.probe_state == DL_PROBE_FAILED) {
                cui_box(ui, .width = CUI_FILL, .pad = tok::space_3,
                        .bg = CUI_COLOR_SURFACE_MUTED,
                        .radius = tok::radius_md) {
                    cui_text(ui, "Could not read formats. Add will let yt-dlp choose.",
                             .size = 13, .color = CUI_COLOR_WARNING);
                }
            } else {
                cui_row(ui, .gap = tok::space_2, .align = CUI_ALIGN_CENTER) {
                    cui_kbd(ui, "Enter");
                    cui_text(ui, "add", .size = 12, .color = CUI_COLOR_TEXT_MUTED);
                    cui_kbd(ui, "Esc");
                    cui_text(ui, "close", .size = 12, .color = CUI_COLOR_TEXT_MUTED);
                    cui_kbd(ui, "⌘V");
                    cui_text(ui, "paste a link", .size = 12, .color = CUI_COLOR_TEXT_MUTED);
                }
            }
            if (typed & CUI_SUBMITTED) {
                if (ready && s->add.url[0]) {
                    s->add.want_add = true;
                    s->add.open = false;
                }
            }
        }
        cui_dialog_footer(ui) {
            if (cui_button(ui, "Cancel", .variant = CUI_BUTTON_GHOST)) {
                s->add.open = false;
            }
            if (cui_button(ui, "Add to queue", .variant = CUI_BUTTON_PRIMARY,
                           .disabled = !s->add.url[0] || !ready)) {
                s->add.want_add = true;
                s->add.open = false;
            }
        }
    }
}
