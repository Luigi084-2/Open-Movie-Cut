// SPDX-License-Identifier: GPL-3.0-or-later
#include "MacCapture.h"
#include <QCoreApplication>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <vector>
#import <AVFoundation/AVFoundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreMedia/CoreMedia.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>

static QString say(const char *s) { return QCoreApplication::translate("Feed", s); }

namespace {
// What the system calls. Emptied before the owner goes away.
struct Receiver {
    std::mutex m;
    omc::MacCapture::Picture picture;
    omc::MacCapture::Sound sound;
    bool cropped = false;                     // a window that shrank leaves empty borders
    std::atomic<bool> running{false};
    QString error;
    std::vector<float> stereo;

    void failed(NSError *e)
    {
        std::lock_guard l(m);
        if (e) error = QString::fromNSString(e.localizedDescription);
        running = false;
    }
    void frame(CVImageBufferRef b, CGRect part)
    {
        if (!b || CVPixelBufferLockBaseAddress(b, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) return;
        const int w = int(CVPixelBufferGetWidth(b)), h = int(CVPixelBufferGetHeight(b)), stride = int(CVPixelBufferGetBytesPerRow(b));
        const auto *p = static_cast<const uint8_t *>(CVPixelBufferGetBaseAddress(b));
        int x0 = 0, y0 = 0, x1 = w, y1 = h;
        if (cropped && !CGRectIsEmpty(part)) {
            x0 = std::clamp(int(std::lround(part.origin.x)), 0, w - 1); y0 = std::clamp(int(std::lround(part.origin.y)), 0, h - 1);
            x1 = std::clamp(int(std::lround(part.origin.x + part.size.width)), x0 + 1, w); y1 = std::clamp(int(std::lround(part.origin.y + part.size.height)), y0 + 1, h);
        }
        if (p) {
            std::lock_guard l(m);
            if (picture) picture(p + size_t(y0) * size_t(stride) + size_t(x0) * 4, x1 - x0, y1 - y0, stride);
        }
        CVPixelBufferUnlockBaseAddress(b, kCVPixelBufferLock_ReadOnly);
    }
    void samples(CMSampleBufferRef s)
    {
        const auto *f = CMAudioFormatDescriptionGetStreamBasicDescription(CMSampleBufferGetFormatDescription(s));
        const int n = int(CMSampleBufferGetNumSamples(s));
        if (!f || n <= 0 || f->mBitsPerChannel != 32 || !(f->mFormatFlags & kAudioFormatFlagIsFloat)) return;
        size_t need = 0;
        if (CMSampleBufferGetAudioBufferListWithRetainedBlockBuffer(s, &need, nullptr, 0, nullptr, nullptr, 0, nullptr) != noErr) return;
        std::vector<uint64_t> room(need / 8 + 1);
        auto *list = reinterpret_cast<AudioBufferList *>(room.data());
        CMBlockBufferRef block = nullptr;
        if (CMSampleBufferGetAudioBufferListWithRetainedBlockBuffer(s, nullptr, list, need, nullptr, nullptr, 0, &block) != noErr) return;
        const int parts = int(list->mNumberBuffers);
        const float *a = parts > 0 ? static_cast<const float *>(list->mBuffers[0].mData) : nullptr;
        const int in = parts > 0 ? int(list->mBuffers[0].mNumberChannels) : 0; // one: each side in its own buffer
        const float *b = parts > 1 ? static_cast<const float *>(list->mBuffers[1].mData) : a ? a + (in > 1 ? 1 : 0) : nullptr;
        if (a && b && in > 0 && int(list->mBuffers[0].mDataByteSize) >= n * in * 4) {
            std::lock_guard l(m);
            stereo.resize(size_t(n) * 2);
            for (int i = 0; i < n; ++i) { stereo[size_t(i) * 2] = a[i * in]; stereo[size_t(i) * 2 + 1] = b[i * in]; }
            if (sound) sound(stereo.data(), n);
        }
        if (block) CFRelease(block);
    }
};
} // namespace

@interface OmcReceiver : NSObject <SCStreamOutput, SCStreamDelegate, AVCaptureVideoDataOutputSampleBufferDelegate> {
@public
    std::shared_ptr<Receiver> to;
}
@end

@implementation OmcReceiver
- (void)stream:(SCStream *)stream didOutputSampleBuffer:(CMSampleBufferRef)s ofType:(SCStreamOutputType)type
{
    if (!CMSampleBufferIsValid(s)) return;
    if (type == SCStreamOutputTypeAudio) { to->samples(s); return; }
    if (type != SCStreamOutputTypeScreen) return;
    NSArray *all = (__bridge NSArray *)CMSampleBufferGetSampleAttachmentsArray(s, false);
    NSDictionary *info = all.firstObject;
    if ([info[SCStreamFrameInfoStatus] integerValue] != SCFrameStatusComplete) return; // nothing moved
    CGRect part = CGRectZero;
    if (NSDictionary *r = info[SCStreamFrameInfoContentRect]) {
        CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)r, &part);
        const double k = info[SCStreamFrameInfoScaleFactor] ? [info[SCStreamFrameInfoScaleFactor] doubleValue] : 1;
        part = CGRectMake(part.origin.x * k, part.origin.y * k, part.size.width * k, part.size.height * k);
    }
    to->frame(CMSampleBufferGetImageBuffer(s), part);
}
- (void)stream:(SCStream *)stream didStopWithError:(NSError *)error { to->failed(error); }
- (void)captureOutput:(AVCaptureOutput *)output didOutputSampleBuffer:(CMSampleBufferRef)s fromConnection:(AVCaptureConnection *)connection
{
    to->frame(CMSampleBufferGetImageBuffer(s), CGRectZero);
}
- (void)cameraStopped:(NSNotification *)n { to->failed(n.userInfo[AVCaptureSessionErrorKey]); }
- (void)cameraGone:(NSNotification *)n { to->failed(nil); }
@end

