// macOS's encoder: AVFoundation's asset writer, which puts VideoToolbox's encoder and an MP4 file together.
// Written with ARC (record/libs.cmake).
//
// The writer has no file of its own: it hands over the clip in fragments, a second each, and they go into the recorder's
// file one after another. What is on the disk is then a clip at any moment, whatever ends the app or the encoder, as
// Windows' (encoder_win.cpp); mp4_made_whole() makes the ordinary MP4 of it.
#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <VideoToolbox/VideoToolbox.h>

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

#include "encoder.h"
#include "log.h"

#if !__has_feature(objc_arc)
#error "encoder_mac.mm is written for ARC: -fobjc-arc"
#endif

@interface FpvdroidFragments : NSObject <AVAssetWriterDelegate>
- (BOOL)openFile:(const char *)path;
@property(readonly) int trouble;
@end

@implementation FpvdroidFragments {
  int _file;
  std::atomic<int> _trouble;
}
- (instancetype)init {
  if ((self = [super init])) _file = -1;
  return self;
}
- (void)dealloc {
  if (_file >= 0) close(_file);
}
- (BOOL)openFile:(const char *)path {
  _file = open(path, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
  if (_file < 0 || (flock(_file, LOCK_EX | LOCK_NB) != 0 && errno == EWOULDBLOCK)) return NO;
  return ftruncate(_file, 0) == 0;
}
- (int)trouble {
  return _trouble.load();
}
- (void)assetWriter:(AVAssetWriter *)writer
    didOutputSegmentData:(NSData *)data
             segmentType:(AVAssetSegmentType)type {
  if (_file < 0 || _trouble.load()) return;
  const auto *at = static_cast<const uint8_t *>(data.bytes);
  for (size_t left = data.length; left > 0;) {
    const ssize_t did = write(_file, at, left);
    if (did < 0 && errno == EINTR) continue;
    if (did <= 0) {
      _trouble.store(did < 0 ? errno : EIO);
      return;
    }
    at += did, left -= static_cast<size_t>(did);
  }
}
@end

namespace kp::desk {
namespace {

using Clock = std::chrono::steady_clock;

constexpr int64_t kFinishSeconds = 30;  // (a slow disk has much of a clip still to write)

NSString *name_of(CFStringRef key) { return (__bridge NSString *)key; }

class AvEncoder final : public Encoder {
public:
  explicit AvEncoder(EncoderKind kind)
      : _hardware(kind != EncoderKind::Processor), _codec(codec_of(kind)) {}
  ~AvEncoder() override {
    @autoreleasepool {
      // (one whose end was asked for is left to come to it)
      if (_writer.status == AVAssetWriterStatusWriting && !_ending) [_writer cancelWriting];
    }
  }

  bool open(const ClipFormat &f, const std::string &path) override {
    @autoreleasepool {
      _format = f;
      _fragments = [[FpvdroidFragments alloc] init];
      if (!path.empty() && ![_fragments openFile:path.c_str()]) return no("the clip's file", @(std::strerror(errno)));
      return guarded([&] { return begin(); });
    }
  }

  bool frame(const uint8_t *nv12, int64_t n) override {
    if (_failed) return false;
    @autoreleasepool {
      return keeps_up() && guarded([&] { return append(nv12, n); });
    }
  }

  bool finish() override {
    if (_failed || _last < 0) return false;
    @autoreleasepool {
      return guarded([&] { return end(); });
    }
  }

  std::string name() const override {
#if defined(__arm64__)
    const char *chip = "Apple";
#else
    const char *chip = "hardware";  // (Intel's, or that of Apple's T2)
#endif
    return std::string(name_of(_codec)) + ", " + (_hardware ? chip : "software");
  }

private:
  CMTime time_of(int64_t n) const { return CMTimeMake(n * _format.rate.den, _format.rate.num); }

  // AVFoundation throws at settings it will not have, and at calls that come at the wrong time: nobody above would
  // catch that.
  template <class F>
  bool guarded(F &&f) {
    @try {
      return f();
    } @catch (NSException *e) {
      return failed("an exception", e.reason);
    }
  }

  bool begin() {
    _writer = [[AVAssetWriter alloc] initWithContentType:UTTypeMPEG4Movie];
    if (!_writer) return no("the MP4 writer", nil);
    _writer.outputFileTypeProfile = AVFileTypeProfileMPEG4AppleHLS;
    _writer.preferredOutputSegmentInterval = CMTimeMakeWithSeconds(kKeyFrameSeconds, NSEC_PER_SEC);
    _writer.initialSegmentStartTime = kCMTimeZero;
    _writer.delegate = _fragments;
    const double hz = _format.rate.hz();
    NSDictionary *compression = @{
      AVVideoAverageBitRateKey : @(_format.bitrate_bps),
      AVVideoProfileLevelKey : _codec == Codec::H265 ? name_of(kVTProfileLevel_HEVC_Main_AutoLevel)
                                                     : AVVideoProfileLevelH264HighAutoLevel,
      AVVideoAllowFrameReorderingKey : @NO,
      AVVideoMaxKeyFrameIntervalKey : @(std::lround(hz * kKeyFrameSeconds)),
      AVVideoMaxKeyFrameIntervalDurationKey : @(kKeyFrameSeconds),
      AVVideoExpectedSourceFrameRateKey : @(std::lround(hz)),
    };
    // The colours are named as kColour* has them. 709's transfer function is the same curve as SMPTE 170M's, for which
    // AVFoundation has no name.
    NSDictionary *colour = @{
      AVVideoColorPrimariesKey : AVVideoColorPrimaries_EBU_3213,
      AVVideoTransferFunctionKey : AVVideoTransferFunction_ITU_R_709_2,
      AVVideoYCbCrMatrixKey : AVVideoYCbCrMatrix_ITU_R_601_4,
    };
    NSDictionary *square = @{
      AVVideoPixelAspectRatioHorizontalSpacingKey : @1,
      AVVideoPixelAspectRatioVerticalSpacingKey : @1,
    };
    NSDictionary *encoder =
        _hardware ? @{name_of(kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder) : @YES}
                  : @{name_of(kVTVideoEncoderSpecification_EnableHardwareAcceleratedVideoEncoder) : @NO};
    NSDictionary *settings = @{
      AVVideoCodecKey : _codec == Codec::H265 ? AVVideoCodecTypeHEVC : AVVideoCodecTypeH264,
      AVVideoWidthKey : @(_format.width),
      AVVideoHeightKey : @(_format.height),
      AVVideoPixelAspectRatioKey : square,
      AVVideoColorPropertiesKey : colour,
      AVVideoCompressionPropertiesKey : compression,
      AVVideoEncoderSpecificationKey : encoder,
    };
    if (![_writer canApplyOutputSettings:settings forMediaType:AVMediaTypeVideo]) return no("the clip's format", nil);
    _input = [[AVAssetWriterInput alloc] initWithMediaType:AVMediaTypeVideo outputSettings:settings];
    _input.expectsMediaDataInRealTime = YES;
    _input.mediaTimeScale = _format.rate.num;
    _writer.movieTimeScale = _format.rate.num;
    _adaptor = [[AVAssetWriterInputPixelBufferAdaptor alloc]
           initWithAssetWriterInput:_input
        sourcePixelBufferAttributes:@{
          name_of(kCVPixelBufferPixelFormatTypeKey) :
              @(static_cast<unsigned int>(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange)),
          name_of(kCVPixelBufferWidthKey) : @(_format.width),
          name_of(kCVPixelBufferHeightKey) : @(_format.height),
          name_of(kCVPixelBufferIOSurfacePropertiesKey) : @{},
        }];
    if (![_writer canAddInput:_input]) return no("the clip's track", nil);
    [_writer addInput:_input];
    if (![_writer startWriting])
      return no(_hardware ? "a hardware encoder" : "the encoder", _writer.error.localizedDescription);
    [_writer startSessionAtSourceTime:kCMTimeZero];
    return true;
  }

  bool append(const uint8_t *nv12, int64_t n) {
    CVPixelBufferPoolRef pool = _adaptor.pixelBufferPool;
    CVPixelBufferRef picture = nullptr;
    if (!pool || CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, pool, &picture) != kCVReturnSuccess)
      return failed("a picture's memory", nil);
    const bool ok = fill(picture, nv12) && [_adaptor appendPixelBuffer:picture withPresentationTime:time_of(n)];
    CVPixelBufferRelease(picture);
    if (!ok) return failed("a picture", _writer.error.localizedDescription);
    _last = n;
    return true;
  }

  bool end() {
    if (_writer.status != AVAssetWriterStatusWriting) return failed("the encoder", _writer.error.localizedDescription);
    FpvdroidFragments *const fragments = _fragments;
    [_input markAsFinished];
    [_writer endSessionAtSourceTime:time_of(_last + 1)];  // (the last picture stands for its place, as the others do)
    _ending = true;
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    [_writer finishWritingWithCompletionHandler:^{
      (void)fragments;
      dispatch_semaphore_signal(done);
    }];
    if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, kFinishSeconds * NSEC_PER_SEC)) != 0)
      return failed("the end of the file did not come", nil);
    if (_writer.status != AVAssetWriterStatusCompleted)
      return failed("the end of the file", _writer.error.localizedDescription);
    return written();
  }

  bool written() {
    const int trouble = _fragments.trouble;
    return trouble == 0 || failed("the clip's file", @(std::strerror(trouble)));
  }

  // Waits while the encoder has all it can take; false when it stands still.
  bool keeps_up() {
    for (const auto since = Clock::now();; std::this_thread::sleep_for(std::chrono::milliseconds(2))) {
      if (_writer.status != AVAssetWriterStatusWriting)
        return failed("the encoder", _writer.error.localizedDescription);
      if (!written()) return false;
      if (_input.readyForMoreMediaData) return true;
      if (Clock::now() - since > std::chrono::duration<double>(kEncoderStuckSeconds))
        return failed("the encoder stands still", nil);
    }
  }

  // The colours are said of each picture as well: one that names none is taken for what its size suggests, and would be
  // turned into the clip's.
  bool fill(CVPixelBufferRef picture, const uint8_t *nv12) const {
    CVBufferSetAttachment(picture, kCVImageBufferColorPrimariesKey, kCVImageBufferColorPrimaries_EBU_3213,
                          kCVAttachmentMode_ShouldPropagate);
    CVBufferSetAttachment(picture, kCVImageBufferTransferFunctionKey, kCVImageBufferTransferFunction_ITU_R_709_2,
                          kCVAttachmentMode_ShouldPropagate);
    CVBufferSetAttachment(picture, kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_601_4,
                          kCVAttachmentMode_ShouldPropagate);
    if (CVPixelBufferLockBaseAddress(picture, 0) != kCVReturnSuccess) return false;
    const size_t line = static_cast<size_t>(_format.width);
    bool ok = true;
    for (size_t plane = 0; plane < 2; plane++) {  // the luma; then the chroma, half as many lines of as many bytes
      uint8_t *to = static_cast<uint8_t *>(CVPixelBufferGetBaseAddressOfPlane(picture, plane));
      const size_t stride = CVPixelBufferGetBytesPerRowOfPlane(picture, plane);
      const size_t lines = static_cast<size_t>(_format.height) / (plane ? 2 : 1);
      ok = ok && to && stride >= line;
      for (size_t y = 0; ok && y < lines; y++, nv12 += line) std::memcpy(to + y * stride, nv12, line);
    }
    CVPixelBufferUnlockBaseAddress(picture, 0);
    return ok;
  }

  bool no(const char *what, NSString *why) const {
    const char *said = why.UTF8String;
    KP_LOGW("DVR: AVFoundation, %s%s, %s: %s", name_of(_codec), _hardware ? "" : " software", what,
            said ? said : "no reason given");
    return false;
  }
  bool failed(const char *what, NSString *why) {
    _failed = true;
    return no(what, why);
  }

  const bool _hardware;
  const Codec _codec;
  bool _failed = false;
  bool _ending = false;  // finish() has asked for the end of the file
  ClipFormat _format;
  FpvdroidFragments *_fragments = nil;
  AVAssetWriter *_writer = nil;
  AVAssetWriterInput *_input = nil;
  AVAssetWriterInputPixelBufferAdaptor *_adaptor = nil;
  int64_t _last = -1;  // the newest picture's place
};

}  // namespace

std::unique_ptr<Encoder> make_encoder(EncoderKind kind) { return std::make_unique<AvEncoder>(kind); }

}  // namespace kp::desk
