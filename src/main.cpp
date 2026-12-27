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
    const char *target = j->out_path[0] ? j->out_path : expand_home(j->dir, path, sizeof path);
    platform_reveal(target, j->out_path[0] != '\0');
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
 * \brief Paint state for the sidebar resize handle.
 */
typedef struct { bool active; } splitter_paint;

/**
 * \brief Draw the 1 px sidebar border, or a 2 px accent line while hovered/dragging.
 */
static void paint_sidebar_splitter(cui_ctx *ui, cui_rect r, void *user) {
    splitter_paint *p = static_cast<splitter_paint *>(user);
    if (p->active) {
        cui_color acc = cui_token_color(ui, CUI_TOKEN_ACCENT);
        acc.a = 140;
        cui_draw_rect(ui, cui_rect{ r.x, r.y, 2, r.h }, CUI_CORNERS(0), acc);
    } else {
        cui_draw_rect(ui, cui_rect{ r.x, r.y, 1, r.h }, CUI_CORNERS(0),
                      cui_token_color(ui, CUI_TOKEN_BORDER_SUBTLE));
    }
}

/**
 * \brief Draggable right edge of the sidebar, clamped to [min, max] width.
 */
static void sidebar_splitter(cui_ctx *ui, app_ui *s) {
    namespace tok = ui_tokens;
    bool *hover = static_cast<bool *>(
        cui_state(ui, cui_make_id(ui, "sidebar-split-hover"), sizeof(bool)));
    splitter_paint sp = { *hover || s->sidebar_dragging };
    cui_canvas_result res = cui_canvas(ui, "sidebar-splitter", CUI_PX(5), CUI_FILL,
                                       paint_sidebar_splitter, &sp, sizeof sp);
    *hover = res.hovered;
    if (res.pressed) s->sidebar_dragging = true;
    if (s->sidebar_dragging) {
        if (!cui_mouse_down(ui, CUI_MOUSE_LEFT)) {
            s->sidebar_dragging = false;
        } else {
            float w = cui_mouse_pos(ui).x;
            if (w < tok::sidebar_min_width) w = tok::sidebar_min_width;
            if (w > tok::sidebar_max_width) w = tok::sidebar_max_width;
            s->sidebar_width = w;
        }
    }
    if (res.hovered || s->sidebar_dragging) cui_set_cursor(ui, CUI_CURSOR_RESIZE_EW);
}

/**
 * \brief Draw one frame: collapsible/resizable sidebar, unified header, queue and detail.
 */
static void draw_frame(cui_ctx *ui, app_ui *s) {
    namespace tok = ui_tokens;
    if (mac_theme_consume_sidebar_toggle()) s->sidebar_collapsed = !s->sidebar_collapsed;
    float titlebar_h = mac_theme_titlebar_height();

    cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .pad = 0,
            .gap = 0, .align = CUI_ALIGN_STRETCH, .bg = CUI_COLOR_SURFACE) {
        if (!s->sidebar_collapsed) {
            ui_sidebar(ui, s);
            sidebar_splitter(ui, s);
        }
        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .gap = 0,
                   .bg = CUI_COLOR_SURFACE) {
            if (titlebar_h > 0.0f) {
                float pad_left = s->sidebar_collapsed ? 128.0f : tok::space_4;
                cui_row(ui, .width = CUI_FILL, .height = CUI_PX(titlebar_h),
                        .pad_right = tok::space_4, .pad_left = pad_left,
                        .gap = tok::space_3, .align = CUI_ALIGN_CENTER) {
                    cui_text(ui, ui_filter_label(s->tab),
                             .font = CUI_FONT_MEDIUM, .size = 15,
                             .color = CUI_COLOR_FOREGROUND, .nowrap = true);
                    cui_spacer(ui);
                    cui_row(ui, .id = "titlebar-controls", .gap = tok::space_3,
                            .align = CUI_ALIGN_CENTER) {
                        ui_queue_actions(ui, s);
                    }
                    cui_box(ui, .width = CUI_PX(tok::space_2));
                    ui_speed_readout(ui, s);
                }
                bool modal_open = s->add.open || s->settings.open || s->setup.open;
                cui_rect cr = modal_open ? cui_rect{ 0, 0, 0, 0 }
                                         : cui_get_rect(ui, cui_make_id(ui, "titlebar-controls"));
                mac_theme_set_titlebar_controls_rect(cr);
            } else {
                mac_theme_set_titlebar_controls_rect(cui_rect{ 0, 0, 0, 0 });
            }
            cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .gap = 0,
                    .align = CUI_ALIGN_STRETCH) {
                ui_queue(ui, s);
                if (ui_detail_visible(s)) {
                    cui_box(ui, .width = CUI_PX(1), .height = CUI_FILL,
                            .bg = CUI_COLOR_BORDER_SUBTLE);
                    ui_detail(ui, s);
                }
            }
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
}

