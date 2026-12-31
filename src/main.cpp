/**
 * \file main.c
 * \brief Entry point and frame loop.
 */
#include <cui/cui.h>
#include <cui/cui_app.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <filesystem>

#include "deps.h"
#include "jobs.h"
#include "platform/mac_theme.h"
#include "platform/platform.h"
#include "ui/ui.h"
#include "ui/cui_cpp.h"
#include "ui/job_presentation.h"
#include "ui/tokens.h"

/**
 * \brief Turn "~/x" into "$HOME/x" in buf and return the resulting path.
 *
 * \param p path that may start with "~"
 * \param buf storage for the expanded path
 * \param cap size of buf
 * \return p itself when it needs no expansion, else buf
 */
static const char *expand_home(const char *p, char *buf, size_t cap) {
    if (p[0] == '~' && (p[1] == '/' || p[1] == '\0')) {
        const char *home = platform_home();
        if (home && *home) {
            snprintf(buf, cap, "%s%s", home, p + 1);
            return buf;
        }
    }
    return p;
}

/**
 * \brief Reveal the job's file in the system file manager, or its folder.
 */
static void reveal_job(const job *j) {
    char path[512];
    bool saved = j->state == JOB_DONE && j->out_path[0];
    platform_reveal(saved ? j->out_path : expand_home(j->dir, path, sizeof path), saved);
}

/**
 * \brief Drop leading and trailing ASCII whitespace in place.
 */
static void trim(char *s) {
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t'))
        s[--n] = '\0';
    size_t start = 0;
    while (s[start] == ' ' || s[start] == '\t') start++;
    if (start) memmove(s, s + start, n - start + 1);
}

/**
 * \brief True while anything is running, so the frame loop keeps a timer alive.
 */
static bool any_active(const job_list *l) {
    for (int i = 0; i < l->count; i++)
        if (l->items[i].state == JOB_DOWNLOADING || l->items[i].state == JOB_MERGING)
            return true;
    return false;
}

/**
 * \brief True while a thumbnail fetch has not landed on disk yet.
 */
static bool thumb_pending(const job_list *view) {
    for (int i = 0; i < view->count; i++) {
        const job *j = &view->items[i];
        if (j->thumb_url[0] && j->thumb_path[0] && !std::filesystem::exists(j->thumb_path))
            return true;
    }
    return false;
}

/**
 * \brief Draggable right edge of the sidebar, clamped to [min, max] width.
 */
static void sidebar_splitter(cui_ctx *ui, app_ui *s) {
    namespace tok = ui_tokens;
    cui_canvas_result res = cui_canvas(ui, "sidebar-splitter",
                                       CUI_PX(tok::panel_gap), CUI_FILL,
                                       NULL, NULL, 0);
    if (res.pressed) s->sidebar_dragging = true;
    if (s->sidebar_dragging) {
        if (!cui_mouse_down(ui, CUI_MOUSE_LEFT)) {
            s->sidebar_dragging = false;
        } else {
            float w = cui_mouse_pos(ui).x - tok::window_margin;
            if (w < tok::sidebar_min_width) w = tok::sidebar_min_width;
            if (w > tok::sidebar_max_width) w = tok::sidebar_max_width;
            s->sidebar_width = w;
        }
    }
    if (res.hovered || s->sidebar_dragging) cui_set_cursor(ui, CUI_CURSOR_RESIZE_EW);
}

/**
 * \brief Draw one frame: full-bleed list with floating sidebar and detail panels.
 */
static void draw_frame(cui_ctx *ui, app_ui *s) {
    namespace tok = ui_tokens;
    if (mac_theme_consume_sidebar_toggle()) s->sidebar_collapsed = !s->sidebar_collapsed;

    cui_row(ui, .width = CUI_FILL, .height = CUI_FILL,
            .pad = tok::window_margin, .gap = 0,
            .align = CUI_ALIGN_STRETCH, .bg = CUI_COLOR_BACKGROUND) {
        if (!s->sidebar_collapsed) {
            ui_sidebar(ui, s);
            sidebar_splitter(ui, s);
        }
        ui_queue(ui, s);
        if (ui_detail_visible(s)) {
            cui_gap(ui, tok::panel_gap);
            ui_detail(ui, s);
        }
    }

    if (s->jobs->done_count != s->seen_done) {
        s->seen_done = s->jobs->done_count;
        char msg[200];
        snprintf(msg, sizeof msg, "%s finished", s->jobs->last_done_title);
        cui_toast(ui, msg, .tone = CUI_TONE_SUCCESS);
    }
}

