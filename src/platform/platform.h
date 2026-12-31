/**
 * \file platform.h
 * \brief Small platform services shared by the manager and the UI.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

/**
 * \brief User home directory, or an empty string when unknown.
 *
 * Unix uses HOME; Windows uses USERPROFILE. The returned string is owned by
 * the environment and must not be freed.
 */
const char *platform_home(void);

/**
 * \brief Fill out with the app config directory, creating it when missing.
 *
 * Unix stores files under ~/.config/dlmanager; Windows under %APPDATA%/Snag.
 *
 * \param out destination buffer
 * \param cap capacity of out
 * \return false when no home directory is available
 */
bool platform_config_dir(char *out, size_t cap);

/**
 * \brief Add common package-manager tool directories to PATH at startup.
 *
 * A GUI app does not inherit the shell PATH, so tools installed by Homebrew,
 * WinGet, Scoop or Chocolatey can be missing. Existing directories are
 * prepended to PATH; every child process inherits the updated value.
 */
void platform_setup_tool_path(void);

/**
 * \brief Find one tool on PATH.
 *
 * Windows also tries the usual executable extensions such as .exe.
 *
 * \param name tool name without extension, e.g. "yt-dlp"
 * \param out receives the absolute executable path
 * \param cap capacity of out
 * \return true when an executable was found
 */
bool platform_find_tool(const char *name, char *out, size_t cap);

/**
 * \brief Platform-specific install command for one required tool.
 *
 * \param tool tool name, e.g. "yt-dlp", "aria2c", "ffmpeg" or "curl"
 * \return static command string for this platform
 */
const char *platform_install_command(const char *tool);

/**
 * \brief Reveal a file or folder in the system file manager.
 *
 * \param path file or folder to reveal
 * \param select_file true to select the file itself, false to open the folder
 */
void platform_reveal(const char *path, bool select_file);

struct resolved_media;

/**
 * \brief True when this build can open a page WebView and capture its stream.
 */
bool platform_capture_supported(void);

/** \brief The Add dialog reviews a selection; a failed job retries immediately. */
enum class capture_action { select, download };

/**
 * \brief Open the media picker on the main thread. Detection never confirms a download.
 *
 * The user completes any interactive check (for example Cloudflare) in the
 * visible window. Closing the window cancels. macOS uses WKWebView; other
 * platforms return false without opening UI.
 *
 * \param page_url page URL to load
 * \param out receives the captured URL and page metadata
 * \param action controls whether the confirmation promises an immediate retry
 * \return true only when the user confirms a detected HTTP(S) media URL
 */
bool platform_capture_media(const char *page_url, resolved_media *out,
                            capture_action action = capture_action::download);

