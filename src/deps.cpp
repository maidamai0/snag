/**
 * \file deps.cpp
 * \brief Checks for yt-dlp, aria2c, ffmpeg and curl on PATH.
 */
#include "deps.h"

#include <stdio.h>
#include <string.h>

#include "platform/platform.h"

static const struct {
    const char *name;
    const char *purpose;
} required_tools[DL_TOOL_MAX] = {
    { "yt-dlp", "Fetches video info and drives the download" },
    { "aria2c", "Downloads media with parallel connections" },
    { "ffmpeg", "Merges picture and sound, makes thumbnails" },
    { "curl", "Fetches thumbnail images" },
};

/**
 * \brief Search PATH for each required tool and count the missing ones.
 */
void deps_check(dl_tool_status *st) {
    platform_setup_tool_path();
    st->count = DL_TOOL_MAX;
    st->missing = 0;
    for (int i = 0; i < DL_TOOL_MAX; i++) {
        dl_tool *t = &st->items[i];
        t->name = required_tools[i].name;
        t->purpose = required_tools[i].purpose;
        t->path[0] = '\0';
        if (!platform_find_tool(t->name, t->path, sizeof t->path)) st->missing++;
    }
}

/**
 * \brief Return the platform-specific install command for a tool.
 */
const char *deps_install_command(const char *tool) {
    return platform_install_command(tool);
}
