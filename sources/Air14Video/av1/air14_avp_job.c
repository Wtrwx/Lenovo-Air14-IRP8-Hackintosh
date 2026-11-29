#include "air14_avp_job.h"
#include "air14_avp_cdf.h"

#include <errno.h>
#include <stdbool.h>
#include <string.h>

enum Sizing { tile_width, frame_width, frame_height, tile_columns, tile_count };

typedef struct {
    unsigned address_word;
    enum Sizing size_by;
    uint8_t lines_per_unit[4];
    uint8_t extra_lines[4];
    bool column_guard_page;
} Scratch;

// Xe-LP AVP_PIPE_BUF_ADDR_STATE offsets and Gen12 cache-line sizing from
// MhwVdboxAvpInterfaceG12::GetAv1BufferSize, with external rowstore buffers.
// Entries are ordered as 8-bit SB64/SB128, then 10-bit SB64/SB128.
static const Scratch scratch[] = {
    {62, tile_width, {2, 4, 2, 4}, {0}, false},                // Bitstream line
    {65, frame_width, {2, 4, 2, 4}, {0}, false},               // Bitstream tile line
    {68, tile_width, {2, 4, 4, 8}, {0}, false},                // Intra prediction line
    {71, frame_width, {2, 4, 4, 8}, {0}, false},               // Intra prediction tile line
    {74, tile_width, {4, 8, 4, 8}, {0}, false},                // Spatial MV line
    {77, frame_width, {4, 8, 4, 8}, {0}, false},               // Spatial MV tile line
    {80, frame_height, {1, 1, 1, 1}, {1, 1, 1, 1}, true},     // Loop restoration column metadata
    {83, tile_columns, {7, 7, 7, 7}, {0}, false},              // Loop restoration Y tile line
    {86, tile_columns, {5, 5, 5, 5}, {0}, false},              // Loop restoration U tile line
    {89, tile_columns, {5, 5, 5, 5}, {0}, false},              // Loop restoration V tile line
    {92, tile_width, {9, 17, 11, 21}, {0}, false},              // Deblocker Y line
    {95, tile_width, {3, 4, 3, 5}, {0}, false},                // Deblocker U line
    {98, tile_width, {3, 4, 3, 5}, {0}, false},                // Deblocker V line
    {101, frame_width, {9, 17, 11, 21}, {0}, false},            // Deblocker Y tile line
    {104, frame_width, {3, 4, 3, 5}, {0}, false},              // Deblocker V tile line
    {107, frame_width, {3, 4, 3, 5}, {0}, false},              // Deblocker U tile line
    {110, frame_height, {8, 16, 10, 20}, {0}, false},          // Deblocker Y tile column
    {113, frame_height, {2, 4, 3, 5}, {0}, false},              // Deblocker U tile column
    {116, frame_height, {2, 4, 3, 5}, {0}, false},              // Deblocker V tile column
    {119, tile_width, {8, 16, 10, 20}, {1, 1, 2, 2}, false},   // CDEF line
    {128, frame_width, {8, 16, 10, 20}, {1, 1, 2, 2}, false},  // CDEF tile line
    {137, frame_height, {8, 16, 10, 20}, {1, 1, 2, 2}, true},   // CDEF tile column
    {140, tile_columns, {1, 1, 1, 1}, {0}, false},              // CDEF tile line metadata
    {143, frame_height, {1, 1, 1, 1}, {1, 1, 1, 1}, true},     // CDEF tile column metadata
    {146, tile_count, {1, 1, 1, 1}, {0}, false},                // CDEF tile corners
    {149, frame_height, {22, 44, 29, 58}, {22, 44, 29, 58}, true},
    {152, frame_height, {8, 16, 10, 20}, {8, 16, 10, 20}, true},
    {155, frame_height, {8, 16, 10, 20}, {8, 16, 10, 20}, true},
    {158, frame_height, {9, 17, 11, 22}, {2, 2, 2, 2}, true},
    {161, frame_height, {5, 9, 6, 12}, {1, 1, 1, 1}, true},
    {164, frame_height, {5, 9, 6, 12}, {1, 1, 1, 1}, true},
};

_Static_assert(AIR14_AVP_BATCH_DWORDS >= 4 + 6 + 6 + 5 * 8 + 188 + 6 + 51 + 15 + 4 * DAV1D_MAX_SEGMENTS + 15 + 6 + 3 + 10,
               "AVP job must fit all reference surface state commands");
