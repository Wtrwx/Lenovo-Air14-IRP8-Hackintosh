#ifndef AIR14_AVP_BATCH_H
#define AIR14_AVP_BATCH_H

#include <stdint.h>

enum { AIR14_AVP_BATCH_DWORDS = 392, AIR14_AVP_MAX_BINDINGS = 56, AIR14_AVP_DPB_SLOTS = 8 };
#define AIR14_AVP_ABSENT_OFFSET UINT32_MAX

typedef enum {
    AIR14_AVP_OUTPUT,
    AIR14_AVP_INTRA_BC,
    AIR14_AVP_WORKSPACE,
    AIR14_AVP_REFERENCE_SURFACE,
    AIR14_AVP_REFERENCE_CDF,
    AIR14_AVP_REFERENCE_MOTION,
    AIR14_AVP_CURRENT_MOTION,
    AIR14_AVP_REFERENCE_SEGMENT_MAP,
} Air14AVPBuffer;

typedef struct {
    unsigned word;
    Air14AVPBuffer buffer;
    uint32_t offset;
    uint32_t bytes;
    int written;
    unsigned reference_slot;
} Air14AVPBinding;

typedef struct {
    uint32_t words[AIR14_AVP_BATCH_DWORDS];
    unsigned dwords;
    Air14AVPBinding bindings[AIR14_AVP_MAX_BINDINGS];
    unsigned binding_count;
    uint32_t workspace_bytes;
    uint32_t bitstream_offset;
    uint32_t cdf_offset;
    uint32_t updated_cdf_offset;
    uint32_t motion_offset;
    unsigned pipe_word;
    unsigned refresh_slots;
    unsigned inter;
} Air14AVPJob;

#endif
