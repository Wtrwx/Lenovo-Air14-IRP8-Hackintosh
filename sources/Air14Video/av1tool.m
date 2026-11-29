#import <AVFoundation/AVFoundation.h>
#import <VideoToolbox/VideoToolbox.h>

#include "av1/air14_avp_videotoolbox.h"
#include <stdio.h>
#include <stdatomic.h>

typedef struct {
    atomic_uint decoded;
    atomic_uint errors;
    atomic_uint dropped;
    FILE *pixels;
} Result;

static bool write_frame(FILE *file, CVPixelBufferRef image) {
    const OSType format = CVPixelBufferGetPixelFormatType(image);
    const bool high_depth = format == kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange ||
                            format == kCVPixelFormatType_420YpCbCr10BiPlanarFullRange;
    if ((!high_depth && format != kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange &&
                         format != kCVPixelFormatType_420YpCbCr8BiPlanarFullRange) ||
        CVPixelBufferGetPlaneCount(image) != 2 || CVPixelBufferLockBaseAddress(image, kCVPixelBufferLock_ReadOnly))
        return false;

    const size_t row_size = CVPixelBufferGetWidth(image) * (high_depth ? 2 : 1);
    bool success = true;
    for (unsigned i = 0; success && i < 2; ++i) {
        const uint8_t *base = CVPixelBufferGetBaseAddressOfPlane(image, i);
        const size_t pitch = CVPixelBufferGetBytesPerRowOfPlane(image, i);
        const size_t rows = CVPixelBufferGetHeightOfPlane(image, i);
        success = base && pitch >= row_size;
        for (size_t row = 0; success && row < rows; ++row)
            success = fwrite(base + row * pitch, 1, row_size, file) == row_size;
    }
    CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
    return success;
}

static void decoded(void *opaque, void *frame, OSStatus status, VTDecodeInfoFlags flags,
                    CVImageBufferRef picture, CMTime pts, CMTime duration) {
    (void)frame; (void)pts; (void)duration;
    Result *result = opaque;
    if (flags & kVTDecodeInfo_FrameDropped) atomic_fetch_add(&result->dropped, 1);
    if (status) {
        fprintf(stderr, "decode_frame_status=%d\n", (int)status);
        atomic_fetch_add(&result->errors, 1);
    } else if (picture) {
        if (result->pixels && !write_frame(result->pixels, picture)) atomic_fetch_add(&result->errors, 1);
        atomic_fetch_add(&result->decoded, 1);
    }
}

static CMSampleBufferRef compressed_sample(AVAssetReaderTrackOutput *output) {
    CMSampleBufferRef sample;
    while ((sample = [output copyNextSampleBuffer])) {
        if (CMSampleBufferGetNumSamples(sample) && CMSampleBufferGetDataBuffer(sample)) return sample;
        CFRelease(sample);
    }
    return NULL;
}

static AVAssetTrack *video_track(AVURLAsset *asset) {
    dispatch_semaphore_t ready = dispatch_semaphore_create(0);
    __block AVAssetTrack *track = nil;
    [asset loadTracksWithMediaType:AVMediaTypeVideo completionHandler:^(NSArray<AVAssetTrack *> *tracks, NSError *error) {
        (void)error;
        track = tracks.firstObject;
        dispatch_semaphore_signal(ready);
    }];
    return dispatch_semaphore_wait(ready, dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC)) ? nil : track;
}

