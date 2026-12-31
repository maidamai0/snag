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
bool platform_capture_media(const char *page_url, resolved_media *out, capture_action) {
    (void)page_url;
    (void)out;
    return false;
}
