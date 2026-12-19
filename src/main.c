/**
 * \file main.c
 * \brief Entry point and frame loop.
 */
#include <cui/cui.h>
#include <cui/cui_app.h>
#include <stdio.h>
#include <string.h>

#include "jobs.h"
#include "ui/mac_theme.h"
#include "ui/ui.h"

#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

/** "~/x" becomes "$HOME/x". */
static const char *expand_home(const char *p, char *buf, size_t cap) {
    if (p[0] == '~' && (p[1] == '/' || p[1] == '\0')) {
        const char *home = getenv("HOME");
        if (home) {
            snprintf(buf, cap, "%s%s", home, p + 1);
            return buf;
        }
    }
    return p;
}

/** Reveal the job's file in Finder, or its folder when there is no file yet. */
static void reveal_job(const job *j) {
    char path[512];
    const char *target = j->out_path[0] ? j->out_path : expand_home(j->dir, path, sizeof path);
    bool have_file = j->out_path[0] != '\0';

    pid_t pid = fork();
    if (pid != 0) return;
    if (have_file) {
        execlp("open", "open", "-R", target, (char *)NULL);
    } else {
        execlp("open", "open", target, (char *)NULL);
    }
    _exit(127);
}

/**
 * \brief Draw one frame: sidebar, queue and detail. Toasts on completion.
 */
static void draw_frame(cui_ctx *ui, app_ui *s) {
    cui_row(ui, .width = CUI_FILL, .height = CUI_FILL,
            .bg = CUI_COLOR_BACKGROUND, .pad = 8, .gap = 12) {
        ui_sidebar(ui, s);
        cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .gap = 12,
                .align = CUI_ALIGN_STRETCH) {
            ui_queue(ui, s);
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

/** Drop leading and trailing whitespace in place. */
static void trim(char *s) {
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t'))
        s[--n] = '\0';
    size_t start = 0;
    while (s[start] == ' ' || s[start] == '\t') start++;
    if (start) memmove(s, s + start, n - start + 1);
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
            snprintf(s->url, sizeof s->url, "%s", clip);
            trim(s->url);
            s->add_open = true;
        }
    }
    if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_N)) {
        s->url[0] = '\0';
        s->add_open = true;
    }
    if (cui_shortcut(ui, CUI_MOD_PRIMARY | CUI_MOD_SHIFT, CUI_KEY_P)) s->want_pause_all = true;
}

/** True while anything is running, so the frame loop keeps a timer alive. */
static bool any_active(const job_list *l) {
    for (int i = 0; i < l->count; i++)
        if (l->items[i].state == JOB_DOWNLOADING || l->items[i].state == JOB_MERGING)
            return true;
    return false;
}

/**
 * \brief One frame: mirror the job table, draw, and carry out the actions.
 *
 * Passed to cui_app_run so CUI can call it from inside the macOS live resize
 * loop too; with a hand-written cui_app_frame loop the resize leaves the
 * last frame at the old size until the mouse is released.
 */