namespace omc {
namespace {

bool wait(dispatch_semaphore_t s, double seconds) { return dispatch_semaphore_wait(s, dispatch_time(DISPATCH_TIME_NOW, int64_t(seconds * NSEC_PER_SEC))) == 0; }

SCShareableContent *shareable(NSError **error)
{
    __block SCShareableContent *out = nil;
    __block NSError *why = nil;
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    [SCShareableContent getShareableContentExcludingDesktopWindows:YES onScreenWindowsOnly:NO completionHandler:^(SCShareableContent *c, NSError *e) {
        out = c; why = e;
        dispatch_semaphore_signal(done);
    }];
    if (!wait(done, 5)) return nil;
    if (error) *error = why;
    return out;
}

QString name(SCWindow *w) { return QString::fromNSString(w.owningApplication.bundleIdentifier ?: @"") + "||" + QString::fromNSString(w.title ?: @""); }
bool ordinary(SCWindow *w)
{
    return w.windowLayer == 0 && w.title.length > 0 && w.frame.size.width >= 40 && w.frame.size.height >= 40
        && w.owningApplication && w.owningApplication.processID != NSProcessInfo.processInfo.processIdentifier;
}
// The same window, or another of the same application after a restart: the title often changes.
SCWindow *windowNamed(SCShareableContent *c, const QString &target)
{
    SCWindow *second = nil;
    const QString application = target.section('|', 0, 0);
    for (SCWindow *w in c.windows) {
        if (!ordinary(w)) continue;
        const QString n = name(w);
        if (n == target) return w;
        if (!second && w.onScreen && !application.isEmpty() && n.section('|', 0, 0) == application) second = w;
    }
    return second;
}

CGSize pixels(SCDisplay *s) // its own sizes are in points
{
    CGSize z = CGSizeMake(double(s.width), double(s.height));
    if (CGDisplayModeRef m = CGDisplayCopyDisplayMode(s.displayID)) {
        z = CGSizeMake(double(CGDisplayModeGetPixelWidth(m)), double(CGDisplayModeGetPixelHeight(m)));
        CGDisplayModeRelease(m);
    }
    return z;
}

NSArray<AVCaptureDevice *> *cameraList()
{
    NSMutableArray *types = [NSMutableArray arrayWithObject:AVCaptureDeviceTypeBuiltInWideAngleCamera];
    if (@available(macOS 14.0, *)) { [types addObject:AVCaptureDeviceTypeExternal]; [types addObject:AVCaptureDeviceTypeContinuityCamera]; }
    else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        [types addObject:AVCaptureDeviceTypeExternalUnknown];
#pragma clang diagnostic pop
    }
    return [AVCaptureDeviceDiscoverySession discoverySessionWithDeviceTypes:types mediaType:AVMediaTypeVideo position:AVCaptureDevicePositionUnspecified].devices;
}

} // namespace

struct MacCapture::Impl {
    std::shared_ptr<Receiver> to = std::make_shared<Receiver>();
    OmcReceiver *receiver = nil;
    SCStream *stream = nil;
    AVCaptureSession *session = nil;
    AVCaptureVideoDataOutput *output = nil;

    void fail(const QString &e) { std::lock_guard l(to->m); if (to->error.isEmpty()) to->error = e; }
    void fail(NSError *e, const char *otherwise) { fail(e ? QString::fromNSString(e.localizedDescription) : say(otherwise)); }

