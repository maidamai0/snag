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
        if (last.state == JOB_DONE || last.state == JOB_FAILED) break;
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
    system("cd " TEST_DIR "/www && python3 " TEST_DIR "/server.py >/dev/null 2>&1 &");
    usleep(800 * 1000);

    jobs_init();
    test_fallback();
    jobs_shutdown();
    system("pkill -f " TEST_DIR "/server.py");
    system("rm -rf " TEST_DIR);
    std::printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails != 0;
}
