/**
 * \file mac_theme.cpp
 * \brief Native macOS window chrome: full-size content view, unified title bar
 *        with sidebar toggle button, and appearance/background sync.
 */
#include "platform/mac_theme.h"

#include <atomic>
#include <cui/cui_app.h>
#include <stdint.h>

#import <AppKit/AppKit.h>

static std::atomic<bool> g_sidebar_toggle_pending{ false };
static cui_rect g_controls_rect{ 0, 0, 0, 0 };
static bool g_forwarding_drag = false;
static id g_event_monitor = nil;

static bool point_in_controls(NSPoint p) {
    return g_controls_rect.w > 0 && g_controls_rect.h > 0 &&
           p.x >= g_controls_rect.x && p.x <= g_controls_rect.x + g_controls_rect.w &&
           p.y >= g_controls_rect.y && p.y <= g_controls_rect.y + g_controls_rect.h;
}

static void install_titlebar_event_monitor(NSWindow *window) {
    if (g_event_monitor) return;
    __weak NSWindow *weak_win = window;
    NSEventMask mask = NSEventMaskLeftMouseDown | NSEventMaskLeftMouseUp |
                       NSEventMaskLeftMouseDragged | NSEventMaskMouseMoved;
    g_event_monitor = [NSEvent addLocalMonitorForEventsMatchingMask:mask
                                                            handler:^NSEvent *(NSEvent *event) {
        NSWindow *w = weak_win;
        if (!w || event.window != w) return event;
        NSView *cv = w.contentView;
        if (!cv) return event;
        NSPoint p = [cv convertPoint:event.locationInWindow fromView:nil];

        switch (event.type) {
        case NSEventTypeLeftMouseDown:
            if (point_in_controls(p)) {
                g_forwarding_drag = true;
                if (w.firstResponder != cv) [w makeFirstResponder:cv];
                [cv mouseDown:event];
                return nil;
            }
            break;
        case NSEventTypeLeftMouseDragged:
            if (g_forwarding_drag) {
                [cv mouseDragged:event];
                return nil;
            }
            break;
        case NSEventTypeLeftMouseUp:
            if (g_forwarding_drag) {
                g_forwarding_drag = false;
                [cv mouseUp:event];
                return nil;
            }
            break;
        case NSEventTypeMouseMoved:
            if (point_in_controls(p)) [cv mouseMoved:event];
            break;
        default:
            break;
        }
        return event;
    }];
}

static NSString *const kToggleSidebarItemId = @"SnagToggleSidebar";

@interface SnagToolbarDelegate : NSObject <NSToolbarDelegate>
@end

@implementation SnagToolbarDelegate

- (NSArray<NSToolbarItemIdentifier> *)toolbarDefaultItemIdentifiers:(NSToolbar *)toolbar {
    (void)toolbar;
    return @[ kToggleSidebarItemId ];
}

- (NSArray<NSToolbarItemIdentifier> *)toolbarAllowedItemIdentifiers:(NSToolbar *)toolbar {
    (void)toolbar;
    return @[ kToggleSidebarItemId ];
}

- (NSToolbarItem *)toolbar:(NSToolbar *)toolbar
     itemForItemIdentifier:(NSToolbarItemIdentifier)itemIdentifier
 willBeInsertedIntoToolbar:(BOOL)flag {
    (void)toolbar;
    (void)flag;
    if (![itemIdentifier isEqualToString:kToggleSidebarItemId]) return nil;

    NSToolbarItem *item = [[NSToolbarItem alloc] initWithItemIdentifier:itemIdentifier];
    item.label = @"Sidebar";
    item.toolTip = @"Toggle Sidebar (⌘\\)";
    if (@available(macOS 11.0, *)) {
        item.image = [NSImage imageWithSystemSymbolName:@"sidebar.left"
                               accessibilityDescription:@"Toggle Sidebar"];
    }
    item.bordered = YES;
    item.target = self;
    item.action = @selector(toggleSidebar:);
    return item;
}

- (void)toggleSidebar:(id)sender {
    (void)sender;
    g_sidebar_toggle_pending.store(true, std::memory_order_release);
    cui_app_wake(NULL);
}

@end

static SnagToolbarDelegate *g_toolbar_delegate = nil;

/**
 * \brief Configure the window for a modern full-size content view once.
 *
 * Keeps the native traffic lights and drag region while letting CUI paint the
 * entire window surface from y = 0. Attaches a unified toolbar with a native
 * sidebar toggle button so the traffic lights sit in the standard 52 pt band.
 */
static void configure_window_chrome(NSWindow *window) {
    if (window.styleMask & NSWindowStyleMaskFullSizeContentView) return;

    window.styleMask |= NSWindowStyleMaskFullSizeContentView;
    window.titlebarAppearsTransparent = YES;
    window.titleVisibility = NSWindowTitleHidden;
    if (@available(macOS 11.0, *)) {
        window.titlebarSeparatorStyle = NSTitlebarSeparatorStyleNone;
        if (!window.toolbar) {
            g_toolbar_delegate = [[SnagToolbarDelegate alloc] init];
            NSToolbar *tb = [[NSToolbar alloc] initWithIdentifier:@"SnagToolbar"];
            tb.delegate = g_toolbar_delegate;
            tb.showsBaselineSeparator = NO;
            tb.allowsUserCustomization = NO;
            tb.autosavesConfiguration = NO;
            tb.displayMode = NSToolbarDisplayModeIconOnly;
            window.toolbar = tb;
            window.toolbarStyle = NSWindowToolbarStyleUnified;
        }
    }
    install_titlebar_event_monitor(window);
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
 * \brief Height of the transparent native title bar band in logical points.
 */
float mac_theme_titlebar_height() {
    void *w = cui_app_native_window(NULL);
    if (!w) return 0.0f;
    @autoreleasepool {
        NSWindow *window = (__bridge NSWindow *)w;
        CGFloat h = window.frame.size.height - window.contentLayoutRect.size.height;
        return h > 0.0 ? (float)h : 0.0f;
    }
}

/**
 * \brief Consume a pending click on the native toolbar sidebar toggle button.
 */
bool mac_theme_consume_sidebar_toggle() {
    return g_sidebar_toggle_pending.exchange(false, std::memory_order_acq_rel);
}

/**
 * \brief Update the clickable CUI controls rect inside the title bar band.
 */
void mac_theme_set_titlebar_controls_rect(cui_rect r) {
    g_controls_rect = r;
}
