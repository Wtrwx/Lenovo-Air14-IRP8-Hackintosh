#ifndef AIR14_MEDIA_SESSION_H
#define AIR14_MEDIA_SESSION_H

#include "../native_video_submit.h"

typedef struct Air14MediaSession Air14MediaSession;

enum {
    AIR14_MEDIA_PAGE_WORDS = 1024,
    AIR14_MEDIA_MAX_FIXUPS = 200,
    AIR14_MEDIA_COMMAND_BYTES = 0x3008,
    AIR14_MEDIA_SIDEBAND_BYTES = 0x20000,
    AIR14_MEDIA_FIXUP_START = 0x30,
    AIR14_MEDIA_FIXUP_END = 0x1024,
};
typedef struct {
    uint32_t location;
    uint32_t resource_id;
    uint32_t offset;
    uint32_t reserved[2];
} Air14MediaFixup;

bool air14_media_abi_supported(void);
uint64_t air14_media_find_registry_id(uint64_t requested_id);
int air14_media_open(Air14MediaSession **, uint64_t registry_id);
void air14_media_close(Air14MediaSession **);
void *air14_media_shared(const Air14MediaSession *);
uint32_t air14_media_accelerator_id(const Air14MediaSession *);
int air14_media_submit(Air14MediaSession *, const uint32_t *words, unsigned count,
                        const Air14MediaFixup *, unsigned fixup_count);

#endif
