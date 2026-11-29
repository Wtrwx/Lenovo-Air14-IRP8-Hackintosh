#ifndef AIR14_AVP_PICTURE_H
#define AIR14_AVP_PICTURE_H

#include "air14_av1.h"

typedef struct {
    uint32_t pipe_mode[6];
    uint32_t picture[51];
    uint32_t inter_pred[15];
    uint32_t segment[DAV1D_MAX_SEGMENTS][4];
    uint32_t inloop_filter[15];
    uint8_t ref_slots[DAV1D_REFS_PER_FRAME];
    int primary_cdf_slot;
    int segment_map_slot;
    unsigned segment_count;
    uint8_t inter;
} Air14AVPPicturePackets;

// Frame-level Gen12 AVP state for Main-profile intra and inter pictures.
// The transport supplies the surface state, CDF tables and GPU resources.
int air14_avp_write_picture(const Air14AV1Picture *, Air14AVPPicturePackets *);

#endif
