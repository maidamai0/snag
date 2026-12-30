/**
 * \file detail.c
 * \brief The detail pane for the selected job: thumbnail, facts, actions, log.
 */
#include <stdio.h>
#include <string.h>
#include <filesystem>

#include "ui.h"
#include "cui_cpp.h"
#include "tokens.h"

namespace tok = ui_tokens;

/* CUI sizes a wrapping text node by its longest word, so a long URL or path
   would widen its row past the fixed 356 pt pane. Fixed widths inside the
   pane make it wrap between characters instead. */
#define FACT_VALUE_W 224
#define LOG_TEXT_W 300

/**
 * \brief Texture cache for the selected job's thumbnail (one entry).
 */
static struct {
    char path[512];
    cui_texture tex;
    int w, h;
} thumb;

/**
 * \brief Drop the cached thumbnail texture and forget its path.
 */
static void thumb_reset(cui_ctx *ui) {
    if (thumb.tex) cui_image_destroy(ui, thumb.tex);
    thumb.tex = 0;
    thumb.w = thumb.h = 0;
    thumb.path[0] = '\0';
}

/**
 * \brief Draw the thumbnail covered (cropped at the long side) into the box.
 */
static void paint_thumb(cui_ctx *ui, cui_rect r, void *user) {
    (void)user;
    if (!thumb.tex || thumb.h <= 0 || r.h <= 0) return;
    float box_ar = r.w / r.h;
    float img_ar = (float)thumb.w / (float)thumb.h;
    cui_rect uv = { 0, 0, 1, 1 };
    if (img_ar > box_ar) {
        float w = box_ar / img_ar;
        uv.x = (1 - w) * 0.5f;
        uv.w = w;
    } else if (img_ar < box_ar) {
        float h = img_ar / box_ar;
        uv.y = (1 - h) * 0.5f;
        uv.h = h;
    }
    cui_draw_image(ui, thumb.tex, r, uv, CUI_CORNERS(tok::radius_md),
                   cui_color{ 255, 255, 255, 255 });
}

/**
 * \brief Load or drop the cached thumbnail to match the selected job's path.
 *
 * Called every frame; retries loading until the file exists and decodes.
 * \return true when a texture is ready to draw
 */
static bool thumb_sync(cui_ctx *ui, const char *path) {
    if (strcmp(thumb.path, path) != 0) {
        thumb_reset(ui);
        snprintf(thumb.path, sizeof thumb.path, "%s", path);
    }
    if (!thumb.tex && thumb.path[0] && std::filesystem::exists(thumb.path)) {
        int w = 0, h = 0;
        thumb.tex = cui_image_load(ui, thumb.path, &w, &h);
        thumb.w = w;
        thumb.h = h;
    }
    return thumb.tex != 0;
}

/**
 * \brief Thumbnail preview or its quiet placeholder.
 */
static void detail_thumbnail(cui_ctx *ui, const job *j) {
    if (thumb_sync(ui, j->thumb_path))
        cui_canvas(ui, "thumb", CUI_FILL, CUI_PX(148), paint_thumb, NULL, 0);
    else
        cui_box(ui, .width = CUI_FILL, .height = CUI_PX(148),
                .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER,
                .bg = CUI_COLOR_SURFACE_MUTED,
                .border_color = CUI_COLOR_BORDER_SUBTLE, .border = 1,
                .radius = tok::radius_md) {
            cui_text(ui, "thumbnail · 16:9 preview", .size = 12,
                     .color = CUI_COLOR_TEXT_MUTED);
        }
}

/**
 * \brief One label/value row in the facts list.
 */
static void kv(cui_ctx *ui, const char *key, const char *value) {
    cui_row(ui, .width = CUI_FILL, .gap = tok::space_3, .align = CUI_ALIGN_START) {
        cui_text(ui, key, .size = 13, .color = CUI_COLOR_TEXT_MUTED,
                 .nowrap = true, .width = CUI_PX(88));
        cui_text(ui, value, .size = 13, .color = CUI_COLOR_TEXT_SECONDARY,
                 .width = CUI_PX(FACT_VALUE_W));
    }
}

/**
 * \brief Title and state line at the top of the detail body.
 */
static void detail_header(cui_ctx *ui, const job *j) {
    cui_column(ui, .width = CUI_FILL, .gap = tok::space_1) {
        cui_text(ui, j->title, .font = CUI_FONT_MEDIUM, .size = 15);
        cui_text(ui, job_state_label(j->state), .size = 13,
                 .color = CUI_COLOR_TEXT_SECONDARY);
    }
}

/**
 * \brief Source, format, output path and backend facts.
 */
