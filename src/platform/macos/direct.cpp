/** \file direct.cpp
 * \brief Stream direct files through Foundation. Reject HTML, playlists and
 * incomplete ranges before telling the queue a file is ready to publish.
 */
#import <Foundation/Foundation.h>

#include "platform/direct.h"
#include <cstdio>
#include <cstring>

namespace {
/** \brief A response MIME type alone can also describe an error page. */
static const char *container(NSData *prefix, NSString *mime) {
    const auto *data = static_cast<const unsigned char *>(prefix.bytes);
    if (prefix.length < 12) return nullptr;
    if (!memcmp(data + 4, "ftyp", 4) &&
        ([mime isEqualToString:@"video/mp4"] || [mime isEqualToString:@"application/octet-stream"]))
        return "mp4";
    if (!memcmp(data, "\x1a\x45\xdf\xa3", 4) && [mime isEqualToString:@"video/webm"])
        return "webm";
    return nullptr;
}

static NSString *filename(NSURL *url, const resolved_media &media) {
    NSString *title = media.title[0] ? [NSString stringWithUTF8String:media.title] : url.lastPathComponent;
    if (!title.length) return @"Video";
    NSString *ext = title.pathExtension.lowercaseString;
    if ([ext isEqualToString:@"mp4"] || [ext isEqualToString:@"webm"]) title = title.stringByDeletingPathExtension;
    NSMutableCharacterSet *invalid = [[NSCharacterSet controlCharacterSet] mutableCopy];
    [invalid addCharactersInString:@"/\\:*?\"<>|"];
    title = [[title componentsSeparatedByCharactersInSet:invalid] componentsJoinedByString:@"_"];
    while ([title lengthOfBytesUsingEncoding:NSUTF8StringEncoding] > 220)
        title = [title substringToIndex:[title rangeOfComposedCharacterSequenceAtIndex:title.length - 1].location];
    return title.length ? title : @"Video";
}
} // namespace


/** \brief Serial delegate callbacks own the stream. The manager only polls,
 * pauses or closes it under the same lock. Never hold the lock while throttling. */
@interface SnagDirect : NSObject <NSURLSessionDataDelegate> {
@public
    direct_result result;
    FILE *file;
}
@property(nonatomic, copy) NSString *folder;
@property(nonatomic, copy) NSString *name;
@property(nonatomic, strong) NSMutableData *prefix;
@property(nonatomic, assign) double limit;
@property(nonatomic, assign) double started;
@property(nonatomic, assign) BOOL paused;
@property(nonatomic, assign) BOOL closed;
@property(nonatomic, assign) BOOL retryable;
@end

@implementation SnagDirect
- (void)URLSession:(NSURLSession *)session dataTask:(NSURLSessionDataTask *)task
        didReceiveResponse:(NSURLResponse *)response completionHandler:(void (^)(NSURLSessionResponseDisposition))reply {
    NSHTTPURLResponse *http = (NSHTTPURLResponse *)response;
    NSInteger status = http.statusCode;
    long long size = http.expectedContentLength;
    bool valid = status == 200;
    if (status == 206) {
        NSString *range = [http valueForHTTPHeaderField:@"Content-Range"];
        long long end = 0, total = 0;
        valid = range && sscanf(range.UTF8String, "bytes 0-%lld/%lld", &end, &total) == 2 &&
                end >= 0 && end < total && (!self.folder.length || end == total - 1);
        size = total;
    }
    @synchronized(self) {
        result.size = size;
        if (!valid) {
            result.state = direct_state::failed;
            result.error = "Unexpected HTTP response: " + std::to_string(status);
        }
    }
    reply(valid ? NSURLSessionResponseAllow : NSURLSessionResponseCancel);
}

- (BOOL)acceptPrefix:(NSURLSessionDataTask *)task {
    const char *ext = container(self.prefix, task.response.MIMEType);
    if (!ext) {
        result.state = direct_state::unsupported;
        return NO;
    }
    result.extension = ext;
    if (!self.folder.length) {
        result.state = direct_state::media;
        return NO;
    }
    NSString *leaf = [self.name stringByAppendingPathExtension:[NSString stringWithUTF8String:ext]];
    NSString *path = [self.folder stringByAppendingPathComponent:leaf];
    result.path = path.UTF8String;
    file = fopen(path.fileSystemRepresentation, "wb");
    if (file) return YES;
    result.state = direct_state::failed;
    result.error = "Could not open temporary file";
    return NO;
}