/**
 * \brief Window shortcuts. Skipped while the user is typing in a field.
 */
static void handle_shortcuts(cui_ctx *ui, app_ui *s) {
    if (cui_wants_keyboard(ui)) return;

    /* paste a link from anywhere: open the dialog with it filled in */
    if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_V)) {
        const char *clip = cui_get_clipboard_text(ui);
        if (clip && (strncmp(clip, "http://", 7) == 0 || strncmp(clip, "https://", 8) == 0)) {
            snprintf(s->add.url, sizeof s->add.url, "%s", clip);
            trim(s->add.url);
            s->add.open = true;
        }
    }
    if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_N)) {
        s->add.url[0] = '\0';
        s->add.open = true;
    }
    if (cui_shortcut(ui, CUI_MOD_PRIMARY | CUI_MOD_SHIFT, CUI_KEY_P)) s->wants.pause_all = true;
    if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_BACKSLASH))
        s->sidebar_collapsed = !s->sidebar_collapsed;
    if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_A))
        ui_selection_select_all_visible(s);
    if (cui_key_pressed(ui, CUI_KEY_ESCAPE) && s->selected_count > 0)
        ui_selection_clear(s);
}

/** \brief Canceling the picker leaves the current formats and folder untouched. */
static void choose_video(cui_ctx *ui, ui_add_state &add) {
    resolved_media media{};
    if (platform_capture_media(add.url, &media, capture_action::select)) {
        add.format_idx = 0;
        add.probe_gen = jobs_probe_start(add.url, &media);
        add.probe = {};
    }
    cui_request_wakeup(ui, 0.01f);
}

/**
 * \brief Add a job and select it when the queue was empty.
 */
static void queue_job(cui_ctx *ui, app_ui *s) {
    const auto &probe = s->add.probe;
    int idx = s->add.format_idx;
    if (probe.state != DL_PROBE_READY || idx < 0 || idx >= probe.count ||
        strcmp(s->add.url, s->add.probe_url)) return;
    const char *dir = s->add.folder_idx == 1 ? "~/Movies" : s->settings.out_dir;
    int id = jobs_add_format(s->add.url, &probe.items[idx], dir, probe.media);
    s->add.url[0] = '\0';
    if (id < 0) {
        cui_toast(ui, "Already in the queue", .tone = CUI_TONE_WARNING);
        return;
    }
    if (s->jobs->count == 0) s->selected = 0;
}

/**
 * \brief Carry out the job and settings actions the panels asked for.
 */
