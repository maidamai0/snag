/**
 * \file webview.cpp
 * \brief Page WebView capture stub for platforms without a native implementation.
 */
#include "platform/platform.h"

/**
 * \brief False: this platform has no page capture WebView yet.
 */
bool platform_capture_supported(void) {
    return false;
}

/**
 * \brief Stub: page capture is unavailable on this platform.
 */
bool platform_capture_m3u8(const char *page_url, platform_capture_result *out) {
    (void)page_url;
    if (out) out->url[0] = '\0';
    return false;
}
