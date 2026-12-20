/**
 * \file test_formats.cpp
 * \brief Headless tests for yt-dlp format probe parsing.
 */
#include <cstdio>
#include <cstring>

#include "jobs.h"

static int fails = 0;

/**
 * \brief Print and count one test result.
 */
static void check(bool ok, const char *what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) fails++;
}

/**
 * \brief Probe lines group by resolution, prefer combined, and append audio-only.
 */
int main() {
    jobs_probe_reset();
    const char *lines[] = {
        "F\tformat_id=http-10368\text=mp4\twidth=2112\theight=1472\tvcodec=NA\tacodec=NA\tfilesize=16758575\tprotocol=https\ttbr=10368",
        "F\tformat_id=hls-741\text=mp4\twidth=2112\theight=1472\tvcodec=avc1.640032\tacodec=none\tfilesize=NA\tprotocol=m3u8_native\ttbr=741.1",
        "F\tformat_id=140\text=m4a\twidth=NA\theight=NA\tvcodec=none\tacodec=mp4a.40.2\tfilesize=123456\tprotocol=https\ttbr=128",
        "F\tformat_id=137\text=mp4\twidth=1920\theight=1080\tvcodec=avc1.640028\tacodec=none\tfilesize=NA\tprotocol=https\ttbr=4000",
    };
    for (const char *line : lines) jobs_probe_parse_line(line);
    dl_format items[DL_PROBE_MAX_FORMATS];
    int n = jobs_probe_take_formats(items, DL_PROBE_MAX_FORMATS);
    check(n == 3, "groups duplicate resolution and adds audio");
    check(n > 0 && std::strcmp(items[0].label, "2112×1472 MP4 · 16.8 MB") == 0, "best format label carries resolution and size");
    check(n > 1 && std::strstr(items[1].selector, "137") != nullptr &&
          std::strstr(items[1].selector, "140") != nullptr && items[1].merge,
          "video+audio split builds merge selector");
    check(n == 3 && items[2].audio_only && std::strstr(items[2].selector, "140") != nullptr,
          "audio-only option is appended");
    std::printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails != 0;
}
