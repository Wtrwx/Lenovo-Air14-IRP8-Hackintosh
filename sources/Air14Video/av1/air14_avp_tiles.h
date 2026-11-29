#ifndef AIR14_AVP_TILES_H
#define AIR14_AVP_TILES_H

#include "air14_av1.h"

enum { AIR14_AVP_MAX_TILES = 128 };

typedef struct {
    uint32_t coding[6];
    uint32_t object[3];
} Air14AVPTilePacket;

// Build single-pipe AVP_TILE_CODING and AVP_BSD_OBJECT for each tile in a
// regular AV1 frame. Each packet follows the frame state in its own batch.
// The shared bitstream buffer must be bound at a page-aligned GPU address.
int air14_avp_write_tiles(const Air14AV1Picture *, Air14AVPTilePacket *, size_t packet_capacity,
                         uint8_t *bitstream, size_t bitstream_capacity, size_t *bitstream_used);

#endif
