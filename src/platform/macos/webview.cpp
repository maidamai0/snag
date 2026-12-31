/**
 * \file webview.cpp
 * \brief Interactive media picker. WebKit owns login, the window owns the
 * candidate history, and only the confirmed row goes to the download manager.
 */
#include "platform/platform.h"
#include "resolve.h"
#include "media_scan.h"

#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>

#include <cstdio>
#include <cstring>

namespace {
constexpr CGFloat sidebar_width = 320;
constexpr CGFloat panel_padding = 16;
constexpr CGFloat control_gap = 8;
constexpr CGFloat row_height = 64;

/** \brief Reject non-web resources, including blob URLs local to WebKit. */
static NSURL *web_url(NSString *text) {
    if (![text isKindOfClass:NSString.class]) return nil;
    NSURL *url = [NSURL URLWithString:text];
    if (!url.host.length || !([url.scheme isEqualToString:@"https"] ||
                              [url.scheme isEqualToString:@"http"])) return nil;
    return url;
}

/** \brief Avoid displaying signed query parameters in the list. */
static NSString *description_for_video(NSDictionary *item) {
    NSURL *url = web_url(item[@"url"]);
    NSString *format = url.pathExtension.uppercaseString;
    if ([format isEqualToString:@"M3U8"]) format = @"HLS";
    if (!format.length || format.length > 6) format = @"Video";
    NSMutableArray *parts = [NSMutableArray arrayWithObject:format];
    if (item[@"seconds"]) {
        NSInteger seconds = [item[@"seconds"] integerValue];
        [parts addObject:[NSString stringWithFormat:@"%02ld:%02ld", seconds / 60, seconds % 60]];
    }
    if (item[@"resolution"]) [parts addObject:item[@"resolution"]];
    if (item[@"bytes"]) {
        [parts addObject:[NSByteCountFormatter stringFromByteCount:[item[@"bytes"] longLongValue]
                                                       countStyle:NSByteCountFormatterCountStyleFile]];
    }
    if ([item[@"playing"] boolValue]) [parts insertObject:@"Playing" atIndex:0];
    NSString *name = url.lastPathComponent ?: @"";
    return [NSString stringWithFormat:@"%@\n%@/%@", [parts componentsJoinedByString:@" · "], url.host, name];
}

/**
 * \brief Let AppKit route editing commands to the focused WebKit field.
 * Install only during capture so the main CUI window keeps its shortcuts.
 */
static NSMenuItem *install_edit_menu(void) {
    NSMenu *edit = [[NSMenu alloc] initWithTitle:@"Edit"];
    [edit addItemWithTitle:@"Undo" action:@selector(undo:) keyEquivalent:@"z"];
    NSMenuItem *redo = [edit addItemWithTitle:@"Redo" action:@selector(redo:) keyEquivalent:@"z"];
    redo.keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagShift;
    [edit addItem:[NSMenuItem separatorItem]];
    [edit addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
    [edit addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
    [edit addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
    [edit addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];

    NSMenu *bar = NSApp.mainMenu;
    NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:edit.title action:nil keyEquivalent:@""];
    item.submenu = edit;
    [bar insertItem:item atIndex:MIN(1, bar.numberOfItems)];
    return item;
}
} // namespace


/** \brief Rows are append-only so playback changes never move the selection. */
@interface SnagCaptureDelegate : NSObject <NSWindowDelegate, NSTableViewDataSource, NSTableViewDelegate>
@property (nonatomic, strong) NSWindow *window;
@property (nonatomic, strong) WKWebView *webView;
@property (nonatomic, strong) NSTableView *table;
@property (nonatomic, strong) NSTextField *heading;
@property (nonatomic, strong) NSTextField *hint;
@property (nonatomic, strong) NSButton *urlButton;
@property (nonatomic, strong) NSButton *downloadButton;
@property (nonatomic, strong) NSMutableArray<NSString *> *urls;
@property (nonatomic, strong) NSMutableDictionary<NSString *, NSDictionary *> *videos;
@property (nonatomic, copy) NSDictionary *result;
@property (nonatomic, assign) BOOL checking;
@property (nonatomic, assign) capture_action action;
- (void)runWithURL:(NSURL *)url;
@end

@implementation SnagCaptureDelegate

/** \brief Use native controls for keyboard navigation, selection and both appearances. */
- (NSScrollView *)videoList {
    self.table = [[NSTableView alloc] init];
    self.table.headerView = nil;
    self.table.rowHeight = row_height;
    self.table.allowsMultipleSelection = NO;
    self.table.allowsEmptySelection = YES;
    self.table.dataSource = self;
    self.table.delegate = self;
    NSTableColumn *column = [[NSTableColumn alloc] initWithIdentifier:@"video"];
    column.width = sidebar_width - 2 * panel_padding;
    column.resizingMask = NSTableColumnAutoresizingMask;
    [self.table addTableColumn:column];
    NSScrollView *scroll = [[NSScrollView alloc] init];
    scroll.hasVerticalScroller = YES;
    scroll.documentView = self.table;
    return scroll;
}

- (NSStackView *)sidebar {
    self.heading = [NSTextField labelWithString:@"Detected videos (0)"];
    self.heading.font = [NSFont preferredFontForTextStyle:NSFontTextStyleHeadline options:@{}];
    self.hint = [NSTextField wrappingLabelWithString:@"Play a video to find available streams."];
    self.hint.textColor = NSColor.secondaryLabelColor;
    self.urlButton = [NSButton buttonWithTitle:@"Copy URL" target:self action:@selector(copyURL:)];
    NSString *title = self.action == capture_action::select ? @"Use selected video" : @"Download selected";
    self.downloadButton = [NSButton buttonWithTitle:title target:self action:@selector(download:)];
    self.urlButton.enabled = NO;
    self.downloadButton.enabled = NO;
    NSStackView *actions = [NSStackView stackViewWithViews:@[self.urlButton, self.downloadButton]];
    actions.spacing = control_gap;
    NSScrollView *list = [self videoList];
    NSStackView *panel = [NSStackView stackViewWithViews:@[self.heading, list, self.hint, actions]];
    panel.orientation = NSUserInterfaceLayoutOrientationVertical;
    panel.alignment = NSLayoutAttributeLeading;
    panel.spacing = panel_padding;
    panel.edgeInsets = NSEdgeInsetsMake(panel_padding, panel_padding, panel_padding, panel_padding);
    panel.translatesAutoresizingMaskIntoConstraints = NO;
    [panel.widthAnchor constraintEqualToConstant:sidebar_width].active = YES;
    [list.widthAnchor constraintEqualToAnchor:panel.widthAnchor constant:-2 * panel_padding].active = YES;
    [self.hint.widthAnchor constraintEqualToAnchor:list.widthAnchor].active = YES;
    return panel;
}

- (void)buildWindow {
    self.urls = [NSMutableArray array];
    self.videos = [NSMutableDictionary dictionary];
    NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable;
    self.window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 1200, 720)
                                             styleMask:style backing:NSBackingStoreBuffered defer:NO];
    self.window.title = @"Choose a video — Snag";
    self.window.releasedWhenClosed = NO;
    self.window.delegate = self;
    self.window.contentMinSize = NSMakeSize(800, 480);
    [self.window center];
    WKWebViewConfiguration *cfg = [[WKWebViewConfiguration alloc] init];
    cfg.websiteDataStore = [WKWebsiteDataStore defaultDataStore];
    self.webView = [[WKWebView alloc] initWithFrame:NSZeroRect configuration:cfg];
    self.webView.translatesAutoresizingMaskIntoConstraints = NO;
    NSView *root = self.window.contentView;
    NSView *panel = [self sidebar];
    [root addSubview:self.webView];
    [root addSubview:panel];
    [NSLayoutConstraint activateConstraints:@[
        [self.webView.leadingAnchor constraintEqualToAnchor:root.leadingAnchor],
        [self.webView.topAnchor constraintEqualToAnchor:root.topAnchor],
        [self.webView.bottomAnchor constraintEqualToAnchor:root.bottomAnchor],
        [self.webView.trailingAnchor constraintEqualToAnchor:panel.leadingAnchor],
        [panel.topAnchor constraintEqualToAnchor:root.topAnchor],
        [panel.bottomAnchor constraintEqualToAnchor:root.bottomAnchor],
        [panel.trailingAnchor constraintEqualToAnchor:root.trailingAnchor]
    ]];
}

