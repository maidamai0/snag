/**
 * \file platform.cpp
 * \brief Linux platform services: config dir, tool PATH and file manager reveal.
 */
#include "platform/platform.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <sys/stat.h>
#include <unistd.h>

/**
 * \brief Return the HOME directory without copying it.
 */
const char *platform_home(void) {
    const char *home = getenv("HOME");
    return home ? home : "";
}

/**
 * \brief Create ~/.config/dlmanager and return its path.
 */
bool platform_config_dir(char *out, size_t cap) {
    const char *home = platform_home();
    if (!*home) return false;
    char base[512];
    snprintf(base, sizeof base, "%s/.config/dlmanager", home);
    std::error_code ec;
    std::filesystem::create_directories(base, ec);
    snprintf(out, cap, "%s", base);
    return true;
}

/**
 * \brief Prepend /usr/local/bin and ~/.local/bin to PATH when they exist.
 */
void platform_setup_tool_path(void) {
    const char *home = platform_home();
    char local_bin[512] = "";
    if (*home) snprintf(local_bin, sizeof local_bin, "%s/.local/bin", home);
    const char *extra[] = { "/usr/local/bin", local_bin };
    const char *cur = getenv("PATH");
    char buf[4096];
    size_t len = 0;
    buf[0] = '\0';
    for (size_t i = 0; i < sizeof extra / sizeof extra[0]; i++) {
        if (!*extra[i] || access(extra[i], X_OK) != 0) continue;
        int n = snprintf(buf + len, sizeof buf - len, "%s:", extra[i]);
        if (n < 0 || (size_t)n >= sizeof buf - len) break;
        len += (size_t)n;
    }
    if (len == 0) return;
    if (cur && *cur) {
        snprintf(buf + len, sizeof buf - len, "%s", cur);
    } else {
        buf[len - 1] = '\0';
    }
    setenv("PATH", buf, 1);
}

/**
 * \brief Search PATH directories for an executable regular file.
 */
bool platform_find_tool(const char *name, char *out, size_t cap) {
    const char *path = getenv("PATH");
    if (!path) return false;
    const char *p = path;
    while (*p) {
        const char *end = strchr(p, ':');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        if (len > 0 && len < 400) {
            char cand[512];
            snprintf(cand, sizeof cand, "%.*s/%s", (int)len, p, name);
            struct stat st;
            if (stat(cand, &st) == 0 && S_ISREG(st.st_mode) && access(cand, X_OK) == 0) {
                snprintf(out, cap, "%s", cand);
                return true;
            }
        }
        if (!end) break;
        p = end + 1;
    }
    return false;
}

/**
 * \brief APT install command for one tool.
 */
const char *platform_install_command(const char *tool) {
    if (strcmp(tool, "yt-dlp") == 0) return "sudo apt install yt-dlp";
    if (strcmp(tool, "aria2c") == 0) return "sudo apt install aria2";
    if (strcmp(tool, "ffmpeg") == 0) return "sudo apt install ffmpeg";
    if (strcmp(tool, "curl") == 0) return "sudo apt install curl";
    return "";
}

/**
 * \brief Open the file's folder with xdg-open; forks and returns at once.
 */
void platform_reveal(const char *path, bool select_file) {
    char dir[512];
    snprintf(dir, sizeof dir, "%s", path);
    if (select_file) {
        char *slash = strrchr(dir, '/');
        if (slash && slash != dir) {
            *slash = '\0';
        } else {
            snprintf(dir, sizeof dir, ".");
        }
    }
    pid_t pid = fork();
    if (pid != 0) return;
    execlp("xdg-open", "xdg-open", dir, (char *)NULL);
    _exit(127);
}
