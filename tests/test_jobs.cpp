/**
 * \file test_jobs.c
 * \brief Headless test of the manager: pause, resume, cancel, retry.
 *
 * Runs against a local HTTP server, so it needs no network. Needs the real
 * yt-dlp, aria2c and python3 on PATH.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <time.h>
#include <unistd.h>

#include "jobs.h"

#define TEST_DIR "/tmp/dlmanager_test"
#define PORT "8791"
#define GOOD_URL "http://127.0.0.1:" PORT "/blob.mp4"
#define BAD_URL "http://127.0.0.1:1/nope.mp4"
#define HLS_URL "http://127.0.0.1:" PORT "/hls/index.m3u8"
#define OUT_DIR "/tmp/dlmanager_test/out"

static job_list view;
static int fails = 0;

/**
 * \brief Find a job in a fresh snapshot by id.
 */
static job *row(int id) {
    jobs_snapshot(&view);
    for (int i = 0; i < view.count; i++)
        if (view.items[i].id == id) return &view.items[i];
    return NULL;
}

/**
 * \brief Wait for a job to reach a state; returns the state it ended in.
 */
static job_state wait_for(int id, job_state want, int seconds) {
    for (int i = 0; i < seconds * 10; i++) {
        job *j = row(id);
        if (!j) return (job_state)-1;
        if (j->state == want) return want;
        usleep(100 * 1000);
    }
    job *j = row(id);
    return j ? j->state : (job_state)-1;
}

/**
 * \brief Wait until at least `bytes` are on disk.
 *
 * The fixture has no known total size, so progress stays indeterminate and
 * done_bytes is what moves.
 */
static bool wait_bytes(int id, double bytes, int seconds) {
    for (int i = 0; i < seconds * 10; i++) {
        job *j = row(id);
        if (!j || j->state == JOB_DONE || j->state == JOB_FAILED) return false;
        if (j->done_bytes >= bytes) return true;
        usleep(100 * 1000);
    }
    return false;
}

/**
 * \brief Wait until the job reports a positive speed.
 */
static bool wait_speed(int id, int seconds) {
    for (int i = 0; i < seconds * 10; i++) {
        job *j = row(id);
        if (!j) return false;
        if (j->speed > 0) return true;
        usleep(100 * 1000);
    }
    return false;
}

/**
 * \brief Wait until the job has recorded a part-file path.
 */
static bool wait_part(int id, int seconds) {
    for (int i = 0; i < seconds * 10; i++) {
        job *j = row(id);
        if (!j) return false;
        if (j->part_path[0]) return true;
        usleep(100 * 1000);
    }
    return false;
}

/**
 * \brief Print and count one test result.
 */
static void check(bool ok, const char *what) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) fails++;
}

/**
 * \brief Write a 12 MB file of zeroes for the local server to hand out.
 */
static bool make_fixture(void) {
    system("mkdir -p " TEST_DIR "/out");
    FILE *f = fopen(TEST_DIR "/blob.mp4", "wb");
    if (!f) return false;
    char block[64 * 1024] = { 0 };
    for (int i = 0; i < 192; i++) fwrite(block, 1, sizeof block, f);
    fclose(f);
    return true;
}


/**
 * \brief Build a short VOD HLS playlist and TS segments for the local server.
 */