- (void)runWithURL:(NSURL *)url {
    [self buildWindow];
    [self.webView loadRequest:[NSURLRequest requestWithURL:url]];
    NSTimer *timer = [NSTimer timerWithTimeInterval:0.5 target:self selector:@selector(check:)
                                           userInfo:nil repeats:YES];
    [[NSRunLoop mainRunLoop] addTimer:timer forMode:NSModalPanelRunLoopMode];
    [NSApp activateIgnoringOtherApps:YES];
    NSMenuItem *edit = install_edit_menu();
    [self.window makeKeyAndOrderFront:nil];
    [self.window makeFirstResponder:self.webView];
    [NSApp runModalForWindow:self.window];
    [edit.menu removeItem:edit];
    [timer invalidate];
    self.window.delegate = nil;
    [self.window close];
    self.window = nil;
    self.webView = nil;
    for (NSWindow *w in NSApp.windows) {
        if (w.isVisible) { [w makeKeyAndOrderFront:nil]; break; }
    }
}

- (BOOL)windowShouldClose:(NSWindow *)sender {
    [NSApp stopModal];
    return NO;
}


/** \brief Keep metadata with the originating page, even after navigating away. */
- (void)mergeSnapshot:(NSDictionary *)snapshot {
    if (![snapshot[@"videos"] isKindOfClass:NSArray.class]) return;
    NSMutableSet *playing = [NSMutableSet set];
    BOOL changed = NO;
    for (NSDictionary *item in snapshot[@"videos"]) {
        if (![item isKindOfClass:NSDictionary.class]) continue;
        NSString *url = item[@"url"];
        if (!web_url(url)) continue;
        NSDictionary *old = self.videos[url];
        if (!old) [self.urls addObject:url];
        NSMutableDictionary *video = old ? [old mutableCopy] : [NSMutableDictionary dictionary];
        [video addEntriesFromDictionary:item];
        if (!old || [item[@"playing"] boolValue]) {
            for (NSString *key in @[@"page", @"title", @"ua"])
                if ([snapshot[key] isKindOfClass:NSString.class]) video[key] = snapshot[key];
        }
        if ([video[@"playing"] boolValue]) [playing addObject:url];
        if (![video isEqual:old]) {
            self.videos[url] = video;
            changed = YES;
        }
    }
    for (NSString *url in self.urls) {
        if (![self.videos[url][@"playing"] boolValue] || [playing containsObject:url]) continue;
        NSMutableDictionary *video = [self.videos[url] mutableCopy];
        video[@"playing"] = @NO;
        self.videos[url] = video;
        changed = YES;
    }
    if (!changed) return;
    self.heading.stringValue = [NSString stringWithFormat:@"Detected videos (%lu)", self.urls.count];
    NSIndexSet *selection = self.table.selectedRowIndexes;
    [self.table reloadData];
    if (selection.count) [self.table selectRowIndexes:selection byExtendingSelection:NO];
    [self updateActions];
}