static void detail_facts(cui_ctx *ui, const job *j) {
    cui_column(ui, .width = CUI_FILL, .gap = tok::space_2) {
        char fmt[128];
        const char *label = j->format_label[0] ? j->format_label
                           : jobs_formats(NULL)[j->format].label;
        snprintf(fmt, sizeof fmt, "%s · %s", label,
                 j->size_bytes > 0 ? "known size" : "size unknown");
        kv(ui, "Source", j->url);
        kv(ui, "Format", fmt);
        kv(ui, "Output", j->out_path[0] ? j->out_path : "—");
        kv(ui, "Backend", "yt-dlp · aria2c");
    }
}

/**
 * \brief State-dependent main action, Open folder and the quiet remove action.
 */
static void detail_actions(cui_ctx *ui, app_ui *s, const job *j) {
    cui_row(ui, .gap = tok::space_2) {
        bool running = j->state == JOB_DOWNLOADING || j->state == JOB_MERGING;
        if (running) {
            if (cui_button(ui, "Pause", .size = CUI_SIZE_SM)) s->wants.pause = s->selected;
        } else if (j->state == JOB_PAUSED) {
            if (cui_button(ui, "Resume", .size = CUI_SIZE_SM)) s->wants.resume = s->selected;
        } else if (j->state == JOB_FAILED) {
            if (cui_button(ui, "Retry", .size = CUI_SIZE_SM)) s->wants.retry = s->selected;
        }
        if (j->state == JOB_DONE) {
            if (cui_button(ui, "Open folder", .size = CUI_SIZE_SM))
                s->wants.reveal = s->selected;
        } else if (j->state != JOB_QUEUED) {
            if (cui_button(ui, "Open folder", .variant = CUI_BUTTON_GHOST,
                           .size = CUI_SIZE_SM))
                s->wants.reveal = s->selected;
        }
        const char *remove = j->state == JOB_QUEUED ? "Remove from queue"
                           : j->state == JOB_DONE ? "Remove from list" : "Cancel";
        if (cui_button(ui, remove, .variant = CUI_BUTTON_GHOST,
                       .size = CUI_SIZE_SM, .color = CUI_COLOR_DANGER))
            s->wants.cancel = s->selected;
    }
}

/**
 * \brief The recorded error text, shown only for failed jobs.
 */
static void detail_error(cui_ctx *ui, const job *j) {
    if (j->state != JOB_FAILED || !j->error[0]) return;
    cui_column(ui, .width = CUI_FILL, .pad = tok::space_3,
               .bg = CUI_COLOR_SURFACE_MUTED,
               .radius = tok::radius_md) {
        cui_text(ui, j->error, .size = 13, .color = CUI_COLOR_DANGER,
                 .width = CUI_PX(LOG_TEXT_W));
    }
}

/**
 * \brief The last ring-buffered log lines under the Output heading.
 */
static void detail_output(cui_ctx *ui, const job *j) {
    cui_column(ui, .width = CUI_FILL, .gap = tok::space_2) {
        cui_text(ui, "Output", .font = CUI_FONT_MEDIUM, .size = 12,
                 .color = CUI_COLOR_TEXT_MUTED);
        cui_column(ui, .width = CUI_FILL, .pad = tok::space_3, .gap = 2,
                   .bg = CUI_COLOR_SURFACE_MUTED,
                   .radius = tok::radius_md) {
            if (j->log_count == 0)
                cui_text(ui, "waiting for output…", .font = CUI_FONT_MONO, .size = 12,
                         .color = CUI_COLOR_TEXT_MUTED, .width = CUI_PX(LOG_TEXT_W));
            for (int i = 0; i < j->log_count; i++)
                cui_text(ui, j->log[i], .font = CUI_FONT_MONO, .size = 12,
                         .color = CUI_COLOR_TEXT_SECONDARY,
                         .width = CUI_PX(LOG_TEXT_W), .line_height = 1.45f);
        }
    }
}

/**
 * \brief Everything the pane shows when a job is selected.
 */
static void detail_body(cui_ctx *ui, app_ui *s, const job *j) {
    cui_column(ui, .width = CUI_FILL, .gap = tok::space_4) {
        detail_thumbnail(ui, j);
        detail_header(ui, j);
        detail_facts(ui, j);
        detail_actions(ui, s, j);
        cui_separator(ui);
        detail_error(ui, j);
        detail_output(ui, j);
    }
}

/**
 * \brief The floating detail panel: thumbnail on top, facts and actions below.
 */
void ui_detail(cui_ctx *ui, app_ui *s) {
    if (s->selected < 0 || s->selected >= s->jobs->count) return;
    cui_column(ui, .width = CUI_PX(tok::detail_width), .height = CUI_FILL,
               .min_width = tok::detail_width, .min_height = 420,
               .pad = tok::space_4, .gap = 0,
               .bg = CUI_COLOR_SURFACE_MUTED,
               .border_color = CUI_COLOR_BORDER_SUBTLE, .border = 1,
               .radius = tok::radius_md,
               .scroll_y = true, .clip = true) {
        detail_body(ui, s, &s->jobs->items[s->selected]);
    }
}
