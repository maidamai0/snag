/**
 * \file resolve.h
 * \brief Fallback for pages yt-dlp cannot read: find the media URL ourselves.
 *
 * Each supported kind of page is one entry in the resolver table in
 * resolve.cpp. Callers never name a site; they pass the page URL to both
 * functions and the table picks the entry.
 */
#pragma once

#include "platform/process.h"

/**
 * \brief What yt-dlp needs to download the media behind a page.
 *
 * The URL is often signed and expires, so do not save it. Resolve the page
 * again for each new attempt.
 */
typedef struct resolved_media {
    char url[1024];         /**< direct media or .m3u8 URL */
    char title[160];        /**< page title, empty when not found */
    char referer[384];      /**< value for the Referer header */
    char user_agent[256];   /**< the user agent the URL was requested with */
} resolved_media;

/**
 * \brief Start a child that fetches what the page's resolver needs.
 *
 * Does not block. Collect all of the child's output, then pass it to
 * resolve_parse() with the same page URL.
 *
 * \param page_url page the user added
 * \param out receives the child process and pipe handle
 * \return false when no resolver knows this page or the child did not start
 */
bool resolve_spawn(const char *page_url, child_proc *out);

/**
 * \brief Read the media URL from the output of a resolve_spawn() child.
 *
 * The output comes from a remote site and is treated as untrusted: only an
 * http(s) URL that fits in \ref resolved_media is accepted.
 *
 * \param page_url the URL given to resolve_spawn()
 * \param output everything the child printed
 * \param out filled only when the function returns true
 * \return false when the output holds no usable media URL
 */
bool resolve_parse(const char *page_url, const char *output, resolved_media *out);
