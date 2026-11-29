#include "native_video_submit.h"

#include <dlfcn.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <mach-o/loader.h>
#include <string.h>
#include <sys/sysctl.h>

extern uint32_t IOAccelVideoContextGetDataBufferClassCount(Air14NativeVideoContext);
extern Air14NativeVideoResource IOAccelVideoContextGetDataBufferResource(Air14NativeVideoContext, uint32_t);
extern const void *IOAccelResourceGetDataBytes(Air14NativeVideoResource);
extern uint64_t IOAccelResourceGetDataSize(Air14NativeVideoResource);
extern Air14NativeVideoResource IOAccelResourceCreate(void *, const void *, size_t);
extern const void *IOAccelResourceGetClientShared(Air14NativeVideoResource, void **);

static bool readOwn(const void *address, void *out, size_t count) {
    mach_vm_size_t copied = 0;
    return mach_vm_read_overwrite(mach_task_self(), (mach_vm_address_t)address, count,
                                 (mach_vm_address_t)out, &copied) == KERN_SUCCESS &&
           copied == count;
}

bool air14VideoABIIsExpected(void) {
    static const unsigned char expectedUUID[] = {
        0x73, 0xdf, 0xba, 0x90, 0x2f, 0x9a, 0x35, 0x49,
        0x90, 0x3c, 0x50, 0x7f, 0x23, 0x18, 0xe0, 0x01,
    };
    char build[32] = {0};
    size_t buildSize = sizeof(build);
    Dl_info info;
    if (sysctlbyname("kern.osversion", build, &buildSize, NULL, 0) != 0 ||
        strcmp(build, "25G332") ||
        !dladdr((const void *)IOAccelVideoContextGetDataBufferResource, &info)) return false;

    struct mach_header_64 header;
    if (!readOwn(info.dli_fbase, &header, sizeof(header)) || header.magic != MH_MAGIC_64 ||
        header.cputype != CPU_TYPE_X86_64 || header.sizeofcmds > 64 * 1024) return false;
    const uint8_t *cursor = (const uint8_t *)info.dli_fbase + sizeof(header);
    size_t remaining = header.sizeofcmds;
    for (uint32_t i = 0; i < header.ncmds; ++i) {
        struct load_command command;
        if (remaining < sizeof(command) || !readOwn(cursor, &command, sizeof(command)) ||
            command.cmdsize < sizeof(command) || command.cmdsize > remaining) return false;
        if (command.cmd == LC_UUID) {
            struct uuid_command uuid;
            return command.cmdsize == sizeof(uuid) && readOwn(cursor, &uuid, sizeof(uuid)) &&
                   memcmp(uuid.uuid, expectedUUID, sizeof(expectedUUID)) == 0;
        }
        cursor += command.cmdsize;
        remaining -= command.cmdsize;
    }
    return false;
}

bool air14ReadVideoBuffers(Air14NativeVideoContext context,
                           Air14VideoBuffer buffers[AIR14_VIDEO_BUFFER_CLASSES],
                           uint32_t *count) {
    // Native SetDataBufferClassUsedBytes stores a qword per class in this video
    // context. The native selector-2 caller serializes that same array.
    const size_t usedBytesOffset = 0xa8;
    if (!context) return false;
    const uint32_t classes = IOAccelVideoContextGetDataBufferClassCount(context);
    if (classes == 0 || classes > AIR14_VIDEO_BUFFER_CLASSES) return false;
    uint64_t used[AIR14_VIDEO_BUFFER_CLASSES];
    if (!readOwn((const uint8_t *)context + usedBytesOffset, used, classes * sizeof(*used)))
        return false;

    for (uint32_t i = 0; i < classes; ++i) {
        buffers[i] = (Air14VideoBuffer){.usedBytes = used[i]};
        Air14NativeVideoResource resource = IOAccelVideoContextGetDataBufferResource(context, i);
        if (!resource) {
            if (used[i]) return false;
            continue;
        }
        const uint64_t capacity = IOAccelResourceGetDataSize(resource);
        const void *address = IOAccelResourceGetDataBytes(resource);
        if (used[i] > capacity || (used[i] && !address)) return false;
        buffers[i].address = address;
        buffers[i].capacityBytes = capacity;
    }
    *count = classes;
    return true;
}

Air14NativeVideoResource air14CreateLinearVideoResource(void *shared, uint32_t bytes) {
    // Linear descriptor used by the Intel video driver on macOS 25G332.
    uint8_t descriptor[0xec8] = {0};
    const uint32_t shape = 0x00010001, mapping = 0x01000101;
    const uint16_t width = bytes;
    const uint64_t size = bytes;
    memcpy(descriptor + 0x08, &width, sizeof(width));
    memcpy(descriptor + 0x0a, &shape, sizeof(shape));
    memcpy(descriptor + 0x18, &size, sizeof(size));
    memcpy(descriptor + 0x20, &mapping, sizeof(mapping));
    memcpy(descriptor + 0x58, &size, sizeof(size));
    return IOAccelResourceCreate(shared, descriptor, sizeof(descriptor));
}

uint32_t air14VideoResourceID(Air14NativeVideoResource resource, bool *hasClientState) {
    if (!hasClientState) return 0;
    *hasClientState = false;
    if (!resource) return 0;
    void *clientState = NULL;
    const uint8_t *client = IOAccelResourceGetClientShared(resource, &clientState);
    uint32_t id = 0;
    if (client) readOwn(client + 0x100, &id, sizeof(id));
    *hasClientState = clientState != NULL;
    return id;
}
