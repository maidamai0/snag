/**
 * \file test_resolve.cpp
 * \brief Headless tests for the page resolvers and the job fallback.
 *
 * Runs against a local server that imitates a supported page, so it needs no
 * network. Needs yt-dlp, aria2c, ffmpeg, curl and python3 on PATH.
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>

#include "jobs.h"
#include "resolve.h"

#define TEST_DIR "/tmp/dlmanager_resolve_test"
#define OUT_DIR TEST_DIR "/out"
#define ORIGIN "http://127.0.0.1:8792"
#define PAGE ORIGIN "/comic/index/detail?video_key="

static job_list view;
static int fails = 0;

/** Page 1 works, page 2 has no stream. Each reply signs the URL differently. */
static const char SERVER[] = R"PY(
import http.server, itertools, json
serial = itertools.count(1)
class H(http.server.SimpleHTTPRequestHandler):
    def reply(self, body, kind):
        self.send_response(200)
        self.send_header('Content-Type', kind)
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)
    def do_GET(self):
        if self.path == '/clip.mp4' and self.headers.get('Range') == 'bytes=0-1023':
            with open('clip.mp4', 'rb') as clip:
                return self.reply(clip.read(1024), 'video/mp4')
        if self.path.startswith('/private/'):
            if self.headers.get('Referer') != 'http://127.0.0.1:8792/watch' or self.headers.get('User-Agent') != 'TestUA':
                return self.send_error(403)
            with open('clip.mp4', 'rb') as clip:
                return self.reply(clip.read(1024 if self.headers.get('Range') else -1), 'video/mp4')
        if self.path == '/embed':
            return self.reply(b'<html><video src="/clip.mp4"></video></html>', 'text/html')
        if self.path == '/broken.m3u8':
            return self.reply(b'#EXTM3U\n#EXT-X-TARGETDURATION:2\n#EXTINF:2,\nmissing.ts\n#EXT-X-ENDLIST\n', 'application/vnd.apple.mpegurl')
        if self.path.startswith('/comic/'):
            return self.reply(b'<html><div data-video_title="A/B 100% &amp; more"></div></html>', 'text/html')
        super().do_GET()
    def do_POST(self):
        self.rfile.read(int(self.headers.get('Content-Length', 0)))
        ok = self.path == '/api/videos/1/playback'
        url = 'http://127.0.0.1:8792/index.m3u8?n=%d&v=3' % next(serial)
        data = {'streams': {'hevc': '', 'main': url}} if ok else {}
        body = json.dumps({'data': data}, separators=(',', ':')).replace('&', '\\u0026')
        self.reply(body.encode(), 'application/json')
    def log_message(self, *a): pass
http.server.ThreadingHTTPServer(('127.0.0.1', 8792), H).serve_forever()
)PY";

/**
 * \brief Print and count one test result.
 */
static void check(bool ok, const char *what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) fails++;
}

/**
 * \brief Wait until a job is done or failed; returns its last snapshot.
 */
static job wait_end(int id) {
    job last{};
    for (int i = 0; i < 400; i++) {
        jobs_snapshot(&view);
        for (int k = 0; k < view.count; k++)
            if (view.items[k].id == id) last = view.items[k];
        if (last.state == JOB_DONE || last.state == JOB_FAILED || last.needs_name) break;
        usleep(100 * 1000);
    }
    return last;
}

/**
 * \brief Which pages are claimed, and what is accepted from a reply.
 */
