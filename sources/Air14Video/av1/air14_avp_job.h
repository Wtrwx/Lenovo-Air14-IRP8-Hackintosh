#ifndef AIR14_AVP_JOB_H
#define AIR14_AVP_JOB_H

#include "air14_avp_batch.h"
#include "air14_avp_picture.h"
#include "air14_avp_tiles.h"

typedef struct {
    uint32_t stride;
    uint32_t chroma_y;
    uint32_t bytes;
    uint32_t address_attributes;
} Air14AVPSurface;

Air14AVPSurface air14_avp_surface_layout(const Dav1dFrameHeader *, unsigned hbd);
int air14_avp_initialize_workspace(const Air14AVPJob *, unsigned base_q,
                                   const uint8_t *bitstream, size_t bitstream_bytes,
                                   uint8_t *workspace, size_t capacity);

// Source and output bindings belong to one native video context. Workspace
// addresses are offsets in a page-aligned linear resource of workspace_bytes.
// The same workspace must be shared by every tile of this picture.
int air14_avp_build_tile(const Air14AV1Picture *, const Air14AVPTilePacket *, size_t bitstream_bytes,
                         const Air14AVPSurface *, const Air14AVPSurface *intra_bc,
                         const Air14AVPSurface reference_surfaces[AIR14_AVP_DPB_SLOTS],
                         uint32_t workspace_attributes, Air14AVPJob *);

#endif
