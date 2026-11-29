#ifndef AIR14_AV1_H
#define AIR14_AV1_H

#include <dav1d/dav1d.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Air14AV1Parser Air14AV1Parser;

typedef struct Air14AV1Tile {
    const uint8_t *data;
    size_t size;
    unsigned column;
    unsigned row;
    unsigned group;
    unsigned index_in_group;
    int last_in_group;
} Air14AV1Tile;

typedef struct Air14AV1Picture {
    const Dav1dSequenceHeader *sequence;
    const Dav1dFrameHeader *frame;
    // The eight DPB slots before applying this picture's refresh flags.
    const Dav1dFrameHeader *references[8];
    const unsigned *reference_order_hints[8];
    uint8_t reference_segment_maps[8];
    const Air14AV1Tile *tiles;
    size_t tile_count;
    // Presentation-only events for show_existing_frame have no compressed tiles.
    const Dav1dFrameHeader *displayed_reference;
    const Dav1dDataProps *input;
    const Dav1dContentLightLevel *content_light;
    const Dav1dMasteringDisplay *mastering_display;
    const Dav1dITUTT35 *itut_t35;
    size_t itut_t35_count;
    int new_sequence;
} Air14AV1Picture;

// The sink must copy any state or bytes it needs after returning. Return zero
// to apply the parsed frame's reference updates, or a negative error to stop.
typedef int (*Air14AV1PictureSink)(void *, const Air14AV1Picture *);

DAV1D_API int air14_av1_open(Air14AV1Parser **, Air14AV1PictureSink, void *);
// Input ownership remains with the caller. Each packet must contain complete OBUs.
DAV1D_API int air14_av1_feed(Air14AV1Parser *, const Dav1dData *);
DAV1D_API int air14_av1_finish(Air14AV1Parser *);
DAV1D_API void air14_av1_reset(Air14AV1Parser *);
DAV1D_API void air14_av1_close(Air14AV1Parser **);
int air14_av1_primary_segment_map(const Air14AV1Picture *);

#ifdef __cplusplus
}
#endif

#endif
