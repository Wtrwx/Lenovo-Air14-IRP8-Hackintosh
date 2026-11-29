#ifndef AIR14_AVP_VIDEOTOOLBOX_H
#define AIR14_AVP_VIDEOTOOLBOX_H

#include <stdbool.h>
#include <VideoToolbox/VideoToolbox.h>

#ifdef __cplusplus
extern "C" {
#endif

// Pass zero to select the supported Intel accelerator on this machine.
bool air14_avp_register_videotoolbox_decoder(uint64_t registry_id);

// Register the Air14 decoder in this process and choose it for one AV1 session.
// The caller owns the returned decoder specification.
CFMutableDictionaryRef air14_avp_local_decoder_spec(uint64_t registry_id, CFDictionaryRef base);

#ifdef __cplusplus
}
#endif

#endif