_Static_assert(AIR14_AVP_MAX_BINDINGS >= sizeof(scratch) / sizeof(*scratch) + 7 + 16,
               "AVP job must fit required resource bindings");

Air14AVPSurface air14_avp_surface_layout(const Dav1dFrameHeader *frame, unsigned hbd) {
    if (!frame || hbd > 1 || frame->width[1] < 16 || frame->width[1] > 16384 ||
        frame->height < 16 || frame->height > 16384) return (Air14AVPSurface){0};
    const unsigned stride = (((unsigned)frame->width[1] << hbd) + 127) & ~127U;
    const unsigned chroma_y = ((unsigned)frame->height + 31) & ~31U;
    return (Air14AVPSurface){
        .stride = stride, .chroma_y = chroma_y,
        .bytes = stride * (chroma_y + ((unsigned)frame->height + 1) / 2),
        .address_attributes = 0x1a,
    };
}

int air14_avp_initialize_workspace(const Air14AVPJob *job, unsigned base_q,
                                   const uint8_t *bitstream, size_t bitstream_bytes,
                                   uint8_t *workspace, size_t capacity) {
    if (!job || !bitstream || !bitstream_bytes || !workspace || job->workspace_bytes > capacity ||
        job->bitstream_offset >= job->workspace_bytes ||
        bitstream_bytes > job->workspace_bytes - job->bitstream_offset ||
        (job->cdf_offset != AIR14_AVP_ABSENT_OFFSET &&
         (job->cdf_offset > job->bitstream_offset ||
          job->bitstream_offset - job->cdf_offset < AIR14_AVP_CDF_ALLOCATION || base_q > UINT8_MAX)))
        return DAV1D_ERR(EINVAL);
    memset(workspace, 0, job->workspace_bytes);
    if (job->cdf_offset != AIR14_AVP_ABSENT_OFFSET) {
        const int status = air14_avp_default_cdf(base_q, workspace + job->cdf_offset,
                                                 job->workspace_bytes - job->cdf_offset);
        if (status) return status;
    }
    memcpy(workspace + job->bitstream_offset, bitstream, bitstream_bytes);
    return 0;
}

static void append(Air14AVPJob *job, const uint32_t *words, unsigned count) {
    memcpy(job->words + job->dwords, words, count * sizeof(*words));
    job->dwords += count;
}

static void bind(Air14AVPJob *job, unsigned word, Air14AVPBuffer buffer,
                 uint32_t offset, uint32_t bytes, bool written) {
    job->bindings[job->binding_count++] = (Air14AVPBinding){
        .word = word, .buffer = buffer, .offset = offset, .bytes = bytes, .written = written,
    };
}

static void bind_reference(Air14AVPJob *job, unsigned word, Air14AVPBuffer buffer,
                           unsigned slot, uint32_t bytes) {
    bind(job, word, buffer, 0, bytes, false);
    job->bindings[job->binding_count - 1].reference_slot = slot;
}

static uint32_t reserve_linear(Air14AVPJob *job, unsigned word, uint32_t bytes, bool written) {
    const uint32_t offset = job->workspace_bytes;
    bind(job, word, AIR14_AVP_WORKSPACE, offset, bytes, written);
    job->workspace_bytes += (bytes + 4095) & ~4095U;
    return offset;
}

static bool compatible_surface(const Air14AVPSurface *surface, unsigned row_bytes, unsigned height) {
    return surface && surface->stride >= row_bytes && surface->stride <= 0x20000 &&
        surface->chroma_y >= height && surface->chroma_y <= 0x7fff && !(surface->chroma_y & 7) &&
        (uint64_t)(surface->chroma_y + (height + 1) / 2) * surface->stride <= surface->bytes;
}

static void append_surface(Air14AVPJob *job, unsigned surface_id, uint32_t format, const Air14AVPSurface *surface) {
    const uint32_t words[] = {0x71810003, (surface_id << 28) | (surface->stride - 1),
                             format | surface->chroma_y, 0, 0};
    append(job, words, sizeof(words) / sizeof(*words));
}

static uint32_t motion_bytes(unsigned width, unsigned height, bool large_superblock) {
    const unsigned sb = large_superblock ? 128 : 64;
    return ((width + sb - 1) / sb) * ((height + sb - 1) / sb) * (large_superblock ? 1024 : 256);
}