- (void)check:(NSTimer *)timer {
    if (self.checking) return;
    self.checking = YES;
    __weak SnagCaptureDelegate *weakSelf = self;
    [self.webView evaluateJavaScript:[NSString stringWithUTF8String:media_scan]
                  completionHandler:^(id value, NSError *error) {
        SnagCaptureDelegate *owner = weakSelf;
        owner.checking = NO;
        if (!error && [value isKindOfClass:NSDictionary.class]) [owner mergeSnapshot:value];
    }];
}

- (NSInteger)numberOfRowsInTableView:(NSTableView *)tableView {
    return self.urls.count;
}

- (NSView *)tableView:(NSTableView *)table viewForTableColumn:(NSTableColumn *)column row:(NSInteger)row {
    NSTableCellView *cell = [table makeViewWithIdentifier:column.identifier owner:self];
    if (!cell) {
        cell = [[NSTableCellView alloc] init];
        cell.identifier = column.identifier;
        NSTextField *label = [NSTextField labelWithString:@""];
        label.translatesAutoresizingMaskIntoConstraints = NO;
        label.maximumNumberOfLines = 2;
        label.cell.usesSingleLineMode = NO;
        label.lineBreakMode = NSLineBreakByTruncatingMiddle;
        [cell addSubview:label];
        cell.textField = label;
        [NSLayoutConstraint activateConstraints:@[
            [label.leadingAnchor constraintEqualToAnchor:cell.leadingAnchor constant:control_gap],
            [label.trailingAnchor constraintEqualToAnchor:cell.trailingAnchor constant:-control_gap],
            [label.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor]
        ]];
    }
    NSString *url = self.urls[row];
    cell.textField.stringValue = description_for_video(self.videos[url]);
    cell.toolTip = url;
    return cell;
}

