/**
 * \file webview.cpp
 * \brief WKWebView page capture for HLS video pages.
 *
 * The window is intentionally visible: Cloudflare Turnstile needs a real
 * WebKit session and a human. Once the page sets window.hlsUrl, or its HTML
 * contains the inline assignment, the window closes and the URL is returned.
 */
#include "platform/platform.h"

#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>

#include <cstdio>
#include <cstring>

/**
 * \brief Trim ASCII whitespace from an NSString, returning nil when empty.
 */
static NSString *trimmed_string(NSString *s) {
    if (!s) return nil;
    NSString *t = [s stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    return t.length ? t : nil;
}

/**
 * \brief Owns the capture window, WebView, timer and modal loop state.
 */
@interface SnagCaptureDelegate : NSObject <NSWindowDelegate, WKNavigationDelegate>
@property (nonatomic, strong) NSWindow *window;
@property (nonatomic, strong) WKWebView *webView;
@property (nonatomic, strong) NSTimer *timer;
@property (nonatomic, copy) NSString *resultURL;
@property (nonatomic, copy) NSString *resultReferer;
@property (nonatomic, copy) NSString *resultUA;
@property (nonatomic, copy) NSString *resultTitle;
@property (nonatomic, assign) BOOL finished;
@property (nonatomic, assign) BOOL checking;
- (void)runWithURL:(NSURL *)url;
- (void)check;
- (void)finishWithPayload:(NSString *)payload;
- (void)cancel;
@end

@implementation SnagCaptureDelegate

/**
 * \brief Build and show the visible capture window, then run its modal loop.
 */
- (void)runWithURL:(NSURL *)url {
    NSRect frame = NSMakeRect(0, 0, 960, 720);
    NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                              NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
    self.window = [[NSWindow alloc] initWithContentRect:frame styleMask:style
                                               backing:NSBackingStoreBuffered defer:NO];
    self.window.title = @"Complete page check — Snag";
    self.window.releasedWhenClosed = NO;
    self.window.delegate = self;
    self.window.contentMinSize = NSMakeSize(640, 480);
    [self.window center];

    WKWebViewConfiguration *cfg = [[WKWebViewConfiguration alloc] init];
    cfg.websiteDataStore = [WKWebsiteDataStore defaultDataStore];
    self.webView = [[WKWebView alloc] initWithFrame:self.window.contentView.bounds configuration:cfg];
    self.webView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    self.webView.navigationDelegate = self;
    [self.window.contentView addSubview:self.webView];

    [self.webView loadRequest:[NSURLRequest requestWithURL:url]];
    self.timer = [NSTimer timerWithTimeInterval:0.5 target:self selector:@selector(check)
                                       userInfo:nil repeats:YES];
    [[NSRunLoop mainRunLoop] addTimer:self.timer forMode:NSModalPanelRunLoopMode];
    [[NSRunLoop mainRunLoop] addTimer:self.timer forMode:NSDefaultRunLoopMode];

    [NSApp activateIgnoringOtherApps:YES];
    [self.window makeKeyAndOrderFront:nil];
    [NSApp runModalForWindow:self.window];
    [self.timer invalidate];
    self.timer = nil;
    [self.window orderOut:nil];
    [self.window close];
    self.window.delegate = nil;
    self.webView.navigationDelegate = nil;
    self.window = nil;
    self.webView = nil;
    [NSApp activateIgnoringOtherApps:YES];
    for (NSWindow *w in NSApp.windows) {
        if (w.isVisible) { [w makeKeyAndOrderFront:nil]; break; }
    }
}

/**
 * \brief Close gesture: stop the modal loop and report cancellation.
 */
- (BOOL)windowShouldClose:(NSWindow *)sender {
    (void)sender;
    [self cancel];
    return NO;
}

/**
 * \brief Poll the page for window.hlsUrl or the inline hlsUrl assignment.
 */
- (void)check {
    if (self.finished || self.checking || !self.webView) return;
    self.checking = YES;
    static NSString *const js =
        @"(function(){"
        "var u='';try{u=String(window.hlsUrl||'');}catch(e){}"
        "if(!u){var h=document.documentElement?document.documentElement.outerHTML:'';"
        "var m=h.match(/hlsUrl\\s*=\\s*['\\\"]([^'\\\"]+)['\\\"]/);if(m)u=m[1];}"
        "u=u.trim();if(!u||!/^https?:\\/\\//i.test(u))return '';"
        "var o={url:u,page:location.href||'',ua:navigator.userAgent||'',title:document.title||''};"
        "return JSON.stringify(o);"
        "})()";
    __weak SnagCaptureDelegate *weakSelf = self;
    [self.webView evaluateJavaScript:js completionHandler:^(id value, NSError *error) {
        SnagCaptureDelegate *strongSelf = weakSelf;
        if (!strongSelf) return;
        strongSelf.checking = NO;
        if (error || ![value isKindOfClass:[NSString class]]) return;
        NSString *payload = (NSString *)value;
        if (payload.length) [strongSelf finishWithPayload:payload];
    }];
}

/**
 * \brief Decode the JSON payload, store its fields, and end the modal loop.
 */
- (void)finishWithPayload:(NSString *)payload {
    if (self.finished) return;
    NSData *data = [payload dataUsingEncoding:NSUTF8StringEncoding];
    NSDictionary *obj = data ? [NSJSONSerialization JSONObjectWithData:data options:0 error:nil] : nil;
    if (![obj isKindOfClass:[NSDictionary class]]) return;
    NSString *url = trimmed_string(obj[@"url"]);
    if (!url.length) return;
    self.resultURL = url;
    self.resultReferer = trimmed_string(obj[@"page"]);
    self.resultUA = trimmed_string(obj[@"ua"]);
    self.resultTitle = trimmed_string(obj[@"title"]);
    self.finished = YES;
    [NSApp stopModal];
}

/**
 * \brief Mark the capture cancelled and end the modal loop.
 */
- (void)cancel {
    if (self.finished) return;
    self.finished = YES;
    self.resultURL = nil;
    [NSApp stopModal];
}

/**
 * \brief Load failed: keep the window open so the user can see the error or check.
 */
- (void)webView:(WKWebView *)webView didFailProvisionalNavigation:(WKNavigation *)navigation
     withError:(NSError *)error {
    (void)webView; (void)navigation; (void)error;
}

@end

/**
 * \brief macOS implements page capture with WKWebView.
 */
bool platform_capture_supported(void) {
    return true;
}

/**
 * \brief Open the page in a modal WKWebView and capture its m3u8 URL.
 */
bool platform_capture_m3u8(const char *page_url, platform_capture_result *out) {
    if (!page_url || !*page_url || !out) return false;
    std::memset(out, 0, sizeof *out);
    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        if (app.activationPolicy != NSApplicationActivationPolicyRegular)
            [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        NSString *s = [NSString stringWithUTF8String:page_url];
        NSURL *url = s ? [NSURL URLWithString:s] : nil;
        if (!url || !url.scheme || !url.host) return false;
        SnagCaptureDelegate *d = [[SnagCaptureDelegate alloc] init];
        [d runWithURL:url];
        if (!d.resultURL) return false;
        std::snprintf(out->url, sizeof out->url, "%s", d.resultURL.UTF8String);
        std::snprintf(out->referer, sizeof out->referer, "%s",
                      d.resultReferer ? d.resultReferer.UTF8String : "");
        std::snprintf(out->user_agent, sizeof out->user_agent, "%s",
                      d.resultUA ? d.resultUA.UTF8String : "");
        std::snprintf(out->title, sizeof out->title, "%s",
                      d.resultTitle ? d.resultTitle.UTF8String : "");
        return out->url[0] != '\0';
    }
}