- (void)URLSession:(NSURLSession *)session dataTask:(NSURLSessionDataTask *)task didReceiveData:(NSData *)data {
    @synchronized(self) {
        if (self.closed || result.state != direct_state::pending) return;
        if (!file) {
            [self.prefix appendData:data];
            if (self.prefix.length < 12) return;
            if (![self acceptPrefix:task]) { [task cancel]; return; }
            data = self.prefix;
            self.prefix = nil;
        }
    }
    const unsigned char *bytes = static_cast<const unsigned char *>(data.bytes);
    NSUInteger offset = 0;
    while (offset < data.length) {
        @synchronized(self) {
            if (self.closed) return;
            double elapsed = NSProcessInfo.processInfo.systemUptime - self.started;
            if (!self.paused && (!self.limit || result.bytes <= elapsed * self.limit)) {
                size_t count = MIN(data.length - offset, 16384u);
                if (fwrite(bytes + offset, 1, count, file) != count) {
                    result.state = direct_state::failed;
                    result.error = "Could not write temporary file";
                    [task cancel];
                    return;
                }
                result.bytes += count;
                offset += count;
                continue;
            }
        }
        [NSThread sleepForTimeInterval:0.025];
    }
}

- (void)URLSession:(NSURLSession *)session task:(NSURLSessionTask *)task didCompleteWithError:(NSError *)error {
    @synchronized(self) {
        if (self.closed) return;
        bool written = file && fclose(file) == 0;
        file = nullptr;
        if (result.state != direct_state::pending) return;
        if (error || !written || (result.size >= 0 && result.bytes != result.size)) {
            result.state = direct_state::failed;
            result.error = error ? error.localizedDescription.UTF8String : "Incomplete media response";
            self.retryable = !result.bytes && (error.code == NSURLErrorTimedOut ||
                error.code == NSURLErrorNetworkConnectionLost || error.code == NSURLErrorCannotConnectToHost ||
                error.code == NSURLErrorSecureConnectionFailed);
        } else {
            result.state = direct_state::media;
        }
    }
}
@end


namespace {
class transfer final : public direct_transfer {
    SnagDirect *owner;
    NSURLSession *session;
    NSURLSessionDataTask *task;
    int retries = 1;

public:
    transfer(SnagDirect *delegate, NSURLRequest *request) : owner(delegate) {
        NSURLSessionConfiguration *config = NSURLSessionConfiguration.ephemeralSessionConfiguration;
        config.HTTPCookieStorage = nil;
        config.URLCredentialStorage = nil;
        config.URLCache = nil;
        config.timeoutIntervalForRequest = owner.folder.length ? 30 : 6;
        if (!owner.folder.length) config.timeoutIntervalForResource = 10;
        session = [NSURLSession sessionWithConfiguration:config delegate:owner delegateQueue:nil];
        task = [session dataTaskWithRequest:request];
        [task resume];
    }

    ~transfer() override {
        @autoreleasepool {
            @synchronized(owner) {
                owner.closed = YES;
                if (owner->file) fclose(owner->file);
                owner->file = nullptr;
            }
            [session invalidateAndCancel];
        }
    }

    direct_result poll() override {
        @autoreleasepool {
            @synchronized(owner) {
                if (owner.retryable && retries > 0 && !owner.paused) {
                    --retries;
                    owner.retryable = NO;
                    owner->result = {};
                    owner.prefix = [NSMutableData data];
                    owner.started = NSProcessInfo.processInfo.systemUptime;
                    task = [session dataTaskWithRequest:task.originalRequest];
                    [task resume];
                }
                return owner->result;
            }
        }
    }

    void pause(bool paused) override {
        @synchronized(owner) {
            if (owner.paused == paused) return;
            owner.paused = paused;
            if (paused) [task suspend];
            else [task resume];
        }
    }
};
} // namespace

std::unique_ptr<direct_transfer> direct_transfer::start(const char *page, const resolved_media &media,
                                                         const char *folder, double limit) {
    @autoreleasepool {
        const char *source = media.url[0] ? media.url : page;
        NSURL *url = [NSURL URLWithString:[NSString stringWithUTF8String:source]];
        if (!url.host.length || ![@[@"http", @"https"] containsObject:url.scheme.lowercaseString]) return {};
        NSMutableURLRequest *request = [NSMutableURLRequest requestWithURL:url];
        if (!*folder) [request setValue:@"bytes=0-1023" forHTTPHeaderField:@"Range"];
        [request setValue:@"identity" forHTTPHeaderField:@"Accept-Encoding"];
        if (media.referer[0]) [request setValue:[NSString stringWithUTF8String:media.referer] forHTTPHeaderField:@"Referer"];
        if (media.user_agent[0]) [request setValue:[NSString stringWithUTF8String:media.user_agent] forHTTPHeaderField:@"User-Agent"];
        SnagDirect *delegate = [SnagDirect new];
        delegate.folder = [NSString stringWithUTF8String:folder];
        delegate.name = filename(url, media);
        delegate.prefix = [NSMutableData data];
        delegate.limit = limit;
        delegate.started = NSProcessInfo.processInfo.systemUptime;
        return std::make_unique<transfer>(delegate, request);
    }
}
