/**
 * \file mac_theme.cpp
 * \brief Native macOS window chrome: custom full-window content area.
 *
 * The app draws the whole window content while keeping the native traffic
 * lights. The title bar is transparent and its title is hidden; the window
 * keeps its border, shadow and resize edges.
 */
#include "platform/mac_theme.h"

#include <cui/cui_app.h>
#include <stdint.h>

#import <AppKit/AppKit.h>

/**
 * \brief Move the native traffic lights inside the floating sidebar band.
 */
static void position_traffic_lights(NSWindow *window) {
    NSButton *close = [window standardWindowButton:NSWindowCloseButton];
    NSButton *min = [window standardWindowButton:NSWindowMiniaturizeButton];
    NSButton *zoom = [window standardWindowButton:NSWindowZoomButton];
    if (!close || !min || !zoom) return;
    NSView *parent = close.superview;
    if (!parent) return;
    NSButton *buttons[3] = { close, min, zoom };
    const CGFloat x0 = 16.0;
    const CGFloat top = 16.0;
    for (int i = 0; i < 3; i++) {
        NSButton *b = buttons[i];
        NSSize size = b.frame.size;
        CGFloat y = parent.isFlipped ? top : parent.bounds.size.height - top - size.height;
        [b setFrameOrigin:NSMakePoint(x0 + i * 20.0, y)];
    }
}

/**
 * \brief Re-place the traffic lights when the window resizes or leaves fullscreen.
 */
static void observe_traffic_lights(NSWindow *window) {
    static bool installed = false;
    if (installed) return;
    installed = true;
    __weak NSWindow *weak_win = window;
    NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
    void (^handler)(NSNotification *) = ^(NSNotification *note) {
        (void)note;
        NSWindow *w = weak_win;
        if (w) position_traffic_lights(w);
    };
    [nc addObserverForName:NSWindowDidResizeNotification object:window
                    queue:[NSOperationQueue mainQueue] usingBlock:handler];
    [nc addObserverForName:NSWindowDidExitFullScreenNotification object:window
                    queue:[NSOperationQueue mainQueue] usingBlock:handler];
    [nc addObserverForName:NSWindowDidBecomeKeyNotification object:window
                    queue:[NSOperationQueue mainQueue] usingBlock:handler];
}

/**
 * \brief Configure the window as a full-size custom-drawn content view once.
 */
static void configure_window_chrome(NSWindow *window) {
    window.styleMask |= NSWindowStyleMaskFullSizeContentView;
    window.titlebarAppearsTransparent = YES;
    window.titleVisibility = NSWindowTitleHidden;
    if (@available(macOS 11.0, *)) {
        window.titlebarSeparatorStyle = NSTitlebarSeparatorStyleNone;
        if (window.toolbar) window.toolbar = nil;
    }
    position_traffic_lights(window);
    observe_traffic_lights(window);
}

/**
 * \brief Resolve NSColor.windowBackgroundColor in the given system appearance.
 */
cui_color mac_theme_window_bg(bool dark) {
    @autoreleasepool {
        NSAppearanceName name = dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua;
        NSAppearance *appearance = [NSAppearance appearanceNamed:name];
        __block cui_color out = dark ? cui_color{ 30, 30, 30, 255 }
                                     : cui_color{ 255, 255, 255, 255 };
        if (@available(macOS 11.0, *)) {
            [appearance performAsCurrentDrawingAppearance:^{
                NSColor *c = [NSColor.windowBackgroundColor
                    colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
                if (c) {
                    out = { (uint8_t)(c.redComponent * 255.0 + 0.5),
                            (uint8_t)(c.greenComponent * 255.0 + 0.5),
                            (uint8_t)(c.blueComponent * 255.0 + 0.5), 255 };
                }
            }];
        }
        return out;
    }
}

/**
 * \brief Set NSWindow chrome, appearance and background when mode or dark mode changes.
 */
void mac_theme_sync(cui_ctx *ui, int mode) {
    static int last_mode = -2;
    static bool last_dark = false;
    static bool have_last = false;

    bool dark = cui_get_theme_mode(ui) == CUI_THEME_DARK;
    if (have_last && mode == last_mode && dark == last_dark) return;

    void *w = cui_app_native_window(NULL);
    if (!w) return;

    @autoreleasepool {
        NSWindow *window = (__bridge NSWindow *)w;
        configure_window_chrome(window);

        if (mode != last_mode) {
            NSAppearance *appearance = nil;
            if (mode != 2) {
                NSAppearanceName name = mode == 1 ? NSAppearanceNameDarkAqua
                                                  : NSAppearanceNameAqua;
                appearance = [NSAppearance appearanceNamed:name];
            }
            window.appearance = appearance;
        }

        cui_color bg = mac_theme_window_bg(dark);
        window.backgroundColor = [NSColor colorWithSRGBRed:bg.r / 255.0
                                                     green:bg.g / 255.0
                                                      blue:bg.b / 255.0
                                                     alpha:1.0];
    }

    last_mode = mode;
    last_dark = dark;
    have_last = true;
}

/**
 * \brief No native title bar band: the app draws the whole window.
 */
float mac_theme_titlebar_height() { return 0.0f; }

/**
 * \brief No native toolbar sidebar button; the sidebar is custom drawn.
 */
bool mac_theme_consume_sidebar_toggle() { return false; }

/**
 * \brief No native title bar controls rect to forward.
 */
void mac_theme_set_titlebar_controls_rect(cui_rect r) { (void)r; }

/**
 * \brief Start a native window drag from the current mouse event.
 */
void mac_theme_begin_window_drag(void) {
    void *w = cui_app_native_window(NULL);
    if (!w) return;
    @autoreleasepool {
        NSWindow *window = (__bridge NSWindow *)w;
        NSEvent *event = [NSApp currentEvent];
        if (event) [window performWindowDragWithEvent:event];
    }
}
