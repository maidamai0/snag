/**
 * \file addbar.cpp
 * \brief The Add download dialog: link, probed formats, folder, and hints.
 */
#include <stdio.h>
#include <string.h>

#include "ui.h"
#include "cui_cpp.h"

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
    if (strcmp(s->probe_url, s->url) != 0) {
        if (s->probe_gen) jobs_probe_cancel(s->probe_gen);
        s->probe_gen = 0;
        s->probe_state = DL_PROBE_IDLE;
        s->probe_count = 0;
        s->format_idx = 0;
        snprintf(s->probe_url, sizeof s->probe_url, "%s", s->url);
        if (is_http_url(s->url)) {
            s->probe_gen = jobs_probe_start(s->url, NULL, NULL);
            s->probe_state = DL_PROBE_RUNNING;
        } else if (s->url[0]) {
            s->probe_state = DL_PROBE_FAILED;
        }
    }
    if (!s->probe_gen) return;
    dl_formats_snapshot snap{};
    if (!jobs_probe_get(s->probe_gen, &snap)) return;
    if (s->probe_state == DL_PROBE_RUNNING && snap.state != DL_PROBE_RUNNING) {
        s->probe_state = snap.state;
        s->probe_count = snap.count;
        if (snap.count > 0) memcpy(s->probe_items, snap.items, sizeof snap.items[0] * (size_t)snap.count);
        if (s->format_idx >= s->probe_count) s->format_idx = 0;
        (void)ui;
    }
}


/**
 * \brief Draw the Add download dialog while s->add_open is true.
 *
 * The format list is filled by a background probe of the pasted link. Add is
 * blocked while the probe runs; a failed probe falls back to Best available.
 */
void ui_add_dialog(cui_ctx *ui, app_ui *s) {
    if (!s->add_open) return;
    sync_probe(ui, s);

    const char *folders[] = { s->out_dir[0] ? s->out_dir : "~/Downloads", "~/Movies" };
    if (s->folder_idx > 1) s->folder_idx = 0;

    const char *labels[DL_PROBE_MAX_FORMATS + 1];
    int nformats = 0;
    bool probing = s->url[0] && s->probe_state == DL_PROBE_RUNNING;
    if (probing) {
        labels[nformats++] = "Reading formats…";
        s->format_idx = 0;
    } else if (s->probe_state == DL_PROBE_READY && s->probe_count > 0) {
        for (int i = 0; i < s->probe_count; i++) labels[nformats++] = s->probe_items[i].label;
    } else {
        labels[nformats++] = "Best available";
        s->format_idx = 0;
    }
    bool ready = !s->url[0] || s->probe_state == DL_PROBE_READY ||
                 s->probe_state == DL_PROBE_FAILED;

    cui_dialog(ui, "Add download", &s->add_open, .width = 480) {
        cui_column(ui, .width = CUI_FILL, .gap = 14) {
            char url_id[32];
            snprintf(url_id, sizeof url_id, "add-url-%u", s->add_seq);
            int typed = cui_input(ui, url_id, s->url, sizeof s->url,
                                  .label = "Link", .placeholder = "Paste a video link…",
                                  .autofocus = true, .width = CUI_FILL);
            if (typed & CUI_CHANGED) {
                if (s->probe_gen) {
                    jobs_probe_cancel(s->probe_gen);
                    s->probe_gen = 0;
                }
                s->probe_state = DL_PROBE_IDLE;
                s->probe_count = 0;
                s->probe_url[0] = '\0';
            }
            cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_END) {
                bool format_disabled = !s->url[0] || probing ||
                                       s->probe_state == DL_PROBE_IDLE;
                cui_select(ui, "add-format", labels, nformats, &s->format_idx,
                           .label = "Format", .disabled = format_disabled,
                           .width = CUI_FILL);
                cui_select(ui, "add-folder", folders, 2, &s->folder_idx,
                           .label = "Save to", .width = CUI_FILL);
            }
            if (probing) {
                cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER) {
                    cui_spinner(ui, 14, .style = CUI_SPINNER_COMET);
                    cui_text(ui, "Reading formats from this link…",
                             .color = CUI_COLOR_TEXT_MUTED, .nowrap = true);
                }
            } else if (s->url[0] && s->probe_state == DL_PROBE_FAILED) {
                cui_text(ui, "Could not read formats. Add will let yt-dlp choose.",
                         .color = CUI_COLOR_WARNING, .nowrap = true);
            } else {
                cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER) {
                    cui_kbd(ui, "Enter");
                    cui_text(ui, "add", .color = CUI_COLOR_TEXT_MUTED);
                    cui_kbd(ui, "Esc");
                    cui_text(ui, "close", .color = CUI_COLOR_TEXT_MUTED);
                    cui_kbd(ui, "⌘V");
                    cui_text(ui, "paste a link", .color = CUI_COLOR_TEXT_MUTED);
                }
            }
            if (typed & CUI_SUBMITTED) {
                if (ready && s->url[0]) {
                    s->want_add = true;
                    s->add_open = false;
                }
            }
        }
        cui_dialog_footer(ui) {
            if (cui_button(ui, "Cancel")) {
                s->add_open = false;
            }
            if (cui_button(ui, "Add to queue", .variant = CUI_BUTTON_PRIMARY,
                           .disabled = !s->url[0] || !ready)) {
                s->want_add = true;
                s->add_open = false;
            }
        }
    }
}
