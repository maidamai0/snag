/**
 * \file platform.cpp
 * \brief macOS platform services: config dir, tool PATH and Finder reveal.
 */
#include "platform/platform.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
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
 * \brief Prepend Homebrew and /usr/local bin dirs to PATH when they exist.
 */
void platform_setup_tool_path(void) {
    const char *extra[] = { "/opt/homebrew/bin", "/usr/local/bin" };
    const char *cur = getenv("PATH");
    char buf[4096];
    size_t len = 0;
    buf[0] = '\0';
    for (size_t i = 0; i < sizeof extra / sizeof extra[0]; i++) {
        if (access(extra[i], X_OK) != 0) continue;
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
 * \brief Reveal with Finder; forks and returns at once.
 */
void platform_reveal(const char *path, bool select_file) {
    pid_t pid = fork();
    if (pid != 0) return;
    if (select_file) {
        execlp("open", "open", "-R", path, (char *)NULL);
    } else {
        execlp("open", "open", path, (char *)NULL);
    }
    _exit(127);
}
