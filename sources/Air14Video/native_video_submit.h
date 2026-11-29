#ifndef AIR14_NATIVE_VIDEO_SUBMIT_H
#define AIR14_NATIVE_VIDEO_SUBMIT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { AIR14_VIDEO_BUFFER_CLASSES = 16 };

typedef void *Air14NativeVideoContext;
typedef void *Air14NativeVideoResource;

// Capture only the private video ABI identified on macOS build 25G332.
typedef struct {
    const void *address;
    uint64_t usedBytes;
    uint64_t capacityBytes;
} Air14VideoBuffer;

bool air14VideoABIIsExpected(void);
bool air14ReadVideoBuffers(Air14NativeVideoContext context,
                           Air14VideoBuffer buffers[AIR14_VIDEO_BUFFER_CLASSES],
                           uint32_t *count);
Air14NativeVideoResource air14CreateLinearVideoResource(void *shared, uint32_t bytes);
uint32_t air14VideoResourceID(Air14NativeVideoResource, bool *hasClientState);

#endif