static void test_parse() {
    const char *page = "https://mirror.example/comic/index/detail?video_key=42";
    resolved_media m;
    const char *good = "{\"streams\":{\"hevc\":\"\",\"main\":\"https:\\/\\/a.example\\/x.m3u8?k=1\\u0026v=3\"}}"
                       "<div data-video_title=\"One &amp; two\">";
    check(resolve_parse(page, good, &m) &&
          std::strcmp(m.url, "https://a.example/x.m3u8?k=1&v=3") == 0, "stream URL is decoded");
    check(std::strcmp(m.title, "One & two") == 0, "title is decoded");
    check(std::strcmp(m.referer, page) == 0 && m.user_agent[0], "referer and user agent are set");
    check(!resolve_parse(page, "{\"streams\":{\"main\":\"\"}}", &m), "empty URL is rejected");
    check(!resolve_parse(page, "{\"streams\":{\"main\":\"file:///etc/hosts\"}}", &m),
          "non-http URL is rejected");
    check(!resolve_parse(page, "{\"streams\":{\"main\":\"https://cut", &m), "cut reply is rejected");
    check(!resolve_parse(page, "", &m), "empty reply is rejected");
    check(!resolve_parse("https://mirror.example/comic/index/detail?video_key=", good, &m) &&
          !resolve_parse("https://mirror.example/other?video_key=42", good, &m),
          "other pages are not claimed");
}

/**
 * \brief A page yt-dlp rejects is resolved, downloaded and named by its title.
 */
static void test_fallback() {
    int ok = jobs_add(PAGE "1", 0, OUT_DIR);
    int bad = jobs_add(PAGE "2", 0, OUT_DIR);
    job j = wait_end(ok);
    check(j.state == JOB_DONE, "fallback downloads the stream");
    if (j.state != JOB_DONE) std::printf("     error: %s\n", j.error);
    check(std::strcmp(j.title, "A/B 100% & more") == 0, "row shows the page title");
    check(std::strcmp(j.url, PAGE "1") == 0, "job keeps the page URL");
    check(access(OUT_DIR "/A_B 100% & more.mp4", F_OK) == 0, "file is named after the title");

    job b = wait_end(bad);
    check(b.state == JOB_FAILED && std::strstr(b.error, "No video link"),
          "a page without a stream fails with a clear error");
    jobs_retry(bad);
    usleep(300 * 1000);
    check(wait_end(bad).state == JOB_FAILED, "retry runs the fallback again and ends");

    resolved_media capture{ORIGIN "/index.m3u8", "Browser capture", PAGE "2", "TestUA"};
    jobs_retry_with_media(bad, capture);
    job captured = wait_end(bad);
    check(captured.state == JOB_DONE && captured.id == bad && !strcmp(captured.url, PAGE "2") &&
          !strcmp(captured.dir, OUT_DIR), "browser retry keeps the job, page and folder");
    check(access(OUT_DIR "/Browser capture.mp4", F_OK) == 0, "browser title names the output");
    jobs_retry_with_media(bad, capture);
    check(wait_end(bad).state == JOB_DONE, "late capture cannot restart a completed job");
}

/**
 * \brief A failed capture must not loop or replace the page for a normal retry.
 */
static void test_browser_retry() {
    int id = jobs_add(ORIGIN "/unknown", 0, OUT_DIR);
    check(wait_end(id).state == JOB_FAILED, "unknown pages wait for manual retry");
    resolved_media capture{ORIGIN "/missing.mp4", "Missing", ORIGIN "/login", "TestUA"};
    jobs_retry_with_media(id, capture);
    job failed = wait_end(id);
    check(failed.state == JOB_FAILED && !strcmp(failed.media.url, capture.url),
          "failed browser stream stops after one attempt");
    jobs_retry(id);
    failed = wait_end(id);
    check(failed.state == JOB_FAILED && !failed.media.url[0] && !failed.referer[0] &&
          !failed.user_agent[0], "normal retry drops the captured URL and headers");
}

/** \brief Wait for the full discovery chain, not just format extraction. */
static dl_formats_snapshot discover(const char *url, const resolved_media *media = nullptr) {
    unsigned gen = jobs_probe_start(url, media);
    dl_formats_snapshot snap{};
    for (int i = 0; i < 400; ++i) {
        if (!jobs_probe_get(gen, &snap) || snap.state != DL_PROBE_RUNNING) break;
        usleep(50000);
    }
    return snap;
}

