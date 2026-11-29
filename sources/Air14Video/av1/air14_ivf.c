#include "air14_ivf.h"

#include <errno.h>
#include <string.h>

static uint64_t little_endian(const uint8_t *bytes, unsigned count) {
    uint64_t value = 0;
    for (unsigned i = 0; i < count; ++i) value |= (uint64_t)bytes[i] << (8 * i);
    return value;
}

int air14_ivf_read_header(FILE *input) {
    uint8_t header[32];
    if (!input) return DAV1D_ERR(EINVAL);
    if (fread(header, 1, sizeof(header), input) != sizeof(header))
        return DAV1D_ERR(ferror(input) ? EIO : EINVAL);
    if (memcmp(header, "DKIF\0\0\x20\0AV01", 12)) return DAV1D_ERR(EINVAL);
    return 0;
}

int air14_ivf_read_packet(FILE *input, Dav1dData *packet) {
    if (!input || !packet || packet->ref) return DAV1D_ERR(EINVAL);
    uint8_t header[12];
    const size_t read = fread(header, 1, sizeof(header), input);
    if (!read) return ferror(input) ? DAV1D_ERR(EIO) : 0;
    if (read != sizeof(header)) return DAV1D_ERR(ferror(input) ? EIO : EINVAL);
    const size_t size = (size_t)little_endian(header, 4);
    const uint64_t timestamp = little_endian(header + 4, 8);
    if (!size || size > 64 * 1024 * 1024 || timestamp > INT64_MAX) return DAV1D_ERR(EINVAL);
    uint8_t *bytes = dav1d_data_create(packet, size);
    if (!bytes) return DAV1D_ERR(ENOMEM);
    if (fread(bytes, 1, size, input) != size) {
        dav1d_data_unref(packet);
        return DAV1D_ERR(ferror(input) ? EIO : EINVAL);
    }
    packet->m.timestamp = (int64_t)timestamp;
    return 1;
}
