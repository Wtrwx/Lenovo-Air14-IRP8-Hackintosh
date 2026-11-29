#ifndef AIR14_VDENC_BATCH_H
#define AIR14_VDENC_BATCH_H

#include "../av1/air14_media_session.h"

typedef struct {
    uint32_t words[AIR14_MEDIA_PAGE_WORDS];
    Air14MediaFixup fixups[AIR14_MEDIA_MAX_FIXUPS];
    unsigned command_words;
    unsigned fixup_count;
} Air14VDEncBatch;

#ifdef __cplusplus
extern "C" {
#endif

// Extend the AVC VDEnc address and walker packets in a complete Gen12 video
// batch. Operates on a separate command page before the kernel relocates it.
// A failed conversion leaves destination untouched.
int air14_vdenc_expand_avc(const uint32_t *words, unsigned count, unsigned width, unsigned height,
                          const Air14MediaFixup *fixups, unsigned fixup_count, Air14VDEncBatch *destination);

// Update both native class-0 buffers together after verifying their format.
int air14_vdenc_prepare_native(uint32_t *commands, size_t command_bytes, uint32_t *sideband,
                              size_t sideband_bytes, unsigned width, unsigned height);

#ifdef __cplusplus
}
#endif

#endif