static void test_discovery() {
    unsigned old = jobs_probe_start(PAGE "1");
    auto file = discover(ORIGIN "/clip.mp4");
    check(!jobs_probe_get(old, nullptr), "editing the link invalidates the previous result");
    check(file.source == DL_DIRECT && file.count == 1 && !strcmp(file.items[0].selector, "b"),
          "direct MP4 passes a range check without format extraction");
    unsigned canceled = jobs_probe_start(PAGE "1");
    jobs_probe_cancel(canceled);
    check(!jobs_probe_get(canceled, nullptr), "cancel invalidates the active check");
    auto page = discover(ORIGIN "/embed");
    check(page.source == DL_YTDLP && page.count > 0, "yt-dlp finds an embedded video");
    auto resolved = discover(PAGE "1");
    check(resolved.source == DL_RESOLVER && resolved.count && resolved.media.url[0],
          "built-in resolver returns a checked stream before queueing");
    auto missing = discover(PAGE "2");
    check(missing.state == DL_PROBE_FAILED && !missing.count, "no formats after automatic failure");
    resolved_media media{};
    strcpy(media.url, ORIGIN "/broken.m3u8");
    auto broken = discover(PAGE "1", &media);
    check(broken.state == DL_PROBE_FAILED && !broken.count, "missing HLS segment blocks browser selection");
    jobs_snapshot(&view);
    check(!view.count, "discovery never creates jobs");
    strcpy(media.url, ORIGIN "/index.m3u8?temporary=yes");
    strcpy(media.title, "Selected in Add");
    strcpy(media.referer, PAGE "2");
    auto selected = discover(PAGE "2", &media);
    check(selected.source == DL_BROWSER && selected.count, "browser selection passes verification");
    if (!selected.count) return;
    int id = jobs_add_format(PAGE "2", &selected.items[0], OUT_DIR, selected.media);
    auto job = wait_end(id);
    check(job.state == JOB_DONE && !strcmp(job.url, PAGE "2") && !strcmp(job.media.url, media.url) &&
          !job.referer[0] && !strcmp(job.title, media.title), "queue uses checked media but keeps original page");
}

#ifdef __APPLE__
static job native_row(int id) {
    jobs_snapshot(&view);
    for (int i = 0; i < view.count; ++i) if (view.items[i].id == id) return view.items[i];
    return {};
}

/** \brief Browser delivery requires the same headers for the sample and full file. */
static void test_native() {
    resolved_media media{ORIGIN "/private/stream?key=temp", "Native sample", ORIGIN "/watch", "TestUA"};
    auto choice = discover(ORIGIN "/watch", &media);
    check(choice.count == 1 && choice.items[0].direct, "native browser probe recognizes extensionless MP4");
    if (!choice.items[0].direct) return;
    jobs_set_limit(100000);
    int id = jobs_add_format(ORIGIN "/watch", choice.items, OUT_DIR, media);
    for (int i = 0; i < 100 && !native_row(id).done_bytes; ++i) usleep(50000);
    jobs_pause(id);
    auto paused = native_row(id);
    usleep(350000);
    check(paused.state == JOB_PAUSED && paused.direct && paused.done_bytes > 0 &&
          paused.done_bytes < paused.size_bytes && paused.done_bytes == native_row(id).done_bytes,
          "native transfer reports progress and pauses");
    jobs_resume(id);
    auto saved = wait_end(id);
    check(saved.direct && saved.state == JOB_DONE && !strcmp(saved.url, ORIGIN "/watch") &&
          !system("cmp '" OUT_DIR "/Native sample.mp4' " TEST_DIR "/www/clip.mp4"),
          "native resume saves the complete video under the page title");
    int cancel = jobs_add_format(ORIGIN "/watch?second", choice.items, OUT_DIR, media);
    for (int i = 0; i < 100 && !native_row(cancel).done_bytes; ++i) usleep(50000);
    auto partial = native_row(cancel);
    jobs_cancel(cancel);
    check(partial.part_path[0] && access(partial.stage, F_OK) != 0 && !native_row(cancel).id,
          "native cancel removes only the temporary file and row");
    jobs_set_limit(0);
}
#endif

