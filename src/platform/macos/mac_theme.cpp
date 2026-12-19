/**
 * \file mac_theme.cpp
 * \brief Keeps the macOS title bar and window background in step with the theme.
 *
 * CUI v1.5.0 sets NSWindow.appearance once when the window is created and
 * never updates it from cui_set_theme(), so switching to light inside a
 * window created dark left a dark title bar. These runtime calls change only
 * the window's appearance and background color; the content stays CUI's work.
 */
#include "platform/mac_theme.h"

#include <cui/cui_app.h>

#include <objc/message.h>
#include <objc/runtime.h>
#include <stdint.h>

/**
 * \brief Resolve NSColor.windowBackgroundColor in the given system appearance.
 */
cui_color mac_theme_window_bg(bool dark) {
    Class app_cls = objc_getClass("NSAppearance");
    Class str_cls = objc_getClass("NSString");
    Class color_cls = objc_getClass("NSColor");
    Class space_cls = objc_getClass("NSColorSpace");

    id name = ((id (*)(id, SEL, const char *))objc_msgSend)(
        (id)str_cls, sel_registerName("stringWithUTF8String:"),
        dark ? "NSAppearanceNameDarkAqua" : "NSAppearanceNameAqua");
    id appearance = ((id (*)(id, SEL, id))objc_msgSend)(
        (id)app_cls, sel_registerName("appearanceNamed:"), name);
    /* resolve the dynamic system color in that appearance */
    ((void (*)(id, SEL, id))objc_msgSend)((id)app_cls, sel_registerName("setCurrentAppearance:"),
                                          appearance);
    id wb = ((id (*)(id, SEL))objc_msgSend)((id)color_cls, sel_registerName("windowBackgroundColor"));
    id srgb = ((id (*)(id, SEL))objc_msgSend)((id)space_cls, sel_registerName("sRGBColorSpace"));
    id c = ((id (*)(id, SEL, id))objc_msgSend)(wb, sel_registerName("colorUsingColorSpace:"), srgb);
    if (c) {
        double r = ((double (*)(id, SEL))objc_msgSend)(c, sel_registerName("redComponent"));
        double g = ((double (*)(id, SEL))objc_msgSend)(c, sel_registerName("greenComponent"));
        double b = ((double (*)(id, SEL))objc_msgSend)(c, sel_registerName("blueComponent"));
        cui_color out = { (uint8_t)(r * 255.0 + 0.5), (uint8_t)(g * 255.0 + 0.5),
                          (uint8_t)(b * 255.0 + 0.5), 255 };
        return out;
    }
    return dark ? cui_color{ 30, 30, 30, 255 } : cui_color{ 255, 255, 255, 255 };
}

/**
 * \brief Set NSWindow appearance and background when mode or dark mode changes.
 */
void mac_theme_sync(cui_ctx *ui, int mode) {
    static int last_mode = -2;
    static bool last_dark = false;
    static bool have_last = false;

    bool dark = cui_get_theme_mode(ui) == CUI_THEME_DARK;
    if (have_last && mode == last_mode && dark == last_dark) return;

    void *w = cui_app_native_window(NULL);
    if (!w) return;
    id window = (id)w;

    /* macOS names the app in the menu bar; the title bar shows traffic lights only. */
    ((void (*)(id, SEL, long))objc_msgSend)(window, sel_registerName("setTitleVisibility:"), 1L);

    if (mode != last_mode) {
        id appearance = (id)0;   /* nil: macOS picks light or dark itself */
        if (mode != 2) {
            Class app_cls = objc_getClass("NSAppearance");
            Class str_cls = objc_getClass("NSString");
            id name = ((id (*)(id, SEL, const char *))objc_msgSend)(
                (id)str_cls, sel_registerName("stringWithUTF8String:"),
                mode == 1 ? "NSAppearanceNameDarkAqua" : "NSAppearanceNameAqua");
            appearance = ((id (*)(id, SEL, id))objc_msgSend)(
                (id)app_cls, sel_registerName("appearanceNamed:"), name);
        }
        ((void (*)(id, SEL, id))objc_msgSend)(window, sel_registerName("setAppearance:"), appearance);
    }

    cui_color bg = mac_theme_window_bg(dark);
    Class col_cls = objc_getClass("NSColor");
    id color = ((id (*)(id, SEL, double, double, double, double))objc_msgSend)(
        (id)col_cls, sel_registerName("colorWithSRGBRed:green:blue:alpha:"),
        bg.r / 255.0, bg.g / 255.0, bg.b / 255.0, 1.0);
    ((void (*)(id, SEL, id))objc_msgSend)(window, sel_registerName("setBackgroundColor:"), color);

    last_mode = mode;
    last_dark = dark;
    have_last = true;
}