static void handle_wants(cui_ctx *ui, app_ui *s) {
    job_list *view = s->jobs;
    if (s->add.want_browser) {
        s->add.want_browser = false;
        if (s->add.open) choose_video(ui, s->add);
    }
    if (s->add.want_add) {
        s->add.want_add = false;
        if (s->add.url[0]) queue_job(ui, s);
    }
    if (s->wants.browser_id) {
        const int id = s->wants.browser_id;
        s->wants.browser_id = 0;
        for (int i = 0; i < view->count; i++) {
            const job &j = view->items[i];
            if (j.id != id || j.state != JOB_FAILED) continue;
            resolved_media media{};
            if (platform_capture_media(j.url, &media))
                jobs_retry_with_media(id, media);
            else
                cui_toast(ui, "No video captured. The download is unchanged.",
                          .tone = CUI_TONE_WARNING);
            break;
        }
    }
    if (s->settings.want_save) {
        s->settings.want_save = false;
        jobs_set_settings(&s->settings.editing);
    }
    if (s->setup.want_open) {
        s->setup.want_open = false;
        deps_check(&s->setup.tools);
        if (s->setup.tools.missing > 0) s->setup.open = true;
        else cui_toast(ui, "All tools installed", .tone = CUI_TONE_SUCCESS);
    }
    if (s->setup.want_check) {
        s->setup.want_check = false;
        deps_check(&s->setup.tools);
        if (s->setup.tools.missing == 0) {
            s->setup.open = false;
            cui_toast(ui, "All tools installed", .tone = CUI_TONE_SUCCESS);
        } else {
            cui_toast(ui, "Some tools are still missing", .tone = CUI_TONE_WARNING);
        }
    }
    if (s->wants.pause_all) jobs_pause_all();
    if (s->wants.clear_finished) jobs_clear_finished();
    if (s->wants.batch_pause)
        for (int k = 0; k < s->selected_count; k++) jobs_pause(s->selected_ids[k]);
    if (s->wants.batch_resume)
        for (int k = 0; k < s->selected_count; k++) jobs_resume(s->selected_ids[k]);
    if (s->wants.batch_retry)
        for (int k = 0; k < s->selected_count; k++) jobs_retry(s->selected_ids[k]);
    if (s->wants.batch_cancel) {
        for (int k = 0; k < s->selected_count; k++) jobs_cancel(s->selected_ids[k]);
        ui_selection_clear(s);
    }
    if (s->wants.pause >= 0 && s->wants.pause < view->count)
        jobs_pause(view->items[s->wants.pause].id);
    if (s->wants.resume >= 0 && s->wants.resume < view->count)
        jobs_resume(view->items[s->wants.resume].id);
    if (s->wants.retry >= 0 && s->wants.retry < view->count)
        jobs_retry(view->items[s->wants.retry].id);
    if (s->wants.cancel >= 0 && s->wants.cancel < view->count)
        jobs_cancel(view->items[s->wants.cancel].id);
    if (s->wants.reveal >= 0 && s->wants.reveal < view->count)
        reveal_job(&view->items[s->wants.reveal]);

    s->wants.pause_all = s->wants.clear_finished = false;
    s->wants.batch_pause = s->wants.batch_resume = false;
    s->wants.batch_retry = s->wants.batch_cancel = false;
    s->wants.pause = s->wants.resume = s->wants.retry = s->wants.cancel = -1;
    s->wants.reveal = -1;
}


/**
 * \brief Keep the loop polling while a job runs or a thumbnail lands on disk.
 *
 * CUI v1.5.0 has no cross-thread wake, so the window thread asks to be woken
 * again while the manager may still produce a visible change.
 */
static void wake_if_busy(cui_ctx *ui, const job_list *view) {
    if (any_active(view) || thumb_pending(view)) cui_request_wakeup(ui, 0.2f);
}


/** \brief Defer prompts per job, not per row index. Remove stale IDs as rows leave. */
static const job *pending_filename(app_ui *s) {
    auto &r = s->rename;
    const job *next = nullptr;
    int kept[DL_MAX_JOBS];
    int count = 0;
    for (int i = 0; i < s->jobs->count; ++i) {
        const auto &j = s->jobs->items[i];
        if (!j.needs_name) continue;
        bool later = false;
        for (int k = 0; k < r.count; ++k) if (r.later[k] == j.id) later = true;
        if (r.request == j.id || r.id == j.id) next = &j;
        else if (later) kept[count++] = j.id;
        else if (!next) next = &j;
    }
    r.request = 0;
    r.count = count;
    memcpy(r.later, kept, count * sizeof(int));
    return next;
}

/** \brief Keep the file in staging until Save succeeds, including on Escape. */
static bool filename_dialog(cui_ctx *ui, app_ui *s) {
    auto &r = s->rename;
    const job *j = pending_filename(s);
    if (!j) { r.id = 0; return false; }
    if (r.id != j->id) {
        r.id = j->id;
        ++r.seq;
        snprintf(r.name, sizeof r.name, "%s", j->suggested_name);
        snprintf(r.error, sizeof r.error, "%s", j->suggested_name[0] ? "" : j->error);
    }
    bool open = true;
    cui_dialog(ui, "Choose a filename", &open, .width = 480) {
        bool save = false;
        cui_column(ui, .width = CUI_FILL, .gap = ui_tokens::space_3) {
            cui_text(ui, j->staged_name, .font = CUI_FONT_MEDIUM, .width = CUI_FILL);
            cui_text(ui, "Choose a different name to keep both files.",
                     .size = 13, .color = CUI_COLOR_TEXT_SECONDARY);
            char key[48];
            snprintf(key, sizeof key, "save-name-%u", r.seq);
            int typed = cui_input(ui, key, r.name, sizeof r.name, .label = "Filename",
                                  .autofocus = true, .width = CUI_FILL);
            if (typed & CUI_CHANGED) r.error[0] = 0;
            save = typed & CUI_SUBMITTED;
            if (r.error[0]) cui_text(ui, r.error, .size = 13, .color = CUI_COLOR_DANGER);
        }
        cui_dialog_footer(ui) {
            if (cui_button(ui, "Decide later", .variant = CUI_BUTTON_GHOST)) open = false;
            if (cui_button(ui, "Save", .variant = CUI_BUTTON_PRIMARY, .disabled = !r.name[0])) save = true;
        }
        if (open && save && r.name[0]) {
            if (auto err = jobs_save_as(r.id, r.name)) snprintf(r.error, sizeof r.error, "%s", err);
            else { open = false; r.id = 0; }
        }
    }
    if (!open && r.id) { r.later[r.count++] = r.id; r.id = 0; }
    if (!open) cui_request_wakeup(ui, 0.01f);
    return true;
}


