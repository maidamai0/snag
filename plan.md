# Snag — Plan v1

## Goal

A desktop download manager in C++20. CUI (C library, latest master via
CMake FetchContent) draws the window. yt-dlp resolves each
link and runs aria2c as its file downloader. ffmpeg merges video and audio, as
yt-dlp already does.

UI is fixed by `ui/mockup.html`, kept in step with the app.

## Assumptions

These follow from the approved mockup. Correct any of them before we start.

- A queue from day one. Two jobs run at once, the rest wait.
- One URL = one job. Playlists are out of scope for v1.
- Format is fixed per job: best video up to 1080p + best audio, merged to mp4.
  A per-job picker comes later.
- One app window. Detail pane on the right, log at the bottom of it.
- macOS first. CUI gives Windows and Linux for free, but we test on macOS.

## Verified backend facts

I ran this on this machine. It works and prints machine-readable lines.

```
yt-dlp --no-simulate --progress --newline --progress-delta 0.5 \
  --print "before_dl:META\t%(title)s\t%(duration)s\t%(ext)s\t%(thumbnail)s" \
  --progress-template "download:DL\t%(progress.downloaded_bytes)s\t%(progress.total_bytes)s\t%(progress.total_bytes_estimate)s\t%(progress.speed)s\t%(progress.eta)s" \
  --print "after_move:FINAL\t%(filepath)s" \
  --downloader aria2c \
  --downloader-args "aria2c:--max-tries=10 --retry-wait=2 --max-overall-download-limit=15000000" \
  -f "bv*[height<=1080]+ba/b[height<=1080]/b" --merge-output-format mp4 \
  -o "<dir>/%(title)s.%(ext)s" --no-playlist URL
```

- aria2c's default retry gives up the whole file when googlevideo drops one TLS
  handshake. `--max-tries=10 --retry-wait=2` fixes that. yt-dlp 2026.10.26 also
  had a broken JS challenge solver; 2026.12.12 works.

- `--print` implies `--quiet`, so `--progress` is required to get progress back.
- `--newline` puts each update on its own line. `--progress-delta 0.5` throttles.
- Our lines start with `META\t`, `DL\t`, `FINAL\t`. Any other line goes to the
  job's log pane. Filtering on a prefix means aria2c's own noise is harmless.
- `total_bytes` can be `NA` (live streams, chunked). Fall back to the estimate,
  else show no total.
- Exit code 0 = done. Non-zero = failed; last stderr line is the message.

## Architecture

```
window thread (CUI)          manager thread              children
  frame(): draw from job  ←  owns job table          →  yt-dlp ── aria2c
  table under mutex          fork/exec + poll()         ffmpeg (merge)
  cui_request_wakeup(0.5)    parses lines, updates
                             mutex, cui_app_wake(app)
```

- `cui_ctx` stays on the window thread. Only `cui_app_wake` is called from
  the manager thread. Workers are joined before `cui_app_destroy`.
- The manager thread is one thread, not one per job. It spawns children and
  reads their pipes with `poll()`, so one thread serves every job.
- Job table is one array under one mutex. The window thread copies the rows it
  needs at the top of each frame.
- Concurrency cap: a job in `queued` starts when an active slot is free.
- Each child gets its own process group (`setpgid` in the child), so cancel and
  pause hit yt-dlp and its aria2c child together.

## Job state machine

```
queued → downloading → merging → done
   ↓         ↓            ↓
 paused ← → downloading  failed → (retry) queued
 cancelled
```

- Pause: `SIGSTOP` to the process group. Resume: `SIGCONT`. The connection and
  the aria2c control file stay intact, so this is the cheap path.
- Cancel: `SIGKILL` to the group, delete the part files yt-dlp/aria2c left.
- Retry: re-run the same URL. yt-dlp resumes from the `.part` file on its own.

## Known limitation (accepted in v1)

aria2c runs as one child per file, spawned by yt-dlp. So a speed limit applies
per job, and the total speed is the sum of active jobs. A true global cap and
reordering need a single aria2 RPC daemon. That is the later step, not v1.

## Files

