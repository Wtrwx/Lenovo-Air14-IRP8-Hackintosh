#ifndef AIR14_AVP_DECODER_H
#define AIR14_AVP_DECODER_H

#include "air14_avp_input.h"
#include <IOSurface/IOSurfaceRef.h>

typedef struct Air14AVPDecoder Air14AVPDecoder;

OSType air14_avp_pixel_format(bool high_depth, bool full_range);
int air14_avp_decoder_open(Air14AVPDecoder **, uint64_t registry_id);
// Shown pictures return an IOSurface owned by the caller. Decoded hidden
// references succeed with a NULL output. A decode error latches until close.
int air14_avp_decoder_decode(Air14AVPDecoder *, const Air14AVPInputPicture *, IOSurfaceRef *);
void air14_avp_decoder_close(Air14AVPDecoder **);

#endif
