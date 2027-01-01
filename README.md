# Snag

Desktop download manager built with [CUI](https://github.com/yappologistic/CUI).
It queues video and audio links. On macOS, Snag checks and downloads direct
MP4 and WebM files with `URLSession`, including videos chosen in the browser.
It uses `yt-dlp` and `aria2c` for other sources and on other platforms.
Native transfers support pause and resume within a session. After an app
restart, they download from the beginning. Browser links may need to be
selected again.

**Add download** checks the link before queueing. Snag requests a small byte
range to identify direct media, then uses `yt-dlp` for extraction and format
checks when needed. If that fails, Snag tries a matching built-in resolver.
These checks test access now; links can expire before a download finishes.

On macOS, choose **Try in browser** at any point after pasting a web link.
Sign in if needed, play the video, then choose a stream in **Detected videos**.
The list keeps earlier streams and ads. **Use selected video** returns to Add
for verification. Choose a format and folder, then click **Add to queue**.
Closing the browser without choosing leaves the dialog unchanged.

For a failed job, choose **⋯ → Try in browser** and **Download selected** to
retry the same job. Some players do not expose a downloadable URL.

Each download uses its own temporary folder. If the final filename is taken,
Snag suggests a free name, such as `clip (1).mp4`. Edit it or press Enter to
save. **Decide later** keeps the file across restarts. Use **⋯ → Save as…**
to finish without downloading again.

Website: <https://maidamai0.github.io/snag/>

## Platforms

- macOS (universal `.app` in a DMG or ZIP)
- Windows 10/11 (ZIP with `snag.exe`)
- Linux (TGZ and DEB)

## Requirements

Snag calls these tools from `PATH`:

- `yt-dlp` — resolves the page and drives the download
- `aria2c` — downloads the media bytes with multiple connections
- `ffmpeg` — merges video + audio, decrypts/remuxes HLS and makes thumbnails
- `curl` — fetches thumbnails and pages `yt-dlp` cannot read

On Windows install them with WinGet, Scoop or Chocolatey so their folders are
on `PATH`, for example:

```
winget install yt-dlp.yt-dlp
winget install aria2.aria2
winget install Gyan.FFmpeg
```

`curl.exe` ships with Windows 10 and later.

## Build

CMake 3.28+ and a C++20 compiler are required. CUI is fetched automatically.

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
cmake --build build --target package
```

On Windows with the default Visual Studio generator:

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
cmake --build build --config Release --target package
```

## Tests

`test_jobs` runs the manager against a local HTTP server. It needs `yt-dlp`,
`aria2c`, `ffmpeg` and `python3` on `PATH`, and is built on Unix only.

```
./build/test_jobs
```

`test_resolve` checks the page resolvers the same way and needs the same tools.