```
CMakeLists.txt          FetchContent latest CUI (git master), C++20 app, tests
src/main.cpp            app desc, frame loop, theme and settings wiring
src/jobs.h / jobs.cpp   job table, mutex, manager thread, concurrency cap, thumbnails
src/ytdlp.h / ytdlp.cpp argv build, fork/exec, line parse, signal helpers
src/store.h / store.cpp queue + settings TSV files, load and save
src/ui/ui.h             screen state and panel entry points
src/ui/cui_cpp.h        C++20 forms of CUI's named-argument and block macros
src/ui/addbar.cpp       Add download dialog: link, format, folder
src/ui/queue.cpp        header controls, job list, row quick actions and menu
src/ui/detail.cpp       thumbnail, facts, actions, log pane
src/ui/sidebar.cpp      sidebar: filters with colored icons, counts, Settings
src/ui/settings.cpp     settings dialog: appearance, folder, concurrency, limit
src/platform/mac_theme.h        window chrome theme hooks
src/platform/macos/mac_theme.cpp  AppKit title bar and background sync
src/platform/generic/mac_theme.cpp  fallback hooks
tests/test_jobs.cpp     headless manager test against a local HTTP server
ui/mockup.html  current visual mockup
assets/macos/   Info.plist template, AppIcon.icns
assets/linux/   desktop entry and icon
assets/windows/ app.rc and AppIcon.ico
.github/workflows/build.yml  CI: build + CPack on macOS, Linux, Windows

Settings are key/value text (`~/.config/dlmanager/settings.tsv`). The queue is a
small versioned binary snapshot (`~/.config/dlmanager/queue.bin`): magic, count,
then length-prefixed records; no parser library, no escaping, no dependency. It
saves on every state change and on exit. An old queue.tsv is migrated once.

## Milestones

**M1 — Window and static screen.** CMake builds. Window opens. The mockup
layout renders from a hardcoded array of jobs. No backend yet. This proves the
CUI mapping before any process code exists.

**M2 — Real jobs.** Add bar starts a job. Manager thread spawns yt-dlp, parses
`META`/`DL`/`FINAL`, updates the row. Concurrency cap. Toast on finish.

**M3 — Control.** Pause, resume, cancel, retry. Detail pane actions wired.
Open folder via the platform shell.

**M4 — Persistence.** Save and load queue and settings. Interrupted jobs come
back as paused. Settings: output folder, concurrency, per-job speed limit,
theme (light, dark, or follow the system).

**M5 — Polish.** Keyboard: paste-anywhere to add, pause all, clear finished.
Error text in the detail pane. Search field filters the table.

## Runtime dependencies

`yt-dlp` and `aria2c` on PATH (downloads), `ffmpeg` on PATH (merging and
the thumbnail conversion), `curl` on PATH (thumbnail fetch). A missing
yt-dlp shows "yt-dlp not found on PATH" on the row; a missing curl or ffmpeg
leaves the thumbnail placeholder.

## Deferred — robust downloads (long-term optimization)

Not in the current round; schedule as a separate task:
- More format presets (best available, 1080p, 720p, audio m4a/mp3, custom
  format string) and drop the hard-coded `format < 3` checks.
- Automatic retry with backoff for transient failures (network, TLS, expired
  URLs), keeping the `.part` file so yt-dlp resumes.
- Fallback from aria2c to yt-dlp's native downloader when aria2c fails, and
  `--merge-output-format mp4/mkv` so vp9/av1 merges do not fail.
- Startup check for `yt-dlp`, `aria2c`, `ffmpeg`, `curl` with one clear message.
- Optional later: per-link format probing (`yt-dlp` on paste), playlists,
  multiple links, browser cookies for login-only sites.

## Risks

- Modal dialogs and native file pickers come from CUI (`cui_dialogs`). Confirm
  they exist on macOS before M4.
- Long titles and paths need elision in the table. The mockup already shows
  single-line ellipsis; CUI `.nowrap` plus fixed column width must do the same.
- Live streams never reach 100%. Treat `is_live` from a template field as
  "no progress bar, spinner instead".

## Decisions I am making unless you object

- Pause uses signals, not kill-and-restart. Faster, keeps the connection.
- Settings stay plain TSV; the queue is a small binary snapshot. No dependency.
- No plugin loading, no config beyond the settings above.
