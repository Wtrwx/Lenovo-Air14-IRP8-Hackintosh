#include "air14_avp_videotoolbox.h"
#include "air14_avp_decoder.h"
#include "air14_media_session.h"

#import <CoreVideo/CVPixelBufferIOSurface.h>
#import <Foundation/Foundation.h>
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <string.h>

typedef void *DecoderObject;
typedef void *DecoderSession;
typedef OSStatus (*DecoderFactory)(CMVideoCodecType, CFAllocatorRef, CFTypeRef *);

extern const void *VTVideoDecoderGetClassID(void);
extern CFTypeRef VTVideoDecoderGetCMBaseObject(DecoderObject);
extern void *CMBaseObjectGetDerivedStorage(CFTypeRef);
extern OSStatus CMDerivedObjectCreate(CFAllocatorRef, const void *, const void *, CFTypeRef *);
extern void VTRegisterVideoDecoderWithInfo(CMVideoCodecType, CFDictionaryRef, DecoderFactory);
extern void VTDecoderSessionSetPixelBufferAttributes(DecoderSession, CFDictionaryRef);
extern void VTDecoderSessionEmitDecodedFrame(DecoderSession, void *, OSStatus, VTDecodeInfoFlags, CVImageBufferRef);
extern const CFStringRef kVTVideoDecoderSpecification_DecoderID;

typedef struct {
    pthread_mutex_t lock;
    bool locked_storage;
    DecoderSession session;
    CMVideoFormatDescriptionRef format;
    Air14AVPStream *stream;
    Air14AVPDecoder *decoder;
} DecoderState;

static _Atomic uint64_t accelerator_registry_id;
static pthread_once_t registration_once = PTHREAD_ONCE_INIT;
static bool decoder_registered;

static DecoderState *storage(DecoderObject decoder) {
    return CMBaseObjectGetDerivedStorage(VTVideoDecoderGetCMBaseObject(decoder));
}

static void close_state(DecoderState *state) {
    air14_avp_stream_close(&state->stream);
    air14_avp_decoder_close(&state->decoder);
    if (state->format) CFRelease(state->format);
    state->format = NULL;
    state->session = NULL;
}

static OSStatus invalidate(CFTypeRef object) {
    DecoderState *state = CMBaseObjectGetDerivedStorage(object);
    if (!state || !state->locked_storage) return noErr;
    pthread_mutex_lock(&state->lock);
    close_state(state);
    pthread_mutex_unlock(&state->lock);
    return noErr;
}

static void finalize(CFTypeRef object) {
    DecoderState *state = CMBaseObjectGetDerivedStorage(object);
    if (!state || !state->locked_storage) return;
    invalidate(object);
    pthread_mutex_destroy(&state->lock);
    state->locked_storage = false;
}

static CFStringRef describe_decoder(CFTypeRef object) {
    (void)object;
    return CFStringCreateCopy(kCFAllocatorDefault, CFSTR("Air14 AV1 video decoder"));
}

static OSStatus copy_property(CFTypeRef object, CFStringRef key, CFAllocatorRef allocator, CFTypeRef *value) {
    (void)object;
    (void)allocator;
    if (!key || !value) return kVTParameterErr;
    *value = NULL;
    if (CFEqual(key, kVTDecompressionPropertyKey_UsingHardwareAcceleratedVideoDecoder) ||
        CFEqual(key, kVTDecompressionPropertyKey_ContentHasInterframeDependencies)) {
        *value = CFRetain(kCFBooleanTrue);
        return noErr;
    }
    return kVTPropertyNotSupportedErr;
}

static OSStatus set_property(CFTypeRef object, CFStringRef key, CFTypeRef value) {
    (void)object;
    if (!key || !value) return kVTParameterErr;
    if (CFEqual(key, kVTDecompressionPropertyKey_RealTime) && CFGetTypeID(value) == CFBooleanGetTypeID())
        return noErr;
    return kVTPropertyNotSupportedErr;
}

static CFDataRef av1_configuration(CMVideoFormatDescriptionRef format) {
    CFTypeRef atoms = CMFormatDescriptionGetExtension(format, kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms);
    if (!atoms || CFGetTypeID(atoms) != CFDictionaryGetTypeID()) return NULL;
    CFTypeRef value = CFDictionaryGetValue(atoms, CFSTR("av1C"));
    return value && CFGetTypeID(value) == CFDataGetTypeID() ? (CFDataRef)value : NULL;
}