/**
 * \brief One frame: mirror the job table, draw, and carry out the actions.
 *
 * Passed to cui_app_run so CUI can call it from inside the macOS live resize
 * loop too; with a hand-written cui_app_frame loop the resize leaves the
 * last frame at the old size until the mouse is released.
 */
static void frame(cui_ctx *ui, void *user) {
    app_ui *s = static_cast<app_ui *>(user);
    job_list *view = s->jobs;
    dl_settings settings;

    jobs_snapshot(view);
    jobs_get_settings(&settings);
    snprintf(s->settings.out_dir, sizeof s->settings.out_dir, "%s", settings.out_dir);
    ui_apply_theme(ui, &s->theme_mode, settings.theme);

    if (s->settings.want_open) {
        s->settings.want_open = false;
        s->settings.editing = settings;
        s->settings.open = true;
    }

    draw_frame(ui, s);
    ui_settings_dialog(ui, s);
    ui_setup_dialog(ui, s);
    if (s->add.open && !s->add.was_open) s->add.seq++;
    s->add.was_open = s->add.open;
    ui_add_dialog(ui, s);
    if (!s->settings.open && !s->add.open && !s->setup.open && !filename_dialog(ui, s))
        handle_shortcuts(ui, s);

    handle_wants(ui, s);
    if (!s->add.open && s->add.probe_gen) {
        jobs_probe_cancel(s->add.probe_gen);
        s->add.probe_gen = 0;
        s->add.probe = {};
        s->add.format_idx = 0;
        s->add.probe_url[0] = '\0';
    }
    wake_if_busy(ui, view);
}


/**
 * \brief Create the window and run the frame loop until it closes.
 */
int main(int argc, char **argv) {
    static job_list view;
    static app_ui state;
    dl_settings settings;

    platform_setup_tool_path();

    state.jobs = &view;
    state.selected = 0;
    state.add.folder_idx = 0;
    state.wants.pause = state.wants.resume = state.wants.retry = state.wants.cancel = -1;
    state.wants.reveal = -1;
    state.theme_mode = -1;
    state.sidebar_width = ui_tokens::sidebar_width;
    deps_check(&state.setup.tools);
    state.setup.open = state.setup.tools.missing > 0;
    jobs_init();
    const char *limit = getenv("DL_LIMIT");   /* bytes/s, for manual testing */
    if (limit) jobs_set_limit(strtod(limit, NULL));
    jobs_get_settings(&settings);
    if (argc > 1) jobs_add(argv[1], 0, argc > 2 ? argv[2] : settings.out_dir);

    cui_app_desc desc{};
    desc.title = "Snag";
    desc.width = 1440;
    desc.height = 820;
    /* 8 margin + 224 sidebar + 16 gap + 700 list + 16 gap + 356 detail + 8 margin */
    desc.min_width = 1328;
    desc.min_height = 452;
    desc.theme = CUI_THEME_DARK;
    desc.accent = CUI_ACCENT_BLUE;
    desc.app_id = "io.github.maidamai0.Snag";
    /* basic CJK glyphs from the system face; costs ~20 MB and a few ms */
    desc.load_system_cjk = true;
    int rc = cui_app_run(&desc, frame, &state);

    jobs_shutdown();
    return rc;
}
