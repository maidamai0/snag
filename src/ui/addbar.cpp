/**
 * \file addbar.cpp
 * \brief Review a checked source and output folder before creating a job.
 */
#include <stdio.h>
#include <string.h>

#include "ui.h"
#include "cui_cpp.h"
#include "platform/platform.h"
#include "tokens.h"

namespace tok = ui_tokens;

/** \brief Read the input first so a paste cannot submit the previous link's formats. */
static void sync_probe(cui_ctx *ui, ui_add_state &add) {
    if (strcmp(add.probe_url, add.url)) {
        if (add.probe_gen) jobs_probe_cancel(add.probe_gen);
        add.probe_gen = 0;
        add.probe = {};
        add.format_idx = 0;
        snprintf(add.probe_url, sizeof add.probe_url, "%s", add.url);
        if (!strncmp(add.url, "http://", 7) || !strncmp(add.url, "https://", 8))
            add.probe_gen = jobs_probe_start(add.url);
    }
    if (!add.probe_gen) return;
    jobs_probe_get(add.probe_gen, &add.probe);
    if (add.probe.state == DL_PROBE_RUNNING) cui_request_wakeup(ui, 0.1f);
}

static const char *source_status(const ui_add_state &add) {
    if (!add.url[0]) return "Paste a link to check available formats.";
    if (!add.probe_gen) return "Enter an HTTP or HTTPS link.";
    if (add.probe.state == DL_PROBE_FAILED) {
        if (add.probe.source == DL_BROWSER) return "Could not read this stream. Try another video.";
        return "No accessible media found. The page may require sign-in.";
    }
    bool ready = add.probe.state == DL_PROBE_READY;
    switch (add.probe.source) {
    case DL_DIRECT: return ready ? "Direct link verified" : "Checking direct link…";
    case DL_YTDLP: return ready ? "Formats verified by yt-dlp" : "Checking formats with yt-dlp…";
    case DL_RESOLVER: return ready ? "Stream verified via built-in resolver" : "Checking built-in resolver…";
    case DL_BROWSER: return ready ? "Browser selection verified" : "Checking selected video…";
    }
    return "";
}

static void source_fields(cui_ctx *ui, app_ui *s) {
    auto &add = s->add;
    const auto &probe = add.probe;
    const char *folders[] = { s->settings.out_dir[0] ? s->settings.out_dir : "~/Downloads", "~/Movies" };
    const char *labels[DL_PROBE_MAX_FORMATS] = { "—" };
    for (int i = 0; i < probe.count; ++i) labels[i] = probe.items[i].label;
    cui_row(ui, .width = CUI_FILL, .gap = tok::space_3, .align = CUI_ALIGN_END) {
        cui_select(ui, "add-format", labels, probe.count ? probe.count : 1, &add.format_idx,
                   .label = "Format", .disabled = probe.count < 2, .width = CUI_FILL);
        cui_select(ui, "add-folder", folders, 2, &add.folder_idx,
                   .label = "Save to", .width = CUI_FILL);
    }
    cui_row(ui, .gap = tok::space_2, .align = CUI_ALIGN_CENTER) {
        if (probe.state == DL_PROBE_RUNNING) cui_spinner(ui, 14, .style = CUI_SPINNER_COMET);
        cui_text(ui, source_status(add), .size = 13,
                 .color = probe.state == DL_PROBE_FAILED ? CUI_COLOR_WARNING : CUI_COLOR_TEXT_SECONDARY);
    }
}


/** \brief Browser selection returns here for review. Only submit creates a job. */
void ui_add_dialog(cui_ctx *ui, app_ui *s) {
    auto &add = s->add;
    if (!add.open) return;
    cui_dialog(ui, "Add download", &add.open, .width = 480) {
        bool submit = false;
        cui_column(ui, .width = CUI_FILL, .gap = tok::space_4) {
            char url_id[32];
            snprintf(url_id, sizeof url_id, "add-url-%u", add.seq);
            int typed = cui_input(ui, url_id, add.url, sizeof add.url,
                                  .label = "Link", .placeholder = "Paste a video link…",
                                  .autofocus = true, .width = CUI_FILL);
            sync_probe(ui, add);
            source_fields(ui, s);
            submit = typed & CUI_SUBMITTED;
        }
        bool ready = add.probe.state == DL_PROBE_READY && add.probe.count > 0;
        cui_dialog_footer(ui) {
            if (platform_capture_supported() &&
                cui_button(ui, "Try in browser", .variant = CUI_BUTTON_GHOST, .disabled = !add.probe_gen))
                add.want_browser = true;
            if (cui_button(ui, "Cancel", .variant = CUI_BUTTON_GHOST)) add.open = false;
            if (cui_button(ui, "Add to queue", .variant = CUI_BUTTON_PRIMARY, .disabled = !ready))
                submit = true;
        }
        if (ready && submit && add.open && !add.want_browser) {
            add.want_add = true;
            add.open = false;
        }
    }
}
