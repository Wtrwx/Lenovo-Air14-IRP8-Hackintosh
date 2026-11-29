#include "air14_avp_cdf.h"

#include <errno.h>
#include <string.h>

typedef struct {
    unsigned entries_per_line;
    unsigned entries;
    unsigned first_line;
    size_t source_bytes;
    const void *source[4];
} Air14CdfSyntax;

#include "intel_avp_cdf.inc"

int air14_avp_default_cdf(uint8_t base_q_index, void *destination, size_t capacity) {
    if (!destination || capacity < AIR14_AVP_CDF_ALLOCATION) return -EINVAL;
    unsigned bank = 0;
    bank += base_q_index > 20;
    bank += base_q_index > 60;
    bank += base_q_index > 120;

    uint8_t *const output = destination;
    memset(output, 0, AIR14_AVP_CDF_ALLOCATION);
    for (size_t i = 0; i < sizeof(cdf_layout) / sizeof(*cdf_layout); ++i) {
        const Air14CdfSyntax *syntax = &cdf_layout[i];
        const size_t line_bytes = syntax->entries_per_line * sizeof(uint16_t);
        const size_t source_bytes = syntax->entries * sizeof(uint16_t);
        size_t offset = syntax->first_line * 64;
        if (source_bytes > syntax->source_bytes) return -EINVAL;
        const uint8_t *source = syntax->source[bank];
        for (size_t copied = 0; copied < source_bytes; copied += line_bytes, offset += 64) {
            const size_t remaining = source_bytes - copied;
            const size_t count = remaining < line_bytes ? remaining : line_bytes;
            if (offset + count > AIR14_AVP_CDF_BYTES) return -EINVAL;
            memcpy(output + offset, source + copied, count);
        }
    }
    return 0;
}
