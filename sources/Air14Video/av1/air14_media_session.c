#include "air14_media_session.h"

#include <CommonCrypto/CommonDigest.h>
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

extern void *IOAccelDeviceCreateWithAPIProperty(io_service_t, const char *);
extern void IOAccelDeviceRelease(void *);
extern int32_t IOAccelDeviceTestEvent(void *, const void *);
extern void *IOAccelSharedCreate(void *);
extern void IOAccelSharedRelease(void *);
extern Air14NativeVideoContext IOAccelContextCreate(void *, uint32_t);
extern void IOAccelVideoContextRelease(Air14NativeVideoContext);
extern io_connect_t IOAccelVideoContextGetConnect(Air14NativeVideoContext);
extern int32_t IOAccelVideoContextGetSidebandBuffer(Air14NativeVideoContext, void **, uint64_t *);
extern int32_t IOAccelVideoContextGetFenceBuffer(Air14NativeVideoContext, void **, uint64_t *, void **, uint64_t *);
extern int32_t IOAccelVideoContextFinishFenceEvent(Air14NativeVideoContext, uint32_t);
extern int32_t IOAccelVideoContextRequestDataBuffer(Air14NativeVideoContext, uint32_t, uint32_t);
extern void IOAccelVideoContextSetDataBufferClassUsedBytes(Air14NativeVideoContext, uint32_t, uint64_t);
extern int32_t IOAccelVideoContextSubmitDataBuffers(Air14NativeVideoContext, uint32_t, uint32_t *, uint32_t *);
extern Air14NativeVideoResource IOAccelVideoContextGetDataBufferResource(Air14NativeVideoContext, uint32_t);
extern const void *IOAccelResourceGetDataBytes(Air14NativeVideoResource);
extern uint64_t IOAccelResourceGetDataSize(Air14NativeVideoResource);

enum {
    sidebandBytes = AIR14_MEDIA_SIDEBAND_BYTES,
    commandBytes = AIR14_MEDIA_COMMAND_BYTES,
    fixupStart = AIR14_MEDIA_FIXUP_START,
    fixupEnd = AIR14_MEDIA_FIXUP_END,
    // IntelAccelerator::newContext maps 0x101 to IGAccelVideoContextMedia.
    mediaContextType = 0x101,
    fenceEventBytes = 64,
};
_Static_assert(sizeof(Air14MediaFixup) * AIR14_MEDIA_MAX_FIXUPS <= fixupEnd - fixupStart,
               "Relocations must fit the native sideband");

struct Air14MediaSession {
    io_service_t service;
    void *device;
    void *shared;
    Air14NativeVideoContext context;
    uint32_t *sideband;
    uint32_t accelerator_id;
    const uint8_t *fence_events;
    uint32_t fence_count;
    uint32_t fence;
    int32_t status;
};

static pthread_once_t driver_check = PTHREAD_ONCE_INIT;
static bool supported_driver;