static void frame(cui_ctx *ui, void *user) {
    app_ui *s = user;
    job_list *view = s->jobs;
    dl_settings settings;

    jobs_snapshot(view);
    jobs_get_settings(&settings);
    snprintf(s->out_dir, sizeof s->out_dir, "%s", settings.out_dir);

    if (s->theme_mode != settings.theme) {
        s->theme_mode = settings.theme;
        if (s->theme_mode == 2) {
            cui_app_follow_system_theme(NULL, true);
        } else {
            cui_app_follow_system_theme(NULL, false);
            cui_set_theme(ui, s->theme_mode == 0 ? CUI_THEME_LIGHT : CUI_THEME_DARK);
        }
    }
    {
        /* Canvas takes the native window/title bar color so both read as one surface. */
        bool dark = cui_get_theme_mode(ui) == CUI_THEME_DARK;
        cui_theme *t = cui_theme_get(ui);
        t->colors[CUI_TOKEN_BACKGROUND] = mac_theme_window_bg(dark);
        /* 8 px canvas padding: a tight, weaker shadow that stays in the gap */
        t->shadow_raised[0] = (cui_shadow){ 2, 8, 0, dark ? 0.30f : 0.10f };
        t->shadow_raised[1] = (cui_shadow){ 1, 3, 0, dark ? 0.18f : 0.04f };
    }
    mac_theme_sync(ui, s->theme_mode);

    if (s->want_settings) {
        s->want_settings = false;
        s->editing = settings;
        s->settings_open = true;
    }

    draw_frame(ui, s);
    ui_settings_dialog(ui, s);
    if (s->add_open && !s->add_was_open) s->add_seq++;
    s->add_was_open = s->add_open;
    ui_add_dialog(ui, s);
    if (!s->settings_open && !s->add_open) handle_shortcuts(ui, s);

    if (s->want_add) {
        s->want_add = false;
        if (s->url[0]) {
            int id = jobs_add(s->url, s->format_idx,
                              s->folder_idx == 1 ? "~/Movies" : s->out_dir);
            if (id < 0) cui_toast(ui, "Already in the queue", .tone = CUI_TONE_WARNING);
            s->url[0] = '\0';
            if (view->count > 0 && s->selected < 0) s->selected = 0;
        }
    }
    if (s->want_save_settings) {
        s->want_save_settings = false;
        jobs_set_settings(&s->editing);
    }
    if (s->want_pause_all) jobs_pause_all();
    if (s->want_clear_finished) jobs_clear_finished();
    if (s->want_pause >= 0 && s->want_pause < view->count)
        jobs_pause(view->items[s->want_pause].id);
    if (s->want_resume >= 0 && s->want_resume < view->count)
        jobs_resume(view->items[s->want_resume].id);
    if (s->want_retry >= 0 && s->want_retry < view->count)
        jobs_retry(view->items[s->want_retry].id);
    if (s->want_cancel >= 0 && s->want_cancel < view->count)
        jobs_cancel(view->items[s->want_cancel].id);
    if (s->want_open >= 0 && s->want_open < view->count)
        reveal_job(&view->items[s->want_open]);

    s->want_pause_all = s->want_clear_finished = false;
    s->want_pause = s->want_resume = s->want_retry = s->want_cancel = -1;
    s->want_open = -1;

    /* CUI v1.5.0 has no cross-thread wake, so the loop polls while jobs run
       or a thumbnail fetch is still landing on disk. */
    bool thumb_pending = false;
    for (int i = 0; i < view->count && !thumb_pending; i++) {
        const job *j = &view->items[i];
        thumb_pending = j->thumb_url[0] && j->thumb_path[0] &&
                        access(j->thumb_path, R_OK) != 0;
    }
    if (any_active(view) || thumb_pending) cui_request_wakeup(ui, 0.2f);
}

int main(int argc, char **argv) {
    static job_list view;
    static app_ui state;
    dl_settings settings;

    state.jobs = &view;
    state.selected = 0;
    state.folder_idx = 0;
    state.want_pause = state.want_resume = state.want_retry = state.want_cancel = -1;
    state.want_open = -1;
    state.theme_mode = -1;
    jobs_init();
    const char *limit = getenv("DL_LIMIT");   /* bytes/s, for manual testing */
    if (limit) jobs_set_limit(strtod(limit, NULL));
    jobs_get_settings(&settings);
    if (argc > 1) jobs_add(argv[1], 0, argc > 2 ? argv[2] : settings.out_dir);

    int rc = cui_app_run(&(cui_app_desc){
        .title = "Download Manager",
        .width = 1440,
        .height = 820,
        /* 8 pad + 224 sidebar + 12 gap + 700 list + 12 gap + 356 detail + 8 pad */
        .min_width = 1320,
        .min_height = 444,
        .theme = CUI_THEME_DARK,
        .accent = CUI_ACCENT_BLUE,
    }, frame, &state);

    jobs_shutdown();
    return rc;
}
