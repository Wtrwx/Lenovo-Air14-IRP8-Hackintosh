#include "air14_avp_tiles.h"

#include <errno.h>
#include <stdbool.h>
#include <string.h>

static bool valid_axis(const uint16_t *starts, unsigned count, unsigned end, unsigned max) {
    if (starts[0] || starts[count] != end) return false;
    for (unsigned i = 0; i < count; ++i) {
        if (starts[i + 1] <= starts[i] || (unsigned)(starts[i + 1] - starts[i]) > max)
            return false;
    }
    return true;
}

int air14_avp_write_tiles(const Air14AV1Picture *picture, Air14AVPTilePacket *packets, size_t packet_capacity,
                         uint8_t *bitstream, size_t bitstream_capacity, size_t *bitstream_used) {
    if (!picture || picture->displayed_reference || !picture->frame || !picture->sequence || !picture->tiles ||
        !packets || !bitstream || !bitstream_used)
        return DAV1D_ERR(EINVAL);
    const Dav1dFrameHeader *frame = picture->frame;
    const unsigned cols = frame->tiling.cols, rows = frame->tiling.rows;
    const unsigned tile_count = cols * rows;
    if (frame->show_existing_frame || !cols || cols > 16 || !rows || rows > DAV1D_MAX_TILE_ROWS ||
        tile_count != picture->tile_count || tile_count > AIR14_AVP_MAX_TILES || tile_count > packet_capacity ||
        (frame->refresh_context && frame->tiling.update >= tile_count) ||
        frame->width[0] < 8 || frame->width[0] > 16384 || frame->height < 8 || frame->height > 16384)
        return DAV1D_ERR(EINVAL);
    const unsigned sb = picture->sequence->sb128 ? 128 : 64;
    const unsigned sb_width = ((unsigned)frame->width[0] + sb - 1) / sb;
    const unsigned sb_height = ((unsigned)frame->height + sb - 1) / sb;
    const uint16_t *column = frame->tiling.col_start_sb, *row = frame->tiling.row_start_sb;
    if (!valid_axis(column, cols, sb_width, 4096 / sb) || !valid_axis(row, rows, sb_height, 256))
        return DAV1D_ERR(EINVAL);

    size_t total = 0;
    unsigned group = 0, group_index = 0;
    for (unsigned i = 0; i < tile_count; ++i) {
        const Air14AV1Tile *tile = &picture->tiles[i];
        if (tile->column != i % cols || tile->row != i / cols || tile->group != group ||
            tile->index_in_group != group_index || !tile->data || !tile->size ||
            tile->size > UINT32_MAX - total || tile->size > bitstream_capacity - total)
            return DAV1D_ERR(EINVAL);
        total += tile->size;
        if (tile->last_in_group) {
            ++group;
            group_index = 0;
        } else {
            ++group_index;
        }
    }
    if (group_index) return DAV1D_ERR(EINVAL);

    size_t offset = 0;
    for (unsigned i = 0; i < tile_count; ++i) {
        const Air14AV1Tile *tile = &picture->tiles[i];
        const unsigned x = tile->column, y = tile->row;
        const unsigned width_minus_one = column[x + 1] - column[x] - 1;
        const unsigned height_minus_one = row[y + 1] - row[y] - 1;
        const bool write_context = !frame->disable_cdf_update && frame->refresh_context &&
                                   i == frame->tiling.update;
        const uint32_t flags = (uint32_t)!write_context << 31 |
                               (uint32_t)!!frame->disable_cdf_update << 30 |
                               (uint32_t)(i + 1 == tile_count) << 29 |
                               (uint32_t)!!tile->last_in_group << 28 |
                               (uint32_t)(tile->index_in_group == 0) << 27 |
                               (uint32_t)(x + 1 == cols) << 26 |
                               (uint32_t)(y + 1 == rows) << 25;
        packets[i] = (Air14AVPTilePacket){
            .coding = {
                0x71950004, (tile->group << 24) | (tile->index_in_group << 12) | i,
                ((uint32_t)row[y] << 16) | column[x],
                (height_minus_one << 16) | width_minus_one, flags,
                ((rows - 1) << 22) | ((cols - 1) << 12),
            },
            .object = {0x71a00001, (uint32_t)tile->size, (uint32_t)offset},
        };
        memcpy(bitstream + offset, tile->data, tile->size);
        offset += tile->size;
    }
    *bitstream_used = total;
    return 0;
}