    void screen(const Wanted &x)
    {
        // Shows the question of the system the first time.
        if (!CGPreflightScreenCaptureAccess() && !CGRequestScreenCaptureAccess())
            return fail(say(QT_TRANSLATE_NOOP("Feed", "Allow Open-Movie-Cut in System Settings ▸ Privacy & Security ▸ Screen & System Audio Recording, then start it again.")));
        NSError *e = nil;
        SCShareableContent *c = shareable(&e);
        if (!c) return fail(e, QT_TRANSLATE_NOOP("Feed", "Nothing to capture."));
        SCContentFilter *filter = nil;
        SCStreamConfiguration *k = [SCStreamConfiguration new];
        double w = 0, h = 0;
        if (x.kind == Kind::Window) {
            SCWindow *one = windowNamed(c, x.target);
            if (!one) return fail(say(QT_TRANSLATE_NOOP("Feed", "This window is not open.")));
            filter = [[SCContentFilter alloc] initWithDesktopIndependentWindow:one];
            double scale = 1;                 // the finest screen: the window may move there
            for (SCDisplay *s in c.displays) if (s.width > 0) scale = std::max(scale, pixels(s).width / double(s.width));
            w = one.frame.size.width * scale; h = one.frame.size.height * scale;
            k.backgroundColor = CGColorGetConstantColor(kCGColorClear);
            to->cropped = true;
        } else {
            SCDisplay *one = c.displays.firstObject;
            for (SCDisplay *s in c.displays) if (s.displayID == x.display) one = s;
            if (!one) return fail(say(QT_TRANSLATE_NOOP("Feed", "Nothing to capture.")));
            filter = [[SCContentFilter alloc] initWithDisplay:one excludingWindows:@[]];
            w = pixels(one).width; h = pixels(one).height;
        }
        if (x.kind == Kind::Sound) { w = h = 2; }
        else if (x.width > 0 && x.height > 0) { const double r = std::min({1.0, x.width / w, x.height / h}); w *= r; h *= r; }
        k.width = size_t(std::max(2.0, std::round(w))); k.height = size_t(std::max(2.0, std::round(h)));
        k.minimumFrameInterval = CMTimeMakeWithSeconds(x.kind == Kind::Sound ? 1 : 1 / std::max(1.0, x.fps), 60000);
        k.pixelFormat = kCVPixelFormatType_32BGRA;
        k.colorSpaceName = kCGColorSpaceSRGB;
        k.showsCursor = x.cursor;
        k.scalesToFit = YES;
        k.queueDepth = 5;
        if (x.kind == Kind::Sound) { k.capturesAudio = YES; k.sampleRate = 48000; k.channelCount = 2; k.excludesCurrentProcessAudio = YES; }
        stream = [[SCStream alloc] initWithFilter:filter configuration:k delegate:receiver];
        dispatch_queue_t q = dispatch_queue_create("omc.capture", DISPATCH_QUEUE_SERIAL);
        if (![stream addStreamOutput:receiver type:x.kind == Kind::Sound ? SCStreamOutputTypeAudio : SCStreamOutputTypeScreen sampleHandlerQueue:q error:&e]) return fail(e, QT_TRANSLATE_NOOP("Feed", "Nothing to capture."));
        __block NSError *why = nil;
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        to->running = true;                   // before the start: it may already stop during it
        [stream startCaptureWithCompletionHandler:^(NSError *n) { why = n; dispatch_semaphore_signal(done); }];
        if (!wait(done, 10) || why) { to->running = false; fail(why, QT_TRANSLATE_NOOP("Feed", "Nothing to capture.")); }
    }

