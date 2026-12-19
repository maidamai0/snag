/**
 * \file platform.cpp
 * \brief Windows platform services: config dir, tool PATH and Explorer reveal.
 */
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>

#include "platform/platform.h"

/**
 * \brief Convert a UTF-8 string to UTF-16.
 */
static std::wstring w_from_utf8(const char *s) {
    if (!s || !*s) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 1) return std::wstring();
    std::wstring w((size_t)n - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w.data(), n);
    return w;
}

/**
 * \brief Return USERPROFILE without copying it.
 */
const char *platform_home(void) {
    const char *home = getenv("USERPROFILE");
    return home ? home : "";
}

/**
 * \brief Create %APPDATA%/Snag (or fall back under USERPROFILE) and return it.
 */
bool platform_config_dir(char *out, size_t cap) {
    const char *appdata = getenv("APPDATA");
    const char *home = platform_home();
    char base[512];
    if (appdata && *appdata) {
        snprintf(base, sizeof base, "%s\\Snag", appdata);
    } else if (*home) {
        snprintf(base, sizeof base, "%s\\.config\\dlmanager", home);
    } else {
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(base, ec);
    snprintf(out, cap, "%s", base);
    return true;
}

/**
 * \brief Prepend WinGet, Scoop and Chocolatey tool dirs to PATH when present.
 */
void platform_setup_tool_path(void) {
    const char *local = getenv("LOCALAPPDATA");
    const char *home = platform_home();
    std::wstring dirs[3];
    if (local && *local) {
        dirs[0] = w_from_utf8(local) + L"\\Microsoft\\WinGet\\Links";
    }
    if (*home) {
        dirs[1] = w_from_utf8(home) + L"\\scoop\\shims";
    }
    dirs[2] = L"C:\\ProgramData\\chocolatey\\bin";

    DWORD cur_len = GetEnvironmentVariableW(L"PATH", NULL, 0);
    std::wstring cur;
    if (cur_len > 0) {
        cur.resize(cur_len);
        DWORD got = GetEnvironmentVariableW(L"PATH", cur.data(), cur_len);
        if (got > 0 && got < cur_len) cur.resize(got);
        else cur.clear();
    }
    std::wstring added;
    for (const std::wstring &d : dirs) {
        DWORD attrs = GetFileAttributesW(d.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (!added.empty()) added.push_back(L';');
        added += d;
    }
    if (added.empty()) return;
    std::wstring combined = added;
    if (!cur.empty()) {
        combined.push_back(L';');
        combined += cur;
    }
    SetEnvironmentVariableW(L"PATH", combined.c_str());
}

/**
 * \brief Convert a UTF-16 string to UTF-8, false when it does not fit.
 */
static bool utf8_from_w(const std::wstring &w, char *out, size_t cap) {
    if (cap == 0) return false;
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, out, (int)cap, NULL, NULL);
    return n > 0;
}

/**
 * \brief Search PATH directories for an executable with a common extension.
 */
bool platform_find_tool(const char *name, char *out, size_t cap) {
    DWORD len = GetEnvironmentVariableW(L"PATH", NULL, 0);
    if (len == 0) return false;
    std::wstring path(len, L'\0');
    DWORD got = GetEnvironmentVariableW(L"PATH", path.data(), len);
    if (got == 0 || got >= len) return false;
    path.resize(got);

    std::wstring wname = w_from_utf8(name);
    if (wname.empty()) return false;
    size_t start = 0;
    while (start <= path.size()) {
        size_t end = path.find(L';', start);
        if (end == std::wstring::npos) end = path.size();
        std::wstring dir = path.substr(start, end - start);
        if (!dir.empty()) {
            while (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/'))
                dir.pop_back();
            const wchar_t *exts[] = { L".exe", L"" };
            for (const wchar_t *ext : exts) {
                std::wstring cand = dir + L"\\" + wname + ext;
                DWORD attrs = GetFileAttributesW(cand.c_str());
                if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
                    if (utf8_from_w(cand, out, cap)) return true;
                }
            }
        }
        if (end == path.size()) break;
        start = end + 1;
    }
    return false;
}

/**
 * \brief WinGet install command for one tool.
 */
const char *platform_install_command(const char *tool) {
    if (strcmp(tool, "yt-dlp") == 0) return "winget install yt-dlp.yt-dlp";
    if (strcmp(tool, "aria2c") == 0) return "winget install aria2.aria2";
    if (strcmp(tool, "ffmpeg") == 0) return "winget install Gyan.FFmpeg";
    if (strcmp(tool, "curl") == 0) return "winget install cURL.cURL";
    return "";
}

/**
 * \brief Open Explorer with the file selected, or on the folder itself.
 */
void platform_reveal(const char *path, bool select_file) {
    std::wstring target = w_from_utf8(path);
    std::wstring args;
    if (select_file) {
        args = L"/select,\"";
        args += target;
        args.push_back(L'"');
    } else {
        args.push_back(L'"');
        args += target;
        args.push_back(L'"');
    }
    ShellExecuteW(NULL, L"open", L"explorer.exe", args.c_str(), NULL, SW_SHOWNORMAL);
}