static int decode(NSURL *url, FILE *pixels) {
    AVURLAsset *asset = [AVURLAsset URLAssetWithURL:url options:nil];
    AVAssetTrack *track = video_track(asset);
    if (!track) {
        fputs("Cannot read a video track from the input MP4 or MOV.\n", stderr);
        return 1;
    }
    AVAssetReader *reader = [[AVAssetReader alloc] initWithAsset:asset error:NULL];
    AVAssetReaderTrackOutput *output = [[AVAssetReaderTrackOutput alloc] initWithTrack:track outputSettings:nil];
    output.alwaysCopiesSampleData = NO;
    if (![reader canAddOutput:output]) return 1;
    [reader addOutput:output];
    if (![reader startReading]) return 1;

    CMSampleBufferRef sample = compressed_sample(output);
    CMVideoFormatDescriptionRef format = sample ? CMSampleBufferGetFormatDescription(sample) : NULL;
    if (!format || CMFormatDescriptionGetMediaSubType(format) != kCMVideoCodecType_AV1) {
        fputs("The first video track must contain AV1.\n", stderr);
        if (sample) CFRelease(sample);
        return 1;
    }
    if (!air14_avp_register_videotoolbox_decoder(0)) {
        fputs("The Air14 Intel AV1 decoder could not be registered on this system.\n", stderr);
        CFRelease(sample);
        return 1;
    }
    const void *keys[] = {kVTVideoDecoderSpecification_RequireHardwareAcceleratedVideoDecoder};
    const void *values[] = {kCFBooleanTrue};
    CFDictionaryRef spec = CFDictionaryCreate(NULL, keys, values, 1, &kCFTypeDictionaryKeyCallBacks,
                                              &kCFTypeDictionaryValueCallBacks);
    if (!spec) { CFRelease(sample); return 1; }
    Result result = {.pixels = pixels};
    VTDecompressionOutputCallbackRecord callback = {decoded, &result};
    VTDecompressionSessionRef session = NULL;
    OSStatus status = VTDecompressionSessionCreate(NULL, format, spec, NULL, &callback, &session);
    CFRelease(spec);
    if (status || !session) {
        fprintf(stderr, "decode_session_status=%d\n", (int)status);
        CFRelease(sample);
        return 1;
    }
    CMVideoDimensions size = CMVideoFormatDescriptionGetDimensions(format);

    unsigned input = 0;
    const CFAbsoluteTime start = CFAbsoluteTimeGetCurrent();
    while (sample) {
        @autoreleasepool {
            status = VTDecompressionSessionDecodeFrame(session, sample, 0, NULL, NULL);
            CFRelease(sample);
            ++input;
            sample = status || atomic_load(&result.errors) ? NULL : compressed_sample(output);
        }
    }
    const OSStatus finished = VTDecompressionSessionFinishDelayedFrames(session);
    const OSStatus drained = VTDecompressionSessionWaitForAsynchronousFrames(session);
    CFTypeRef property = NULL;
    const OSStatus queried = VTSessionCopyProperty(session, kVTDecompressionPropertyKey_UsingHardwareAcceleratedVideoDecoder,
                                                   NULL, &property);
    const bool hardware = !queried && property && CFEqual(property, kCFBooleanTrue);
    if (property) CFRelease(property);
    VTDecompressionSessionInvalidate(session);
    CFRelease(session);
    const unsigned frames = atomic_load(&result.decoded), errors = atomic_load(&result.errors);
    printf("av1 %dx%d hardware=%d input=%u frames=%u errors=%u dropped=%u seconds=%.3f\n", size.width, size.height,
           hardware, input, frames, errors, atomic_load(&result.dropped), CFAbsoluteTimeGetCurrent() - start);
    return !hardware || !frames || status || errors || finished || drained || reader.status == AVAssetReaderStatusFailed;
}

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        if (argc < 2 || argc > 3) {
            fputs("Usage: air14-av1 INPUT.mp4 [OUTPUT.yuv]\n", stderr);
            return 2;
        }
        FILE *pixels = argc == 3 ? fopen(argv[2], "wbx") : NULL;
        if (argc == 3 && !pixels) { perror(argv[2]); return 1; }
        NSString *path = [NSString stringWithUTF8String:argv[1]];
        int status = path ? decode([NSURL fileURLWithPath:path], pixels) : 1;
        if (pixels && fclose(pixels)) status = 1;
        if (pixels && status) remove(argv[2]);
        return status;
    }
}