static OSStatus prime_stream(Air14AVPStream *stream, CFDataRef configuration) {
    const CFIndex length = configuration ? CFDataGetLength(configuration) : 0;
    if (length <= 4) return noErr;
    Dav1dData packet = {0};
    uint8_t *bytes = dav1d_data_create(&packet, (size_t)length - 4);
    if (!bytes) return kVTAllocationFailedErr;
    memcpy(bytes, CFDataGetBytePtr(configuration) + 4, (size_t)length - 4);
    const int status = air14_avp_stream_feed(stream, &packet);
    dav1d_data_unref(&packet);
    const Air14AVPInputPicture *unexpected = NULL;
    return status || air14_avp_stream_next(stream, &unexpected) ? kVTVideoDecoderBadDataErr : noErr;
}

static OSStatus open_decode_state(DecoderState *state, DecoderSession session, CMVideoFormatDescriptionRef format) {
    const CMVideoDimensions dimensions = CMVideoFormatDescriptionGetDimensions(format);
    if (dimensions.width < 16 || dimensions.width > 8192 || dimensions.height < 16 || dimensions.height > 8192 ||
        (dimensions.width | dimensions.height) & 1)
        return kVTVideoDecoderUnsupportedDataFormatErr;
    const CFDataRef config = av1_configuration(format);
    const CFIndex config_size = config ? CFDataGetLength(config) : 0;
    if (config && (config_size < 4 || config_size > 65536)) return kVTVideoDecoderBadDataErr;
    const uint8_t *config_bytes = config ? CFDataGetBytePtr(config) : NULL;
    if (config_bytes && (config_bytes[0] != 0x81 || (config_bytes[1] >> 5) != 0 || (config_bytes[2] & 0x30)))
        return kVTVideoDecoderUnsupportedDataFormatErr;
    const bool hbd = config_bytes && (config_bytes[2] & 0x40);
    bool full_range = CMFormatDescriptionGetExtension(format, kCMFormatDescriptionExtension_FullRangeVideo) ==
                      kCFBooleanTrue;
    Dav1dSequenceHeader sequence;
    if (config_size > 4 && !dav1d_parse_sequence_header(&sequence, config_bytes + 4, (size_t)config_size - 4))
        full_range = sequence.color_range != 0;
    if (air14_avp_stream_open(&state->stream)) return kVTAllocationFailedErr;
    const OSStatus primed = prime_stream(state->stream, config);
    if (primed) return primed;
    if (air14_avp_decoder_open(&state->decoder, atomic_load(&accelerator_registry_id)))
        return kVTVideoDecoderNotAvailableNowErr;

    state->session = session;
    state->format = (CMVideoFormatDescriptionRef)CFRetain(format);
    const OSType pixel_type = air14_avp_pixel_format(hbd, full_range);
    VTDecoderSessionSetPixelBufferAttributes(session, (__bridge CFDictionaryRef)@{
        (__bridge NSString *)kCVPixelBufferPixelFormatTypeKey: @(pixel_type),
        (__bridge NSString *)kCVPixelBufferWidthKey: @(dimensions.width),
        (__bridge NSString *)kCVPixelBufferHeightKey: @(dimensions.height),
        (__bridge NSString *)kCVPixelBufferIOSurfacePropertiesKey: @{},
        (__bridge NSString *)kCVPixelBufferMetalCompatibilityKey: @YES,
    });
    return noErr;
}

static OSStatus start_session(DecoderObject object, DecoderSession session, CMVideoFormatDescriptionRef format) {
    DecoderState *state = storage(object);
    if (!state || !session || !format || CMFormatDescriptionGetMediaSubType(format) != kCMVideoCodecType_AV1)
        return kVTParameterErr;
    pthread_mutex_lock(&state->lock);
    close_state(state);
    OSStatus status;
    @autoreleasepool {
        status = open_decode_state(state, session, format);
    }
    if (status) close_state(state);
    pthread_mutex_unlock(&state->lock);
    return status;
}

static OSStatus stream_error(int status) {
    if (status == DAV1D_ERR(ENOTSUP)) return kVTVideoDecoderUnsupportedDataFormatErr;
    if (status == DAV1D_ERR(ENOMEM)) return kVTAllocationFailedErr;
    return kVTVideoDecoderBadDataErr;
}

static OSStatus feed_sample(Air14AVPStream *stream, CMSampleBufferRef sample) {
    const CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sample);
    if (!block || CMSampleBufferGetNumSamples(sample) != 1) return kVTVideoDecoderBadDataErr;
    const size_t bytes = CMBlockBufferGetDataLength(block);
    if (!bytes || bytes > 64 * 1024 * 1024) return kVTVideoDecoderBadDataErr;
    Dav1dData packet = {0};
    uint8_t *destination = dav1d_data_create(&packet, bytes);
    if (!destination) return kVTAllocationFailedErr;
    OSStatus status = CMBlockBufferCopyDataBytes(block, 0, bytes, destination);
    const CMTime timestamp = CMSampleBufferGetPresentationTimeStamp(sample);
    if (CMTIME_IS_NUMERIC(timestamp))
        packet.m.timestamp = CMTimeConvertScale(timestamp, 1000000000, kCMTimeRoundingMethod_Default).value;
    if (!status) {
        const int parsed = air14_avp_stream_feed(stream, &packet);
        if (parsed) status = stream_error(parsed);
    }
    dav1d_data_unref(&packet);
    return status;
}

