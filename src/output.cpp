/** \file output.cpp
 *  \brief The final extension is known only after yt-dlp has merged the tracks.
 *  Keep every job separate until an exclusive move claims the real filename.
 */
#include "output.h"
#include "platform/platform.h"

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#ifdef _WIN32
#include <windows.h>
#elif defined(__linux__)
#include <fcntl.h>
#endif

namespace fs = std::filesystem;

static std::string utf8(const fs::path &path) {
    auto text = path.u8string();
    return std::string(reinterpret_cast<const char *>(text.data()), text.size());
}

static fs::path from_utf8(const std::string &text) {
    return fs::path(std::u8string(text.begin(), text.end()));
}

static fs::path destination(const job &j) {
    std::string dir = j.dir;
    if (dir == "~" || dir.starts_with("~/")) {
        const char *home = platform_home();
        if (home && *home) dir.replace(0, 1, home);
    }
    auto path = from_utf8(dir).lexically_normal();
    if (!path.has_filename() && path != path.root_path()) path = path.parent_path();
    return path;
}

static bool valid_name(const std::string &name) {
    if (name.empty() || name.size() > 255 || name.back() == '.' || name.back() == ' ') return false;
    for (unsigned char c : name) if (c < 32 || strchr("/\\:*?\"<>|", c)) return false;
    return true;
}

/** \brief A restored queue must never redirect cleanup to an unrelated folder. */
static bool owned(const job &j) {
    auto path = from_utf8(j.stage);
    auto leaf = utf8(path.filename());
    std::error_code ec;
    return path.parent_path() == destination(j) &&
           leaf.starts_with(".snag-") && leaf.size() > 6 && leaf.find_first_not_of("0123456789", 6) == std::string::npos &&
           fs::is_directory(fs::symlink_status(path, ec));
}

static bool error(job &j, const char *message) {
    snprintf(j.error, sizeof j.error, "%s", message);
    return false;
}

/** \brief Never check then rename: another job or app may win the race. */
static std::error_code move_exclusive(const fs::path &from, const fs::path &to) {
#ifdef _WIN32
    if (MoveFileW(from.c_str(), to.c_str())) return {};
    return {static_cast<int>(GetLastError()), std::system_category()};
#elif defined(__APPLE__)
    if (!renamex_np(from.c_str(), to.c_str(), RENAME_EXCL)) return {};
    return {errno, std::generic_category()};
#elif defined(__linux__)
    if (!renameat2(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE)) return {};
    return {errno, std::generic_category()};
#else
    std::error_code ec;
    fs::create_hard_link(from, to, ec);
    return ec;
#endif
}

static void suggest(job &j) {
    const auto file = from_utf8(j.out_path);
    const auto suffix = utf8(file.extension());
    auto base = utf8(file.stem());
    for (int n = 1; n < 10000; ++n) {
        auto tail = " (" + std::to_string(n) + ")" + suffix;
        if (tail.size() >= 255) break;
        char stem[256];
        dl_utf8_copy(stem, sizeof stem - tail.size(), base.c_str());
        auto name = stem + tail;
        std::error_code ec;
        auto status = fs::symlink_status(file.parent_path() / from_utf8(name), ec);
        if (status.type() == fs::file_type::not_found) {
            snprintf(j.suggested_name, sizeof j.suggested_name, "%s", name.c_str());
            return;
        }
        if (ec) break;
    }
    j.suggested_name[0] = 0;
}


bool output_prepare(job &j) {
    if (j.stage[0] && owned(j)) return true;
    std::error_code ec;
    const auto dir = destination(j);
    fs::create_directories(dir, ec);
    if (!ec) {
        const auto seed = std::chrono::steady_clock::now().time_since_epoch().count();
        for (auto n = seed; n < seed + 100; ++n) {
            const auto path = dir / (".snag-" + std::to_string(n));
            auto text = utf8(path);
            if (text.size() >= sizeof j.stage) break;
            if (fs::create_directory(path, ec)) {
                snprintf(j.stage, sizeof j.stage, "%s", text.c_str());
                return true;
            }
            if (ec) break;
        }
    }
    return error(j, "Could not create a temporary folder in the download folder.");
}

void output_received(job &j, const char *path) {
    auto file = from_utf8(path);
    auto name = utf8(file.filename());
    std::error_code ec;
    if (name.size() >= sizeof j.staged_name || !j.stage[0] ||
        !fs::equivalent(file.parent_path(), from_utf8(j.stage), ec)) return;
    snprintf(j.staged_name, sizeof j.staged_name, "%s", name.c_str());
    snprintf(j.out_path, sizeof j.out_path, "%s", utf8(destination(j) / file.filename()).c_str());
}

bool output_save(job &j, const char *name) {
    auto leaf = from_utf8(j.staged_name);
    if (!owned(j) || leaf.empty() || leaf.filename() != leaf)
        return error(j, "Download finished without a usable output file.");
    auto source = from_utf8(j.stage) / leaf;
    std::error_code ec;
    if (!fs::is_regular_file(fs::symlink_status(source, ec))) return error(j, "Downloaded file is missing.");
    j.needs_name = true;
    if (name && !valid_name(name)) return error(j, "Enter a filename without folders or special characters.");
    auto target = destination(j) / (name ? from_utf8(name) : leaf);
    auto text = utf8(target);
    if (text.size() >= sizeof j.out_path) return error(j, "Choose a shorter filename.");
    ec = move_exclusive(source, target);
    if (ec) {
        if (ec == std::errc::file_exists || ec == std::errc::is_a_directory) {
            suggest(j);
            return error(j, "This filename is already in use. Choose another name.");
        }
        return error(j, "Could not save the file. Check the name and folder permissions.");
    }
    snprintf(j.out_path, sizeof j.out_path, "%s", text.c_str());
    j.needs_name = false;
    j.part_path[0] = 0;
    output_discard(j);
    return true;
}

void output_discard(job &j) {
    if (!j.stage[0] || !owned(j)) return;
    std::error_code ec;
    fs::remove_all(from_utf8(j.stage), ec);
    j.stage[0] = j.staged_name[0] = j.suggested_name[0] = 0;
}