- (void)tableViewSelectionDidChange:(NSNotification *)notification {
    [self updateActions];
}

- (NSDictionary *)selectedVideo {
    NSInteger row = self.table.selectedRow;
    return row >= 0 && row < (NSInteger)self.urls.count ? self.videos[self.urls[row]] : nil;
}

- (void)updateActions {
    NSString *url = [self selectedVideo][@"url"];
    self.urlButton.enabled = url != nil;
    self.downloadButton.enabled = url && strlen(url.UTF8String) < sizeof(resolved_media::url);
    if (!url) self.hint.stringValue = @"Select a video. The list updates during playback.";
    else if (!self.downloadButton.enabled) self.hint.stringValue = @"Link too long for Snag. Copy the URL instead.";
    else self.hint.stringValue = web_url(url).host;
}

- (void)copyURL:(id)sender {
    NSString *url = [self selectedVideo][@"url"];
    if (!url) return;
    [NSPasteboard.generalPasteboard clearContents];
    [NSPasteboard.generalPasteboard setString:url forType:NSPasteboardTypeString];
    self.hint.stringValue = @"URL copied";
}

- (void)download:(id)sender {
    if (!self.downloadButton.enabled) return;
    self.result = [self selectedVideo];
    if (self.result) [NSApp stopModal];
}

@end


bool platform_capture_supported(void) {
    return true;
}

bool platform_capture_media(const char *page_url, resolved_media *out, capture_action action) {
    if (!page_url || !out) return false;
    *out = {};
    @autoreleasepool {
        NSURL *url = web_url([NSString stringWithUTF8String:page_url]);
        if (!url) return false;
        NSApplication *app = [NSApplication sharedApplication];
        if (app.activationPolicy != NSApplicationActivationPolicyRegular)
            [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        SnagCaptureDelegate *picker = [[SnagCaptureDelegate alloc] init];
        picker.action = action;
        [picker runWithURL:url];
        NSDictionary<NSString *, NSString *> *result = picker.result;
        if (!result) return false;
        std::snprintf(out->url, sizeof out->url, "%s", result[@"url"].UTF8String);
        std::snprintf(out->referer, sizeof out->referer, "%s", result[@"page"].UTF8String ?: "");
        std::snprintf(out->user_agent, sizeof out->user_agent, "%s", result[@"ua"].UTF8String ?: "");
        std::snprintf(out->title, sizeof out->title, "%s", result[@"title"].UTF8String ?: "");
        return true;
    }
}