static void copy_color(CVPixelBufferRef pixel, CMVideoFormatDescriptionRef format) {
    const CFStringRef keys[][2] = {
        {kCMFormatDescriptionExtension_ColorPrimaries, kCVImageBufferColorPrimariesKey},
        {kCMFormatDescriptionExtension_TransferFunction, kCVImageBufferTransferFunctionKey},
        {kCMFormatDescriptionExtension_YCbCrMatrix, kCVImageBufferYCbCrMatrixKey},
    };
    for (unsigned i = 0; i < sizeof(keys) / sizeof(*keys); ++i) {
        CFTypeRef value = CMFormatDescriptionGetExtension(format, keys[i][0]);
        if (value) CVBufferSetAttachment(pixel, keys[i][1], value, kCVAttachmentMode_ShouldPropagate);
    }
}

static OSStatus decode_sample(DecoderState *state, CMSampleBufferRef sample, bool discard, CVPixelBufferRef *pixel) {
    OSStatus status = feed_sample(state->stream, sample);
    while (!status) {
        const Air14AVPInputPicture *input;
        const int ready = air14_avp_stream_next(state->stream, &input);
        if (!ready) return noErr;
        if (ready < 0) return stream_error(ready);
        IOSurfaceRef image = NULL;
        if (air14_avp_decoder_decode(state->decoder, input, &image)) return kVTVideoDecoderBadDataErr;
        if (!image) continue;
        if (!discard) {
            status = *pixel ? kVTVideoDecoderBadDataErr :
                CVPixelBufferCreateWithIOSurface(kCFAllocatorDefault, image, NULL, pixel);
            if (!status) copy_color(*pixel, state->format);
        }
        CFRelease(image);
    }
    return status;
}

static OSStatus decode_frame(DecoderObject object, void *frame, CMSampleBufferRef sample,
                             VTDecodeFrameFlags flags, VTDecodeInfoFlags *info) {
    DecoderState *state = storage(object);
    if (!state || !sample) return kVTParameterErr;
    pthread_mutex_lock(&state->lock);
    DecoderSession session = state->session;
    OSStatus status = session ? noErr : kVTInvalidSessionErr;
    CVPixelBufferRef pixel = NULL;
    if (!status && CFEqual(CMGetAttachment(sample, kCMSampleBufferAttachmentKey_ResetDecoderBeforeDecoding, NULL) ?:
                           kCFBooleanFalse, kCFBooleanTrue)) {
        CMVideoFormatDescriptionRef format = (CMVideoFormatDescriptionRef)CFRetain(state->format);
        close_state(state);
        @autoreleasepool {
            status = open_decode_state(state, session, format);
        }
        CFRelease(format);
        if (status) close_state(state);
    }
    if (!status)
        status = decode_sample(state, sample, (flags & kVTDecodeFrame_DoNotOutputFrame) != 0, &pixel);
    pthread_mutex_unlock(&state->lock);
    if (session) {
        const VTDecodeInfoFlags decoded = !status && pixel ? 0 : kVTDecodeInfo_FrameDropped;
        if (info) *info = decoded;
        // Complete the submission once even when no output surface was produced.
        VTDecoderSessionEmitDecodedFrame(session, frame, status, decoded, status ? NULL : pixel);
    }
    if (pixel) CVPixelBufferRelease(pixel);
    return session ? noErr : status;
}

static OSStatus supported_properties(DecoderObject decoder, CFDictionaryRef *properties) {
    (void)decoder;
    if (!properties) return kVTParameterErr;
    @autoreleasepool {
        NSDictionary *read_only = @{
            (__bridge NSString *)kVTPropertyTypeKey: (__bridge NSString *)kVTPropertyType_Boolean,
            (__bridge NSString *)kVTPropertyReadWriteStatusKey: (__bridge NSString *)kVTPropertyReadWriteStatus_ReadOnly,
        };
        NSDictionary *entries = @{
            (__bridge NSString *)kVTDecompressionPropertyKey_UsingHardwareAcceleratedVideoDecoder: read_only,
            (__bridge NSString *)kVTDecompressionPropertyKey_ContentHasInterframeDependencies: read_only,
        };
        *properties = (CFDictionaryRef)CFRetain((__bridge CFDictionaryRef)entries);
    }
    return noErr;
}

static OSStatus finish_delayed(DecoderObject decoder) {
    (void)decoder;
    return noErr;
}