/**
 * \brief FNV-1a hash for a short hostname slice.
 */
static uint32_t host_hash(const char *s, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) {
        h ^= (unsigned char)s[i];
        h *= 16777619u;
    }
    return h;
}

/**
 * \brief True when host is a known HLS page host or one of its subdomains.
 */
static bool is_capture_host(const char *host) {
    static const struct { uint32_t hash; size_t len; } bases[] = {
        { 0x5efe42e3u, 8 },   /* primary host */
        { 0xcf3d6e58u, 7 },   /* alternate host */
    };
    size_t h = strlen(host);
    for (size_t i = 0; i < sizeof bases / sizeof bases[0]; i++) {
        size_t n = bases[i].len;
        if (h == n && host_hash(host, n) == bases[i].hash) return true;
        if (h > n && host[h - n - 1] == '.' && host_hash(host + h - n, n) == bases[i].hash)
            return true;
    }
    return false;
}

/**
 * \brief True for a known HLS video page URL that needs a page WebView capture.
 */
static bool is_capture_page_url(const char *url) {
    if (strncmp(url, "http://", 7) != 0 && strncmp(url, "https://", 8) != 0) return false;
    const char *p = strstr(url, "://");
    if (!p) return false;
    p += 3;
    const char *end = strpbrk(p, "/?#");
    size_t hlen = end ? (size_t)(end - p) : strlen(p);
    if (hlen >= 128) return false;
    char host[128];
    memcpy(host, p, hlen);
    host[hlen] = '\0';
    char *colon = strrchr(host, ':');
    if (colon) *colon = '\0';
    if (!is_capture_host(host)) return false;
    const char *path = end && *end ? end : "";
    return strncmp(path, "/videos/", 8) == 0;
}

/**
 * \brief Chosen probed format, or the Best available fallback.
 */
static void selected_job_format(const app_ui *s, dl_format *out) {
    if (s->add.probe_state == DL_PROBE_READY && s->add.probe_count > 0) {
        int idx = s->add.format_idx;
        if (idx < 0 || idx >= s->add.probe_count) idx = 0;
        *out = s->add.probe_items[idx];
        return;
    }
    jobs_best_format(out);
}

/**
 * \brief Add a job and select it when the queue was empty.
 */
static void queue_job(cui_ctx *ui, app_ui *s, const dl_format *fmt, const char *url,
                      const char *referer, const char *ua, const char *title) {
    const char *dir = s->add.folder_idx == 1 ? "~/Movies" : s->settings.out_dir;
    int id = jobs_add_format(url, fmt, dir, referer, ua, title);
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
    if (s->add.want_add) {
        s->add.want_add = false;
        dl_format chosen{};
        selected_job_format(s, &chosen);
        if (s->add.url[0] && is_capture_page_url(s->add.url)) {
            if (!platform_capture_supported()) {
                cui_toast(ui, "Paste the direct .m3u8 link on this platform",
                          .tone = CUI_TONE_WARNING);
            } else {
                platform_capture_result cap{};
                dl_format best;
                jobs_best_format(&best);
                if (platform_capture_m3u8(s->add.url, &cap))
                    queue_job(ui, s, &best, cap.url, cap.referer,
                              cap.user_agent, cap.title);
                else
                    cui_toast(ui, "Page check cancelled or no video link found",
                              .tone = CUI_TONE_WARNING);
            }
            s->add.url[0] = '\0';
        } else if (s->add.url[0]) {
            queue_job(ui, s, &chosen, s->add.url, NULL, NULL, NULL);
            s->add.url[0] = '\0';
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
    if (!s->settings.open && !s->add.open && !s->setup.open) handle_shortcuts(ui, s);

    handle_wants(ui, s);
    if (!s->add.open && s->add.probe_gen) {
        jobs_probe_cancel(s->add.probe_gen);
        s->add.probe_gen = 0;
        s->add.probe_state = DL_PROBE_IDLE;
        s->add.probe_count = 0;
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
    /* 224 sidebar + 1 divider + 700 list + 1 divider + 356 detail */
    desc.min_width = 1282;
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
