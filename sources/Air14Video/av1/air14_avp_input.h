#ifndef AIR14_AVP_INPUT_H
#define AIR14_AVP_INPUT_H

#include <stdbool.h>
#include "air14_avp_job.h"

typedef struct Air14AVPInput Air14AVPInput;
typedef struct Air14AVPStream Air14AVPStream;

typedef struct {
    Air14AVPJob job;
    const Air14AVPTilePacket *tiles;
    unsigned tile_count;
    const uint8_t *bitstream;
    size_t bitstream_bytes;
    unsigned base_q;
    bool full_range;
    int64_t timestamp;
    unsigned show;
    unsigned new_sequence;
    int displayed_slot; // -1 for a coded picture
} Air14AVPInputPicture;

int air14_avp_stream_open(Air14AVPStream **);
// Consume a packet made of complete OBUs. Drain picture events before
// feeding the next packet. The caller retains ownership of the packet.
int air14_avp_stream_feed(Air14AVPStream *, const Dav1dData *);
int air14_avp_stream_next(Air14AVPStream *, const Air14AVPInputPicture **);
int air14_avp_stream_finish(Air14AVPStream *);
void air14_avp_stream_close(Air14AVPStream **);

int air14_avp_input_open(Air14AVPInput **, const char *path);
// The picture remains valid until the next call or close. Return 1 for a
// picture, 0 at EOF, or a negative error for malformed or unsupported input.
int air14_avp_input_next(Air14AVPInput *, const Air14AVPInputPicture **);
void air14_avp_input_close(Air14AVPInput **);

#endif