// The 25G332 CMBaseObject and VTVideoDecoder method tables are four-byte aligned.
struct __attribute__((packed, aligned(4))) BaseMethods {
    uint32_t version;
    uint32_t storage_bytes;
    uint32_t reserved[3];
    OSStatus (*invalidate)(CFTypeRef);
    void (*finalize)(CFTypeRef);
    CFStringRef (*describe)(CFTypeRef);
    OSStatus (*copy)(CFTypeRef, CFStringRef, CFAllocatorRef, CFTypeRef *);
    OSStatus (*set)(CFTypeRef, CFStringRef, CFTypeRef);
    const void *unused[4];
};

struct __attribute__((packed, aligned(4))) VideoMethods {
    uint32_t version;
    OSStatus (*start)(DecoderObject, DecoderSession, CMVideoFormatDescriptionRef);
    OSStatus (*decode)(DecoderObject, void *, CMSampleBufferRef, VTDecodeFrameFlags, VTDecodeInfoFlags *);
    OSStatus (*properties)(DecoderObject, CFDictionaryRef *);
    const void *unused_before_finish[2];
    OSStatus (*finish)(DecoderObject);
    const void *unused_after_finish[5];
};

_Static_assert(sizeof(struct BaseMethods) == 92 && offsetof(struct BaseMethods, invalidate) == 20,
               "CMBaseObject v1 layout");
_Static_assert(sizeof(struct VideoMethods) == 92 && offsetof(struct VideoMethods, finish) == 44,
               "VTVideoDecoder v3 layout");

static struct BaseMethods base_methods;
static struct VideoMethods video_methods;
static const struct {
    const void *parent;
    const struct BaseMethods *base;
    const struct VideoMethods *video;
} decoder_class = {NULL, &base_methods, &video_methods};

static OSStatus create_instance(CMVideoCodecType type, CFAllocatorRef allocator, CFTypeRef *decoder) {
    if (type != kCMVideoCodecType_AV1 || !decoder) return kVTParameterErr;
    *decoder = NULL;
    CFTypeRef object = NULL;
    const OSStatus status = CMDerivedObjectCreate(allocator, &decoder_class, VTVideoDecoderGetClassID(), &object);
    if (status || !object) return status ? status : kVTAllocationFailedErr;
    DecoderState *state = CMBaseObjectGetDerivedStorage(object);
    if (!state || pthread_mutex_init(&state->lock, NULL)) {
        CFRelease(object);
        return kVTAllocationFailedErr;
    }
    state->locked_storage = true;
    *decoder = object;
    return noErr;
}

static void register_instance(void) {
    // Initialize the unaligned method pointers in-process so dyld can rebase
    // this binary using chained fixups.
    base_methods = (struct BaseMethods){
        .version = 1, .storage_bytes = sizeof(DecoderState), .invalidate = invalidate, .finalize = finalize,
        .describe = describe_decoder, .copy = copy_property, .set = set_property,
    };
    video_methods = (struct VideoMethods){
        .version = 3, .start = start_session, .decode = decode_frame, .properties = supported_properties,
        .finish = finish_delayed,
    };
    const void *keys[] = {CFSTR("CMClassImplementationID"), CFSTR("VTIsHardwareAccelerated")};
    const void *values[] = {CFSTR("org.wtrwx.air14.av1"), kCFBooleanTrue};
    CFDictionaryRef metadata = CFDictionaryCreate(kCFAllocatorDefault, keys, values, 2,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    if (metadata) {
        VTRegisterVideoDecoderWithInfo(kCMVideoCodecType_AV1, metadata, create_instance);
        CFRelease(metadata);
        decoder_registered = true;
    }
}

bool air14_avp_register_videotoolbox_decoder(uint64_t requested_id) {
    if (!air14_media_abi_supported()) return false;
    const uint64_t registry_id = air14_media_find_registry_id(requested_id);
    if (!registry_id) return false;
    uint64_t expected = 0;
    if (!atomic_compare_exchange_strong(&accelerator_registry_id, &expected, registry_id) &&
        expected != registry_id) return false;
    return pthread_once(&registration_once, register_instance) == 0 && decoder_registered;
}

CFMutableDictionaryRef air14_avp_local_decoder_spec(uint64_t registry_id, CFDictionaryRef base) {
    if (!air14_avp_register_videotoolbox_decoder(registry_id)) return NULL;
    CFMutableDictionaryRef selected = base ? CFDictionaryCreateMutableCopy(kCFAllocatorDefault, 0, base) :
        CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    if (selected)
        CFDictionarySetValue(selected, kVTVideoDecoderSpecification_DecoderID, CFSTR("org.wtrwx.air14.av1.av01"));
    return selected;
}