static void check_video_driver(void) {
    static const char kernel[] = "/Library/Extensions/AppleIntelTGLGraphics.kext/Contents/MacOS/AppleIntelTGLGraphics";
    static const uint8_t expected[CC_SHA256_DIGEST_LENGTH] = {
        0x6c, 0x8a, 0xb6, 0xcc, 0xe5, 0x0b, 0x95, 0x29, 0x67, 0x9e, 0xe4, 0xfd, 0xf5, 0xb1, 0xc3, 0x7d,
        0x09, 0x16, 0x77, 0xd9, 0x45, 0x07, 0x6f, 0x41, 0xcb, 0x4b, 0x7f, 0x81, 0x96, 0xc5, 0x14, 0x49,
    };
    if (!air14VideoABIIsExpected()) return;
    const int fd = open(kernel, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    struct stat info;
    if (!fstat(fd, &info) && S_ISREG(info.st_mode) && info.st_size > 0 && info.st_size < 32 * 1024 * 1024) {
        const size_t size = (size_t)info.st_size;
        const void *bytes = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (bytes != MAP_FAILED) {
            uint8_t actual[CC_SHA256_DIGEST_LENGTH];
            supported_driver = CC_SHA256(bytes, (CC_LONG)size, actual) && !memcmp(actual, expected, sizeof(actual));
            munmap((void *)bytes, size);
        }
    }
    close(fd);
}

bool air14_media_abi_supported(void) {
    return !pthread_once(&driver_check, check_video_driver) && supported_driver;
}

static bool device_property(io_registry_entry_t entry, CFStringRef key, uint32_t expected) {
    CFTypeRef value = IORegistryEntrySearchCFProperty(entry, kIOServicePlane, key, kCFAllocatorDefault,
                                                     kIORegistryIterateRecursively | kIORegistryIterateParents);
    uint32_t id = 0;
    if (value && CFGetTypeID(value) == CFDataGetTypeID() && CFDataGetLength(value) == sizeof(id))
        CFDataGetBytes(value, CFRangeMake(0, sizeof(id)), (uint8_t *)&id);
    if (value) CFRelease(value);
    return id == expected;
}

static bool supported_accelerator(io_service_t service) {
    return IOObjectConformsTo(service, "IntelAccelerator") &&
           device_property(service, CFSTR("vendor-id"), 0x8086) &&
           device_property(service, CFSTR("device-id"), 0xa7a0);
}

uint64_t air14_media_find_registry_id(uint64_t requested_id) {
    CFMutableDictionaryRef match = requested_id ? IORegistryEntryIDMatching(requested_id) :
                                                  IOServiceMatching("IntelAccelerator");
    if (!match) return 0;
    io_iterator_t candidates = IO_OBJECT_NULL;
    if (IOServiceGetMatchingServices(kIOMainPortDefault, match, &candidates) != KERN_SUCCESS) return 0;
    uint64_t selected_id = 0;
    io_service_t service;
    while ((service = IOIteratorNext(candidates))) {
        uint64_t candidate_id = 0;
        const bool matched = supported_accelerator(service) &&
                             IORegistryEntryGetRegistryEntryID(service, &candidate_id) == KERN_SUCCESS;
        IOObjectRelease(service);
        if (!matched || !candidate_id) continue;
        if (selected_id && selected_id != candidate_id) {
            selected_id = 0;
            break;
        }
        selected_id = candidate_id;
    }
    IOObjectRelease(candidates);
    return selected_id;
}

static int submit(Air14NativeVideoContext context) {
    uint32_t flags = 0, error = 0;
    const int status = IOAccelVideoContextSubmitDataBuffers(context, 0, &flags, &error);
    if (status) return status;
    if ((flags & 0x20000000U) || error) {
        fprintf(stderr, "owned_media_submit flags=%#x error=%#x\n", flags, error);
        return kIOReturnIOError;
    }
    return 0;
}

static void initialize_sideband(Air14MediaSession *session) {
    memset(session->sideband, 0, sidebandBytes);
    session->sideband[0] = 0x7ffc;
    session->sideband[1] = 0x7fffc;
    session->sideband[4] = 0x20100;
    session->sideband[6] = 0x200;
}

static int initialize_context(Air14MediaSession *session) {
    void *sideband = NULL;
    uint64_t size = 0;
    int status = IOAccelVideoContextGetSidebandBuffer(session->context, &sideband, &size);
    if (status || !sideband || size != sidebandBytes) {
        fputs("owned_media_open_stage=sideband\n", stderr);
        return status ? status : kIOReturnBadMedia;
    }
    session->sideband = sideband;
    initialize_sideband(session);
    status = submit(session->context);
    if (status) {
        fputs("owned_media_open_stage=configure\n", stderr);
        return status;
    }

    void *fence_states = NULL, *events = NULL;
    uint64_t state_bytes = 0, event_bytes = 0;
    status = IOAccelVideoContextGetFenceBuffer(session->context, &fence_states, &state_bytes, &events, &event_bytes);
    if (status || !fence_states || !events || event_bytes < 2 * fenceEventBytes ||
        event_bytes > 4 * 1024 * 1024 || (event_bytes % fenceEventBytes) ||
        state_bytes / 16 < event_bytes / fenceEventBytes) {
        fputs("owned_media_open_stage=fence_buffers\n", stderr);
        return status ? status : kIOReturnBadMedia;
    }
    session->fence_events = events;
    session->fence_count = (uint32_t)(event_bytes / fenceEventBytes);

    size_t id_bytes = sizeof(session->accelerator_id);
    const io_connect_t connection = IOAccelVideoContextGetConnect(session->context);
    if (!connection) return kIOReturnNotOpen;
    status = IOConnectCallStructMethod(connection, 256, NULL, 0, &session->accelerator_id, &id_bytes);
    if (status || id_bytes != sizeof(session->accelerator_id)) {
        fputs("owned_media_open_stage=accelerator_id\n", stderr);
        return status ? status : kIOReturnBadMedia;
    }
    return 0;
}

int air14_media_open(Air14MediaSession **out, uint64_t registry_id) {
    if (!out || !registry_id) return kIOReturnBadArgument;
    *out = NULL;
    if (!air14_media_abi_supported()) return kIOReturnUnsupported;
    io_service_t accelerator = IOServiceGetMatchingService(kIOMainPortDefault, IORegistryEntryIDMatching(registry_id));
    if (!accelerator) return kIOReturnNotFound;
    if (!supported_accelerator(accelerator)) {
        IOObjectRelease(accelerator);
        return kIOReturnUnsupported;
    }

    Air14MediaSession *session = calloc(1, sizeof(*session));
    if (!session) {
        IOObjectRelease(accelerator);
        return kIOReturnNoMemory;
    }
    session->service = accelerator;
    session->device = IOAccelDeviceCreateWithAPIProperty(session->service, "GVA");
    if (session->device) session->shared = IOAccelSharedCreate(session->device);
    if (session->shared) session->context = IOAccelContextCreate(session->shared, mediaContextType);
    if (!session->context) fprintf(stderr, "owned_media_open_stage=%s\n",
            session->shared ? "video_context" : session->device ? "shared_context" : "device");
    const int status = session->context ? initialize_context(session) : kIOReturnNotOpen;
    if (status) {
        air14_media_close(&session);
        return status;
    }
    *out = session;
    return 0;
}

void air14_media_close(Air14MediaSession **session) {
    if (!session || !*session) return;
    Air14MediaSession *state = *session;
    if (state->context) IOAccelVideoContextRelease(state->context);
    if (state->shared) IOAccelSharedRelease(state->shared);
    if (state->device) IOAccelDeviceRelease(state->device);
    if (state->service) IOObjectRelease(state->service);
    free(state);
    *session = NULL;
}

void *air14_media_shared(const Air14MediaSession *session) {
    return session->shared;
}

uint32_t air14_media_accelerator_id(const Air14MediaSession *session) {
    return session->accelerator_id;
}

static int submit_page(Air14MediaSession *session, const uint32_t *words, unsigned count,
                       const Air14MediaFixup *fixups, unsigned fixup_count) {
    Air14NativeVideoResource command = IOAccelVideoContextGetDataBufferResource(session->context, 0);
    if (!command || IOAccelResourceGetDataSize(command) < commandBytes) {
        const int status = IOAccelVideoContextRequestDataBuffer(session->context, 0, commandBytes);
        if (status) return status;
        command = IOAccelVideoContextGetDataBufferResource(session->context, 0);
    }
    bool has_client = false;
    const uint32_t command_id = air14VideoResourceID(command, &has_client);
    uint32_t *mapping = command ? (uint32_t *)IOAccelResourceGetDataBytes(command) : NULL;
    if (!mapping || !has_client || !command_id || command_id > UINT16_MAX ||
        IOAccelResourceGetDataSize(command) < commandBytes) {
        fprintf(stderr, "owned_media_command_buffer mapped=%d client=%d id=%u capacity=%llu\n",
                mapping != NULL, has_client, command_id, (unsigned long long)(command ? IOAccelResourceGetDataSize(command) : 0));
        return kIOReturnBadMedia;
    }

    memset(mapping, 0, commandBytes);
    memcpy(mapping, words, count * sizeof(*words));
    initialize_sideband(session);
    session->sideband[2] = 0x40a;
    session->sideband[6] = 0x30000;
    session->sideband[8] = command_id;
    session->sideband[9] = 0x04008200;
    if (fixup_count) memcpy(session->sideband + fixupStart / 4, fixups, fixup_count * sizeof(*fixups));
    session->sideband[0x1024 / 4] = 0x38000;
    session->sideband[0x1028 / 4] = count;
    session->sideband[0x102c / 4] = session->fence;
    session->sideband[0x1030 / 4] = 0x200;
    session->sideband[0x1034 / 4] = commandBytes / 4;
    IOAccelVideoContextSetDataBufferClassUsedBytes(session->context, 0, commandBytes);
    return submit(session->context);
}

static int wait_for_fence(Air14MediaSession *session) {
    const uint8_t *event = session->fence_events + (size_t)session->fence * fenceEventBytes;
    const struct timespec delay = {.tv_nsec = 1000000};
    const uint64_t expires = clock_gettime_nsec_np(CLOCK_MONOTONIC) + 2 * UINT64_C(1000000000);
    do {
        if (IOAccelDeviceTestEvent(session->device, event))
            return IOAccelVideoContextFinishFenceEvent(session->context, session->fence);
        nanosleep(&delay, NULL);
    } while (clock_gettime_nsec_np(CLOCK_MONOTONIC) < expires);
    return kIOReturnTimeout;
}

int air14_media_submit(Air14MediaSession *session, const uint32_t *words, unsigned count,
                        const Air14MediaFixup *fixups, unsigned fixup_count) {
    if (!session || !words || !count || count > AIR14_MEDIA_PAGE_WORDS || words[count - 1] != 0x05000000 ||
        fixup_count > AIR14_MEDIA_MAX_FIXUPS || (fixup_count && !fixups))
        return kIOReturnBadArgument;
    if (session->status) return session->status;
    for (unsigned i = 0; i < fixup_count; ++i) {
        const Air14MediaFixup *fixup = &fixups[i];
        const unsigned location = (fixup->location >> 5) & 0xfffffU;
        if (!location || location >= count - 1 || !fixup->resource_id || fixup->reserved[0] || fixup->reserved[1])
            return kIOReturnBadArgument;
    }
    static const uint32_t fence[] = {0x13000082, 0, 0, 0, 0, 0x05000000};
    session->fence = (session->fence + 1) % session->fence_count;
    int status = submit_page(session, words, count, fixups, fixup_count);
    if (!status) status = submit_page(session, fence, sizeof(fence) / sizeof(*fence), NULL, 0);
    if (!status) status = wait_for_fence(session);
    session->status = status;
    return status;
}
