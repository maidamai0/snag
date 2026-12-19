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
