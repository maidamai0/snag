/**
 * \file deps.h
 * \brief Detect the external tools Snag needs and their install commands.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#define DL_TOOL_MAX 4

/**
 * \brief One required external tool and whether it was found on PATH.
 */
typedef struct {
    const char *name;       /**< command name, e.g. "yt-dlp" */
    const char *purpose;    /**< short description shown in the setup dialog */
    char path[512];         /**< detected executable path, empty when missing */
} dl_tool;

/**
 * \brief Result of checking every required tool.
 */
typedef struct {
    dl_tool items[DL_TOOL_MAX];
    int count;              /**< number of tools inspected */
    int missing;            /**< number of tools not found on PATH */
} dl_tool_status;

/**
 * \brief Search PATH for every required tool and fill st.
 *
 * Re-runs the platform PATH setup first so a tool installed while the app
 * stays open can be found on re-check.
 *
 * \param st receives the tool list and missing count
 */
void deps_check(dl_tool_status *st);

/**
 * \brief Platform-specific install command for one tool.
 *
 * \param tool tool name as listed in dl_tool.name
 * \return static command string, e.g. "brew install yt-dlp"
 */
const char *deps_install_command(const char *tool);
