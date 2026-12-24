# Snag

Desktop download manager built with [CUI](https://github.com/yappologistic/CUI).
It queues video and audio links and downloads them with `yt-dlp` + `aria2c`.
Direct `.m3u8` (HLS) links work on every platform. On macOS, supported video
pages open a WebView window for the page check, then queue the extracted
stream URL. When `yt-dlp` cannot read a page, Snag tries its own page resolvers
(`src/resolve.cpp`) to find the stream.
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
