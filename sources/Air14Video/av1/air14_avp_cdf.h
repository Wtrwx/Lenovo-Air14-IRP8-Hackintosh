#ifndef AIR14_AVP_CDF_H
#define AIR14_AVP_CDF_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { AIR14_AVP_CDF_BYTES = 236 * 64, AIR14_AVP_CDF_ALLOCATION = 4 * 4096 };

// Fill a complete, zero-padded Intel Gen12 AVP default CDF allocation.
// References updated by the video engine use the same hardware layout.
int air14_avp_default_cdf(uint8_t base_q_index, void *destination, size_t capacity);

#ifdef __cplusplus
}
#endif

#endif