    void camera(const Wanted &x)
    {
        const char *refused = QT_TRANSLATE_NOOP("Feed", "Allow Open-Movie-Cut in System Settings ▸ Privacy & Security ▸ Camera.");
        AVAuthorizationStatus a = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeVideo];
        if (a == AVAuthorizationStatusNotDetermined) {
            __block BOOL yes = NO;
            dispatch_semaphore_t done = dispatch_semaphore_create(0);
            [AVCaptureDevice requestAccessForMediaType:AVMediaTypeVideo completionHandler:^(BOOL ok) { yes = ok; dispatch_semaphore_signal(done); }];
            if (!wait(done, 60) || !yes) return fail(say(refused));
        } else if (a != AVAuthorizationStatusAuthorized) return fail(say(refused));
        AVCaptureDevice *dev = [AVCaptureDevice deviceWithUniqueID:x.target.toNSString()];
        NSError *e = nil;
        AVCaptureDeviceInput *in = dev ? [AVCaptureDeviceInput deviceInputWithDevice:dev error:&e] : nil;
        if (!in) return fail(e, QT_TRANSLATE_NOOP("Feed", "This camera is not connected."));
        session = [AVCaptureSession new];
        output = [AVCaptureVideoDataOutput new];
        output.videoSettings = @{(__bridge NSString *)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_32BGRA)};
        output.alwaysDiscardsLateVideoFrames = YES;
        [output setSampleBufferDelegate:receiver queue:dispatch_queue_create("omc.camera", DISPATCH_QUEUE_SERIAL)];
        if (![session canAddInput:in] || ![session canAddOutput:output]) return fail(say(QT_TRANSLATE_NOOP("Feed", "This camera is used by another program.")));
        [session beginConfiguration];
        [session addInput:in];
        [session addOutput:output];
        [session commitConfiguration];
        // The closest size, then the closest rate.
        const double maxW = x.width > 0 ? x.width : 1920, maxH = x.height > 0 ? x.height : 1080, rate = x.fps > 0 ? x.fps : 60;
        AVCaptureDeviceFormat *best = nil; AVFrameRateRange *pace = nil;
        double score = -1e18;
        for (AVCaptureDeviceFormat *f in dev.formats) {
            const CMVideoDimensions z = CMVideoFormatDescriptionGetDimensions(f.formatDescription);
            for (AVFrameRateRange *r in f.videoSupportedFrameRateRanges) {
                const double reach = std::clamp(rate, r.minFrameRate, r.maxFrameRate);
                double s = z.width <= maxW && z.height <= maxH ? double(z.width) * z.height : -double(z.width) * z.height;
                s -= std::abs(reach - rate) * 1000; // 60 fps rather than a few more pixels, never half the picture
                if (s > score) { score = s; best = f; pace = r; }
            }
        }
        if (best && [dev lockForConfiguration:&e]) {
            dev.activeFormat = best;
            const CMTime t = rate >= pace.maxFrameRate ? pace.minFrameDuration : rate <= pace.minFrameRate ? pace.maxFrameDuration : CMTimeMakeWithSeconds(1 / rate, 60000);
            dev.activeVideoMinFrameDuration = t; dev.activeVideoMaxFrameDuration = t;
            [session startRunning];           // locked until then: the session would choose its own format
            [dev unlockForConfiguration];
        } else [session startRunning];
        if (!session.running) return fail(say(QT_TRANSLATE_NOOP("Feed", "This camera is used by another program.")));
        to->running = true;
        NSNotificationCenter *nc = NSNotificationCenter.defaultCenter;
        [nc addObserver:receiver selector:@selector(cameraStopped:) name:AVCaptureSessionRuntimeErrorNotification object:session];
        [nc addObserver:receiver selector:@selector(cameraGone:) name:AVCaptureDeviceWasDisconnectedNotification object:dev];
    }
};

QList<MacCapture::Item> MacCapture::windows()
{
    QList<Item> l;
    @autoreleasepool {
        if (!CGPreflightScreenCaptureAccess() && !CGRequestScreenCaptureAccess()) return l;
        for (SCWindow *w in shareable(nullptr).windows)
            if (w.onScreen && ordinary(w)) l << Item{name(w), QString::fromNSString(w.title) + "  ·  " + QString::fromNSString(w.owningApplication.applicationName ?: @"")};
    }
    return l;
}

QList<MacCapture::Item> MacCapture::cameras()
{
    QList<Item> l;
    @autoreleasepool { for (AVCaptureDevice *c in cameraList()) l << Item{QString::fromNSString(c.uniqueID), QString::fromNSString(c.localizedName)}; }
    return l;
}

MacCapture::MacCapture(const Wanted &x, Picture p, Sound s) : d(std::make_unique<Impl>())
{
    @autoreleasepool {
        d->to->picture = std::move(p); d->to->sound = std::move(s);
        d->receiver = [OmcReceiver new];
        d->receiver->to = d->to;
        if (x.kind == Kind::Camera) d->camera(x); else d->screen(x);
    }
}

MacCapture::~MacCapture()
{
    @autoreleasepool {
        { std::lock_guard l(d->to->m); d->to->picture = {}; d->to->sound = {}; } // the last pictures in flight go nowhere
        [NSNotificationCenter.defaultCenter removeObserver:d->receiver];
        [d->output setSampleBufferDelegate:nil queue:nil];
        [d->session stopRunning];
        if (d->stream && d->to->running) {
            dispatch_semaphore_t done = dispatch_semaphore_create(0);
            [d->stream stopCaptureWithCompletionHandler:^(NSError *e) { (void)e; dispatch_semaphore_signal(done); }];
            wait(done, 3);
        }
    }
}

bool MacCapture::running() const { return d->to->running; }
QString MacCapture::error() const { std::lock_guard l(d->to->m); return d->to->error; }

} // namespace omc
