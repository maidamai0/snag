/**
 * \file media_scan.h
 * \brief One page snapshot. WebKit runs this in the page world to read player globals.
 * Native code retains earlier URLs across playback changes and navigation.
 */
#pragma once

static constexpr char media_scan[] = R"JS((() => {
    const found = new Map();
    function add(raw, details = {}) {
        if (typeof raw !== 'string' || !raw.trim()) return;
        let url;
        try { url = new URL(raw, document.baseURI); } catch { return; }
        if (!['http:', 'https:'].includes(url.protocol)) return;
        const key = url.href;
        const item = found.get(key) || {url: key, playing: false};
        if (!item.playing || details.playing) Object.assign(item, details);
        found.set(key, item);
    }
    for (const v of document.querySelectorAll('video')) {
        const info = {playing: !v.paused && !v.ended && v.readyState >= 2};
        if (Number.isFinite(v.duration) && v.duration > 0) info.seconds = Math.round(v.duration);
        if (v.videoWidth && v.videoHeight) info.resolution = `${v.videoWidth}×${v.videoHeight}`;
        add(v.currentSrc, info);
        add(v.getAttribute('src'));
        for (const source of v.querySelectorAll('source[src]')) add(source.src);
    }
    try { add(window.hlsUrl); } catch {}
    for (const script of document.scripts) {
        if (script.src) continue;
        for (const m of script.textContent.matchAll(/\bhlsUrl\s*=\s*['"]([^'"]+)['"]/g))
            add(m[1].replaceAll('\\/', '/'));
    }
    for (const entry of performance.getEntriesByType('resource')) {
        if (!/\.(mp4|webm|m3u8)(?:[?#]|$)/i.test(entry.name)) continue;
        // Byte ranges and playlist lengths are not the size of a video.
        const full = entry.responseStatus === 200 && !/\.m3u8(?:[?#]|$)/i.test(entry.name);
        add(entry.name);
        if (full && entry.encodedBodySize && found.has(entry.name))
            found.get(entry.name).bytes = entry.encodedBodySize;
    }
    return {page: location.href, title: document.title, ua: navigator.userAgent,
            videos: Array.from(found.values())};
})())JS";