/** \brief Independent links with the same basename must never share output. */
static void test_filename_conflicts() {
    int a = jobs_add(ORIGIN "/clip.mp4?first", 0, OUT_DIR);
    int b = jobs_add(ORIGIN "/clip.mp4?second", 0, OUT_DIR);
    job first = wait_end(a), second = wait_end(b);
    if (first.needs_name) std::swap(first, second);
    check(first.state == JOB_DONE && second.needs_name && second.state == JOB_PAUSED,
          "two simultaneous links produce one saved file and one prompt");
    if (!second.needs_name) return;
    check(!strcmp(second.suggested_name, "clip (1).mp4"), "proposal keeps the extension");
    check(jobs_save_as(second.id, "../outside.mp4") && jobs_save_as(second.id, "clip.mp4"),
          "paths and existing filenames cannot replace files");
    jobs_shutdown();
    jobs_init();
    jobs_snapshot(&view);
    int pending = -1;
    for (int i = 0; i < view.count; ++i) if (view.items[i].needs_name) pending = view.items[i].id;
    check(pending > 0 && !jobs_save_as(pending, "Coast — 2.mp4"), "custom name saves after restart");
    if (pending > 0) {
        jobs_snapshot(&view);
        for (int i = 0; i < view.count; ++i) if (view.items[i].id == pending)
            check(second.downloaded_at && view.items[i].downloaded_at == second.downloaded_at,
                  "deferred rename preserves transfer completion time");
    }
    check(!system("cmp '" OUT_DIR "/Coast — 2.mp4' " TEST_DIR "/www/clip.mp4"), "custom save preserves bytes");
    FILE *f = fopen(OUT_DIR "/clip (1).mp4", "w");
    if (f) { fputs("existing", f); fclose(f); }
    int c = jobs_add(ORIGIN "/clip.mp4?third", 0, OUT_DIR);
    job third = wait_end(c);
    check(third.needs_name && !strcmp(third.suggested_name, "clip (2).mp4") &&
          !jobs_save_as(c, third.suggested_name), "default suggestion skips occupied suffixes");
    check(!system("cmp '" OUT_DIR "/clip (2).mp4' " TEST_DIR "/www/clip.mp4 && "
                  "printf existing | cmp - '" OUT_DIR "/clip (1).mp4'"), "both copies survive without overwriting");
}

/**
 * \brief Start the fixture server, run the tests, clean up.
 */
int main() {
    test_parse();

    setenv("HOME", TEST_DIR "/home", 1);   /* keep the real queue out of this test */
    system("rm -rf " TEST_DIR " && mkdir -p " TEST_DIR "/home " OUT_DIR " " TEST_DIR "/www");
    FILE *f = std::fopen(TEST_DIR "/server.py", "w");
    if (!f) return 2;
    std::fputs(SERVER, f);
    std::fclose(f);
    if (system("ffmpeg -y -loglevel error -f lavfi -i testsrc2=size=320x240:rate=25 -t 3 "
               "-c:v libx264 -preset ultrafast -pix_fmt yuv420p -f hls -hls_time 1 "
               "-hls_playlist_type vod " TEST_DIR "/www/index.m3u8") != 0) return 2;
    if (system("ffmpeg -y -loglevel error -i " TEST_DIR "/www/index.m3u8 -c copy " TEST_DIR "/www/clip.mp4")) return 2;
    system("cd " TEST_DIR "/www && python3 " TEST_DIR "/server.py >/dev/null 2>&1 &");
    usleep(800 * 1000);

    jobs_init();
    test_discovery();
    test_fallback();
    test_browser_retry();
#ifdef __APPLE__
    test_native();
#endif
    test_filename_conflicts();
    jobs_shutdown();
    system("pkill -f " TEST_DIR "/server.py");
    system("rm -rf " TEST_DIR);
    std::printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails != 0;
}