int air14_avp_build_tile(const Air14AV1Picture *picture, const Air14AVPTilePacket *tile,
                         size_t bitstream_bytes, const Air14AVPSurface *surface, const Air14AVPSurface *intra_bc,
                         const Air14AVPSurface reference_surfaces[AIR14_AVP_DPB_SLOTS],
                         uint32_t workspace_attributes, Air14AVPJob *destination) {
    if (!tile || !destination || !bitstream_bytes || bitstream_bytes > 64 * 1024 * 1024 ||
        tile->coding[0] != 0x71950004 || tile->object[0] != 0x71a00001 || !tile->object[1] ||
        tile->object[2] > bitstream_bytes || tile->object[1] > bitstream_bytes - tile->object[2] ||
        (workspace_attributes & ~0x7eU))
        return DAV1D_ERR(EINVAL);
    Air14AVPPicturePackets state;
    const int status = air14_avp_write_picture(picture, &state);
    if (status < 0) return status;
    const Dav1dSequenceHeader *seq = picture->sequence;
    const Dav1dFrameHeader *frame = picture->frame;
    const unsigned row_bytes = (unsigned)frame->width[1] * (seq->hbd ? 2 : 1);
    const unsigned height = (unsigned)frame->height;
    if (!compatible_surface(surface, row_bytes, height) || (state.inter && !reference_surfaces) ||
        (frame->allow_intrabc && !compatible_surface(intra_bc, row_bytes, height)))
        return DAV1D_ERR(EINVAL);

    Air14AVPJob job = {
        .cdf_offset = AIR14_AVP_ABSENT_OFFSET, .updated_cdf_offset = AIR14_AVP_ABSENT_OFFSET,
        .refresh_slots = frame->refresh_frame_flags, .inter = state.inter,
    };
    static const uint32_t begin[] = {0x718a0001, 1, 0, 0x68000100};
    static const uint32_t end[] = {0x718a0001, 0, 4, 0x77800000, 0x00100030, 0x13000002, 0, 0, 0, 0x05000000};
    append(&job, begin, sizeof(begin) / sizeof(*begin));
    append(&job, state.pipe_mode, 6);
    const uint32_t state_format = (seq->hbd ? 13U : 4U) << 27;
    const uint32_t wait = 0x68000100;
    append(&job, &wait, 1);
    append_surface(&job, 0, state_format, surface);
    if (frame->allow_intrabc) append_surface(&job, 14, state_format, intra_bc);
    if (state.inter) {
        append_surface(&job, 6, state_format, surface);
        for (unsigned i = 0; i < DAV1D_REFS_PER_FRAME; ++i) {
            const unsigned slot = state.ref_slots[i];
            const Dav1dFrameHeader *ref = picture->references[slot];
            const Air14AVPSurface *layout = &reference_surfaces[slot];
            if (!compatible_surface(layout, (unsigned)ref->width[1] << seq->hbd, (unsigned)ref->height) ||
                layout->address_attributes != surface->address_attributes)
                return DAV1D_ERR(EINVAL);
            append_surface(&job, 7 + i, state_format, layout);
        }
    }

    // Gen12 AVP defines 188 dwords in the pipe-address command.
    const unsigned pipe = job.dwords;
    job.pipe_word = pipe;
    job.words[pipe] = 0x718200ba;
    job.words[pipe + 20] = surface->address_attributes;
    bind(&job, pipe + 18, AIR14_AVP_OUTPUT, 0, surface->bytes, true);
    if (frame->allow_intrabc) {
        job.words[pipe + 26] = intra_bc->address_attributes;
        bind(&job, pipe + 24, AIR14_AVP_INTRA_BC, 0, intra_bc->bytes, true);
    }
    if (state.inter) {
        job.words[pipe + 17] = surface->address_attributes;
        bind(&job, pipe + 1, AIR14_AVP_OUTPUT, 0, surface->bytes, false);
        for (unsigned i = 0; i < DAV1D_REFS_PER_FRAME; ++i) {
            const unsigned slot = state.ref_slots[i];
            bind_reference(&job, pipe + 3 + 2 * i, AIR14_AVP_REFERENCE_SURFACE, slot,
                           reference_surfaces[slot].bytes);
        }
    }
    job.words[pipe + 29] = workspace_attributes;
    if (state.primary_cdf_slot < 0) {
        job.cdf_offset = reserve_linear(&job, pipe + 27, AIR14_AVP_CDF_ALLOCATION, false);
    } else {
        bind_reference(&job, pipe + 27, AIR14_AVP_REFERENCE_CDF, (unsigned)state.primary_cdf_slot,
                       AIR14_AVP_CDF_ALLOCATION);
    }
    if (frame->refresh_context && !frame->disable_cdf_update) {
        job.words[pipe + 32] = workspace_attributes;
        job.updated_cdf_offset = reserve_linear(&job, pipe + 30, AIR14_AVP_CDF_ALLOCATION, true);
    }

    const unsigned cols = frame->tiling.cols, rows = frame->tiling.rows;
    if (!cols || cols > 16 || !rows || rows > DAV1D_MAX_TILE_ROWS || cols * rows != picture->tile_count ||
        cols * rows > AIR14_AVP_MAX_TILES || seq->sb128 > 1)
        return DAV1D_ERR(EINVAL);
    unsigned largest_tile_width = 0;
    for (unsigned x = 0; x < cols; ++x) {
        const unsigned begin_sb = frame->tiling.col_start_sb[x], end_sb = frame->tiling.col_start_sb[x + 1];
        if (end_sb <= begin_sb || end_sb > 256) return DAV1D_ERR(EINVAL);
        const unsigned width = end_sb - begin_sb;
        if (width > largest_tile_width) largest_tile_width = width;
    }
    const unsigned width_sb = frame->tiling.col_start_sb[cols], height_sb = frame->tiling.row_start_sb[rows];
    if (!height_sb || height_sb > 256) return DAV1D_ERR(EINVAL);
    const unsigned scale[] = {largest_tile_width, width_sb, height_sb, cols, cols * rows};
    const unsigned variant = 2 * seq->hbd + seq->sb128;
    job.words[pipe + 58] = workspace_attributes;
    const uint32_t current_motion_bytes = width_sb * height_sb * (seq->sb128 ? 1024 : 256);
    if (state.segment_map_slot >= 0) {
        job.words[pipe + 35] = workspace_attributes;
        bind_reference(&job, pipe + 33, AIR14_AVP_REFERENCE_SEGMENT_MAP, (unsigned)state.segment_map_slot,
                       current_motion_bytes / 2);
    }
    if (frame->segmentation.enabled && frame->segmentation.update_map) {
        job.words[pipe + 38] = workspace_attributes;
        reserve_linear(&job, pipe + 36, current_motion_bytes / 2, true);
    }
    job.motion_offset = reserve_linear(&job, pipe + 56, current_motion_bytes, true);
    if (state.inter) {
        job.words[pipe + 55] = workspace_attributes;
        bind(&job, pipe + 39, AIR14_AVP_CURRENT_MOTION, job.motion_offset, current_motion_bytes, true);
        for (unsigned i = 0; i < DAV1D_REFS_PER_FRAME; ++i) {
            const unsigned slot = state.ref_slots[i];
            const Dav1dFrameHeader *ref = picture->references[slot];
            const uint32_t bytes = motion_bytes((unsigned)ref->width[0], (unsigned)ref->height, seq->sb128);
            bind_reference(&job, pipe + 41 + 2 * i, AIR14_AVP_REFERENCE_MOTION, slot, bytes);
        }
    }
    for (unsigned i = 0; i < sizeof(scratch) / sizeof(*scratch); ++i) {
        const Scratch *buffer = &scratch[i];
        const unsigned kind = buffer->size_by;
        const uint32_t lines = scale[kind] * buffer->lines_per_unit[variant] + buffer->extra_lines[variant];
        const uint32_t bytes = 64 * lines + (buffer->column_guard_page ? 4096 : 0);
        job.words[pipe + buffer->address_word + 2] = workspace_attributes;
        reserve_linear(&job, pipe + buffer->address_word, bytes, true);
    }
    job.dwords += 188;
    const uint32_t indirect[] = {0x71830004, 0, 0, workspace_attributes, 0, 0};
    job.bitstream_offset = reserve_linear(&job, job.dwords + 1, (uint32_t)bitstream_bytes, false);
    append(&job, indirect, sizeof(indirect) / sizeof(*indirect));
    append(&job, state.picture, 51);
    append(&job, state.inter_pred, 15);
    for (unsigned i = 0; i < state.segment_count; ++i) append(&job, state.segment[i], 4);
    append(&job, state.inloop_filter, 15);
    append(&job, tile->coding, 6);
    append(&job, tile->object, 3);
    append(&job, end, sizeof(end) / sizeof(*end));
    *destination = job;
    return 0;
}