static bool make_hls_fixture(void) {
    system("mkdir -p " TEST_DIR "/hls");
    const char *cmd =
        "ffmpeg -y -hide_banner -loglevel error "
        "-f lavfi -i testsrc2=size=320x240:rate=25 -f lavfi -i sine=frequency=440 "
        "-t 8 -c:v libx264 -preset ultrafast -pix_fmt yuv420p -c:a aac "
        "-f hls -hls_time 1 -hls_playlist_type vod "
        "-hls_segment_filename '" TEST_DIR "/hls/seg%03d.ts' "
        "'" TEST_DIR "/hls/index.m3u8'";
    if (system(cmd) != 0) return false;
    FILE *f = fopen(TEST_DIR "/hls/index.m3u8", "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

/**
 * \brief True while an HLS temp fragment or .ytdl file exists in OUT_DIR.
 */
static bool hls_temp_present(void) {
    std::string cmd = "ls " OUT_DIR "/.snag-*/index.mp4.part* " OUT_DIR "/.snag-*/index.mp4.ytdl 2>/dev/null | head -1";
    FILE *p = popen(cmd.c_str(), "r");
    if (!p) return false;
    char buf[64] = { 0 };
    bool any = fgets(buf, sizeof buf, p) != nullptr;
    pclose(p);
    return any;
}

/**
 * \brief Wait for an HLS temp file to appear.
 */
static bool wait_hls_temp(int seconds) {
    for (int i = 0; i < seconds * 5; i++) {
        if (hls_temp_present()) return true;
        usleep(200 * 1000);
    }
    return false;
}

/**
 * \brief HLS downloads to MP4, and cancel removes fragment temp files.
 */
static void test_hls(void) {
    jobs_set_limit(0);
    system("rm -f " OUT_DIR "/index.mp4 " OUT_DIR "/index.mp4.part* " OUT_DIR "/index.mp4.ytdl");
    int h = jobs_add(HLS_URL, 0, OUT_DIR);
    check(wait_for(h, JOB_DONE, 60) == JOB_DONE, "HLS job finishes as MP4");
    jobs_snapshot(&view);
    bool done_ok = false;
    for (int i = 0; i < view.count; i++)
        if (view.items[i].id == h && view.items[i].out_path[0])
            done_ok = access(view.items[i].out_path, F_OK) == 0;
    check(done_ok, "HLS output file exists");
    jobs_clear_finished();

    system("rm -f " OUT_DIR "/index.mp4 " OUT_DIR "/index.mp4.part* " OUT_DIR "/index.mp4.ytdl");
    jobs_set_limit(50 * 1024);
    int c = jobs_add(HLS_URL, 0, OUT_DIR);
    check(wait_hls_temp(20), "HLS temp file appears while downloading");
    check(wait_speed(c, 10), "HLS progress reports a live speed");
    jobs_cancel(c);
    usleep(700 * 1000);
    check(row(c) == nullptr, "HLS cancel removes the row");
    check(!hls_temp_present(), "HLS cancel removes fragment and .ytdl files");
    jobs_set_limit(0);
}


/**
 * \brief Pause/resume, failure/retry, cancel and clear finished.
 */
static void test_controls(void) {
    jobs_set_limit(2e6);   /* 12 MB / 2 MB/s = 6 s, slow enough to pause and cancel */

    int a = jobs_add(GOOD_URL, 2, OUT_DIR);
    check(jobs_add(GOOD_URL, 2, OUT_DIR) == -1, "same live url is not queued twice");
    check(wait_bytes(a, 500 * 1000, 20), "job starts downloading and bytes land on disk");
    check(row(a)->speed > 0, "speed is measured from the growing part file");
    jobs_pause(a);
    check(wait_for(a, JOB_PAUSED, 2) == JOB_PAUSED, "pause sets JOB_PAUSED");
    double b1 = row(a)->done_bytes;
    usleep(1500 * 1000);
    check(row(a)->done_bytes == b1, "no more bytes arrive while paused");
    jobs_resume(a);
    check(wait_for(a, JOB_DONE, 90) == JOB_DONE, "resume finishes the job");

    int b = jobs_add(BAD_URL, 0, OUT_DIR);
    check(wait_for(b, JOB_FAILED, 25) == JOB_FAILED, "bad url fails");
    check(row(b)->error[0] != 0, "error text is recorded");
    jobs_retry(b);
    usleep(500 * 1000);
    check(wait_for(b, JOB_FAILED, 25) == JOB_FAILED, "retry runs again and fails again");

    /* cancel removes the row and its part file. Delete the finished file
       first, or yt-dlp skips the download as already done. */
    system("rm -f " OUT_DIR "/blob.mp4");
    int c = jobs_add(GOOD_URL, 2, OUT_DIR);
    check(wait_bytes(c, 500 * 1000, 20) && wait_part(c, 5),
          "third job starts and tracks its part file");
    char part[512] = "";
    jobs_snapshot(&view);
    for (int i = 0; i < view.count; i++)
        if (view.items[i].id == c) snprintf(part, sizeof part, "%s", view.items[i].part_path);
    jobs_cancel(c);
    check(row(c) == NULL, "cancel removes the row");
    usleep(600 * 1000);
    check(part[0] && access(part, F_OK) != 0, "cancel deletes the part file");

    jobs_clear_finished();
    jobs_snapshot(&view);
    check(view.count == 0, "clear finished empties the queue");
}

/**
 * \brief Settings and queue survive a restart; paused jobs resume and finish.
 */
static void test_persistence(void) {
    system("rm -f " OUT_DIR "/blob.mp4");
    dl_settings want = { .out_dir = OUT_DIR, .concurrency = 3, .limit_bps = 2e6, .theme = 1 };
    jobs_set_settings(&want);
    int d = jobs_add(GOOD_URL, 2, OUT_DIR);
    check(wait_bytes(d, 300 * 1000, 20), "fourth job starts before the restart");
    jobs_pause(d);
    jobs_shutdown();

    jobs_init();
    jobs_snapshot(&view);
    check(view.count == 1, "queue restored after restart");
    int rid = view.count ? view.items[0].id : -1;
    check(view.count && view.items[0].state == JOB_PAUSED,
          "a job interrupted by shutdown comes back paused");
    dl_settings got;
    jobs_get_settings(&got);
    check(got.concurrency == 3 && got.limit_bps == 2e6 &&
          strcmp(got.out_dir, OUT_DIR) == 0, "settings restored after restart");
    check(got.theme == 1, "theme setting restored after restart");
    if (rid > 0) {
        check(!row(rid)->downloaded_at, "unfinished jobs have no download time");
        time_t resumed = time(nullptr);
        jobs_resume(rid);
        check(wait_for(rid, JOB_DONE, 90) == JOB_DONE,
              "a paused job restored from disk resumes and finishes");
        time_t completed = row(rid)->downloaded_at;
        check(completed >= resumed && completed <= time(nullptr), "completion records the download time");
        jobs_shutdown();
        jobs_init();
        jobs_snapshot(&view);
        check(view.count == 1 && view.items[0].downloaded_at == completed,
              "download time survives restart");
    }
}


/**
 * \brief Captured page metadata survives a queue save and load.
 */
static void test_job_meta(void) {
    jobs_clear_finished();
    jobs_add_ex("http://127.0.0.1:1/meta.mp4", 0, OUT_DIR,
                "https://example.com/videos/one/", "SnagTestUA/1.0",
                "Captured Page Title");
    jobs_shutdown();
    jobs_init();
    jobs_snapshot(&view);
    bool ok = false;
    int restored_id = -1;
    for (int i = 0; i < view.count; i++) {
        job *j = &view.items[i];
        if (strcmp(j->url, "http://127.0.0.1:1/meta.mp4") != 0) continue;
        restored_id = j->id;
        ok = strcmp(j->referer, "https://example.com/videos/one/") == 0 &&
             strcmp(j->user_agent, "SnagTestUA/1.0") == 0 &&
             strcmp(j->title, "Captured Page Title") == 0;
    }
    check(ok, "captured referer, UA and title survive restart");
    if (restored_id > 0) jobs_cancel(restored_id);
    jobs_snapshot(&view);
    check(view.count == 0, "metadata test job was removed");
}

/**
 * \brief A truncated queue file loads as an empty queue without crashing.
 */
static void test_corrupt_queue(void) {
    jobs_shutdown();
    char path[512];
    snprintf(path, sizeof path, "%s/.config/dlmanager/queue.bin", TEST_DIR "/home");
    FILE *f = fopen(path, "wb");
    if (f) {
        fwrite("DLQB\x01", 1, 5, f);
        fclose(f);
    }
    jobs_init();
    jobs_snapshot(&view);
    check(view.count == 0, "a truncated queue file loads as an empty queue");
}


/**
 * \brief Set up the fixture server, run both test groups, clean up.
 */
int main(void) {
    /* keep the real ~/.config/dlmanager out of this test */
    setenv("HOME", TEST_DIR "/home", 1);
    system("rm -rf " TEST_DIR " && mkdir -p " TEST_DIR "/home " TEST_DIR "/out");
    if (!make_fixture() || !make_hls_fixture()) { printf("cannot write fixture\n"); return 2; }
    system("python3 -m http.server " PORT " --directory " TEST_DIR " >/dev/null 2>&1 &");
    usleep(800 * 1000);

    system("rm -rf " OUT_DIR " && mkdir -p " OUT_DIR);
    jobs_init();
    test_controls();
    test_hls();
    test_persistence();
    test_job_meta();
    test_corrupt_queue();

    jobs_shutdown();
    system("pkill -f 'http.server " PORT "'");
    system("rm -rf " TEST_DIR);
    printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails != 0;
}
