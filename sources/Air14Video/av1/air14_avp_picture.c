#include "air14_avp_picture.h"

#include <errno.h>
#include <stdbool.h>

static bool is_intra(const Dav1dFrameHeader *frame) {
    return frame->frame_type == DAV1D_FRAME_TYPE_KEY || frame->frame_type == DAV1D_FRAME_TYPE_INTRA;
}

static bool supports_picture(const Dav1dSequenceHeader *seq, const Dav1dFrameHeader *frame) {
    return seq->profile == 0 && seq->hbd <= 1 && seq->ss_hor && seq->ss_ver &&
        !frame->super_res.enabled && !frame->film_grain.present &&
        frame->width[0] == frame->width[1] && frame->frame_type <= DAV1D_FRAME_TYPE_SWITCH;
}

static uint32_t signed7(int value) {
    return (uint32_t)value & 0x7f;
}

static uint32_t pack_filter_deltas(const int8_t deltas[4]) {
    return signed7(deltas[0]) | signed7(deltas[1]) << 8 |
           signed7(deltas[2]) << 16 | signed7(deltas[3]) << 24;
}

static uint32_t pack_cdef(const uint8_t *strength, unsigned begin, unsigned count) {
    uint32_t packed = 0;
    for (unsigned i = begin; i < begin + 4 && i < count; ++i)
        packed |= (uint32_t)strength[i] << (6 * (i - begin));
    return packed;
}

static int pack_restoration(const Dav1dFrameHeader *frame, uint32_t *packet) {
    // The AVP enum places switchable after Wiener and SGRPROJ.
    const uint8_t filter_types[] = {0, 3, 1, 2};
    uint32_t types = 0;
    for (unsigned p = 0; p < 3; ++p) {
        const unsigned type = frame->restoration.type[p];
        if (type >= sizeof(filter_types)) return DAV1D_ERR(EINVAL);
        types |= (uint32_t)filter_types[type] << (2 * p);
    }
    if (!types) return 0;
    const unsigned luma = frame->restoration.unit_size[0];
    const unsigned chroma = frame->restoration.unit_size[1];
    if (luma < 6 || luma > 8 || chroma > luma || luma - chroma > 1) return DAV1D_ERR(EINVAL);
    *packet = types | (luma - 5) << 8 | (uint32_t)((types & 0x3c) != 0 && chroma == luma) << 10;
    return 0;
}

static int relative_order_hint(unsigned bits, unsigned reference, unsigned current) {
    if (!bits) return 0;
    const unsigned half_range = 1U << (bits - 1);
    const unsigned delta = (reference - current) & (2 * half_range - 1);
    return (int)(delta & (half_range - 1)) - (int)(delta & half_range);
}

static uint32_t scale_factor(unsigned reference, unsigned current) {
    return (reference * (1U << 14) + (current >> 1)) / current;
}

static void pack_segments(const Air14AV1Picture *picture, Air14AVPPicturePackets *packets) {
    const Dav1dFrameHeader *frame = picture->frame;
    const bool segmentation = frame->segmentation.enabled;
    packets->segment_count = segmentation ? DAV1D_MAX_SEGMENTS : 1;
    if (segmentation) {
        const bool temporal = frame->segmentation.temporal && packets->inter;
        const bool uses_map = temporal || !frame->segmentation.update_map;
        if (uses_map) packets->segment_map_slot = air14_av1_primary_segment_map(picture);
        const int last = frame->segmentation.seg_data.last_active_segid;
        packets->picture[4] |= 1U | (uint32_t)frame->segmentation.update_map << 1 |
            (uint32_t)temporal << 2 | (uint32_t)frame->segmentation.seg_data.preskip << 3 |
            (last < 0 ? 0U : (uint32_t)last) << 4 |
            (uint32_t)(uses_map && packets->segment_map_slot < 0) << 11 |
            (uint32_t)(packets->segment_map_slot >= 0) << 12 | (uint32_t)frame->segmentation.update_map << 13;
    }

    for (unsigned i = 0; i < packets->segment_count; ++i) {
        const Dav1dSegmentationData *data = &frame->segmentation.seg_data.d[i];
        const bool lossless = frame->segmentation.lossless[i];
        const bool use_qm = frame->quant.qm && !lossless;
        const uint32_t qmy = use_qm ? frame->quant.qm_y : 15;
        const uint32_t qmu = use_qm ? frame->quant.qm_u : 15;
        const uint32_t qmv = use_qm ? frame->quant.qm_v : 15;
        uint32_t *segment = packets->segment[i];
        segment[0] = 0x71b20002;
        segment[1] = i;
        segment[2] = qmv << 28 | qmu << 24 | qmy << 20 | (uint32_t)lossless << 19;
        if (segmentation) {
            const uint32_t mask = (data->delta_q != 0) | (uint32_t)(data->delta_lf_y_v != 0) << 1 |
                (uint32_t)(data->delta_lf_y_h != 0) << 2 | (uint32_t)(data->delta_lf_u != 0) << 3 |
                (uint32_t)(data->delta_lf_v != 0) << 4 | (uint32_t)(data->ref >= 0) << 5 |
                (uint32_t)data->skip << 6 | (uint32_t)data->globalmv << 7;
            segment[2] |= mask | ((uint32_t)data->delta_q & 0x1ff) << 8 |
                (uint32_t)data->skip << 17 | (uint32_t)data->globalmv << 18;
            segment[3] = signed7(data->delta_lf_y_v) | signed7(data->delta_lf_y_h) << 7 |
                signed7(data->delta_lf_u) << 14 | signed7(data->delta_lf_v) << 21 |
                (data->ref < 0 ? 0U : (uint32_t)data->ref) << 28;
        }
    }
}

static int pack_motion_field(const Air14AV1Picture *picture, Air14AVPPicturePackets *output, unsigned bits) {
    enum { last = 0, last2 = 1, golden = 3, backward = 4, alt2 = 5, alt = 6, max_distance = 31 };
    static const unsigned projection_order[] = {backward, alt2, alt, last2};
    const Dav1dFrameHeader *frame = picture->frame;
    bool eligible[DAV1D_REFS_PER_FRAME];
    int distances[DAV1D_REFS_PER_FRAME];
    if (!bits) return DAV1D_ERR(EINVAL);
    for (unsigned i = 0; i < DAV1D_REFS_PER_FRAME; ++i) {
        const unsigned slot = output->ref_slots[i];
        const Dav1dFrameHeader *ref = picture->references[slot];
        const unsigned *saved = picture->reference_order_hints[slot];
        if (!saved) return DAV1D_ERR(EINVAL);
        for (unsigned j = 0; j < DAV1D_REFS_PER_FRAME; ++j) {
            if (saved[j] >= (1U << bits)) return DAV1D_ERR(EINVAL);
            output->inter_pred[1 + 2 * i + j / 4] |= (uint32_t)saved[j] << (8 * (j % 4));
        }
        eligible[i] = !is_intra(ref) && !ref->allow_intrabc &&
            (ref->width[0] + 7) / 8 == (frame->width[0] + 7) / 8 &&
            (ref->height + 7) / 8 == (frame->height + 7) / 8;
        distances[i] = relative_order_hint(bits, ref->frame_offset, frame->frame_offset);
    }
    const unsigned *last_hints = picture->reference_order_hints[output->ref_slots[last]];
    const unsigned golden_hint = picture->references[output->ref_slots[golden]]->frame_offset;
    uint32_t mask = 0;
    if (eligible[last] && last_hints[alt] != golden_hint &&
        distances[last] >= -max_distance && distances[last] <= max_distance)
        mask |= 1U << last;
    unsigned remaining = 2;
    for (unsigned i = 0; remaining && i < sizeof(projection_order) / sizeof(*projection_order); ++i) {
        const unsigned ref = projection_order[i];
        if (!eligible[ref] || (ref != last2 && distances[ref] <= 0)) continue;
        if (distances[ref] >= -max_distance && distances[ref] <= max_distance)
            mask |= 1U << ref;
        --remaining;
    }
    output->inter_pred[2] |= mask << 24;
    output->picture[6] |= 1U << 7;
    return 0;
}

static int pack_inter_picture(const Air14AV1Picture *picture, Air14AVPPicturePackets *output) {
    const Dav1dSequenceHeader *seq = picture->sequence;
    const Dav1dFrameHeader *frame = picture->frame;
    const unsigned width = (unsigned)frame->width[0], height = (unsigned)frame->height;
    const unsigned bits = seq->order_hint ? seq->order_hint_n_bits : 0;
    if (frame->subpel_filter_mode > DAV1D_FILTER_SWITCHABLE) return DAV1D_ERR(EINVAL);

    uint32_t *const pic = output->picture;
    pic[6] |= frame->hp | (uint32_t)frame->switchable_comp_refs << 1 |
              (uint32_t)frame->subpel_filter_mode << 2 | (uint32_t)frame->switchable_motion_mode << 6;
    if (frame->skip_mode_allowed) {
        const unsigned first = (unsigned)frame->skip_mode_refs[0];
        const unsigned second = (unsigned)frame->skip_mode_refs[1];
        if (first >= DAV1D_REFS_PER_FRAME || second >= DAV1D_REFS_PER_FRAME) return DAV1D_ERR(EINVAL);
        pic[7] |= (uint32_t)frame->skip_mode_enabled << 4 | (first + 1) << 5 | (second + 1) << 9;
    }

    pic[30] = 0x76543210;
    pic[31] = pic[1];
    pic[39] = 0x40004000;
    for (unsigned i = 0; i < DAV1D_REFS_PER_FRAME; ++i) {
        const unsigned slot = (unsigned)frame->refidx[i];
        if (slot >= 8) return DAV1D_ERR(EINVAL);
        const Dav1dFrameHeader *ref = picture->references[slot];
        if (!ref || ref->width[1] < 16 || ref->width[1] > 16384 || ref->height < 16 || ref->height > 16384)
            return DAV1D_ERR(EINVAL);
        if (frame->gmv[i].type != DAV1D_WM_TYPE_IDENTITY) return DAV1D_ERR(ENOTSUP);
        const uint32_t horizontal = scale_factor((unsigned)ref->width[1], width);
        const uint32_t vertical = scale_factor((unsigned)ref->height, height);
        if (horizontal < 0x400 || horizontal > 0x8000 || vertical < 0x400 || vertical > 0x8000)
            return DAV1D_ERR(EINVAL);
        output->ref_slots[i] = (uint8_t)slot;
        pic[32 + i] = (uint32_t)(ref->height - 1) << 16 | (uint32_t)(ref->width[1] - 1);
        pic[40 + i] = horizontal << 16 | vertical;
        if (bits) {
            const unsigned ref_number = i + 1;
            const int distance = relative_order_hint(bits, ref->frame_offset, frame->frame_offset);
            pic[6] |= (uint32_t)(distance > 0) << (8 + ref_number);
            pic[7] |= (uint32_t)(distance >= 0) << (24 + ref_number);
            pic[47 + (ref_number / 4)] |= (uint32_t)ref->frame_offset << (8 * (ref_number % 4));
        }
    }
    if (frame->primary_ref_frame != DAV1D_PRIMARY_REF_NONE) {
        if (frame->primary_ref_frame >= DAV1D_REFS_PER_FRAME) return DAV1D_ERR(EINVAL);
        output->primary_cdf_slot = output->ref_slots[frame->primary_ref_frame];
    }
    return frame->use_ref_frame_mvs ? pack_motion_field(picture, output, bits) : 0;
}

int air14_avp_write_picture(const Air14AV1Picture *picture, Air14AVPPicturePackets *packets) {
    if (!picture || !picture->sequence || !picture->frame || !packets) return DAV1D_ERR(EINVAL);
    const Dav1dFrameHeader *frame = picture->frame;
    const Dav1dSequenceHeader *seq = picture->sequence;
    if (picture->displayed_reference || frame->show_existing_frame || !supports_picture(seq, frame))
        return DAV1D_ERR(ENOTSUP);
    const bool intra = is_intra(frame);
    const bool cdef = seq->cdef && !frame->all_lossless && !frame->allow_intrabc;
    if (frame->width[0] < 16 || frame->width[0] > 16384 || frame->height < 16 || frame->height > 16384 ||
        (intra && frame->primary_ref_frame != DAV1D_PRIMARY_REF_NONE) || (!intra && frame->allow_intrabc) ||
        (seq->order_hint && (seq->order_hint_n_bits < 1 || seq->order_hint_n_bits > 8)) ||
        (cdef && (frame->cdef.n_bits > 3 || frame->cdef.damping < 3 || frame->cdef.damping > 6)))
        return DAV1D_ERR(EINVAL);

    Air14AVPPicturePackets output = {.inter = !intra, .primary_cdf_slot = -1, .segment_map_slot = -1};
    // Intel TGL PRM Volume 2a, AVP Pipe Mode, Picture, Segment and Inloop Filter.
    output.pipe_mode[0] = 0x71800004;
    output.pipe_mode[1] = 2U << 5;
    uint32_t *const pic = output.picture;
    pic[0] = 0x71b00031;
    pic[1] = (uint32_t)(frame->height - 1) << 16 | (uint32_t)(frame->width[0] - 1);
    pic[2] = (uint32_t)!seq->monochrome | (uint32_t)seq->hbd << 3 | (uint32_t)seq->sb128 << 7 |
             (uint32_t)seq->order_hint << 9 |
             (seq->order_hint ? (uint32_t)(seq->order_hint_n_bits - 1) << 10 : 0) |
             (uint32_t)seq->filter_intra << 16 | (uint32_t)seq->intra_edge_filter << 17 |
             (uint32_t)seq->dual_filter << 18 | (uint32_t)seq->inter_intra << 19 |
             (uint32_t)seq->masked_compound << 20 | (uint32_t)seq->jnt_comp << 21;
    uint32_t *const filter = output.inloop_filter;
    int status = pack_restoration(frame, &filter[10]);
    if (status < 0) return status;
    pic[3] = (uint32_t)frame->allow_screen_content_tools | (uint32_t)frame->force_integer_mv << 1 |
             (uint32_t)frame->warp_motion << 2 |
             (uint32_t)cdef << 4 | (uint32_t)(filter[10] != 0) << 6 |
             (uint32_t)frame->frame_type << 16 | (uint32_t)intra << 19 | (uint32_t)frame->error_resilient_mode << 22 |
             (uint32_t)frame->allow_intrabc << 23 | (uint32_t)frame->primary_ref_frame << 28;
    pic[4] = (uint32_t)frame->delta.q.present << 7 | (uint32_t)frame->delta.q.res_log2 << 8 |
             (uint32_t)frame->all_lossless << 10 | (uint32_t)frame->quant.yac << 16 |
             signed7(frame->quant.ydc_delta) << 24;
    pic[5] = signed7(frame->quant.udc_delta) | signed7(frame->quant.uac_delta) << 8 |
             signed7(frame->quant.vdc_delta) << 16 | signed7(frame->quant.vac_delta) << 24;
    pic[6] = (uint32_t)frame->frame_offset << 16;
    pic[7] = (uint32_t)frame->txfm_mode << 1 | (uint32_t)frame->reduced_txtp_set;
    pic[47] = frame->frame_offset;
    output.inter_pred[0] = 0x7192000d;
    if (!intra) {
        status = pack_inter_picture(picture, &output);
        if (status < 0) return status;
    }

    pack_segments(picture, &output);

    filter[0] = 0x71b3000d;
    filter[1] = (uint32_t)frame->loopfilter.level_y[0] | (uint32_t)frame->loopfilter.level_y[1] << 6 |
                (uint32_t)frame->loopfilter.level_u << 12 | (uint32_t)frame->loopfilter.level_v << 18 |
                (uint32_t)frame->loopfilter.sharpness << 24 |
                (uint32_t)frame->loopfilter.mode_ref_delta_enabled << 27 |
                (uint32_t)frame->delta.lf.res_log2 << 28 | (uint32_t)frame->delta.lf.multi << 30 |
                (uint32_t)frame->delta.lf.present << 31;
    filter[2] = pack_filter_deltas(frame->loopfilter.mode_ref_deltas.ref_delta);
    filter[3] = pack_filter_deltas(frame->loopfilter.mode_ref_deltas.ref_delta + 4);
    filter[4] = signed7(frame->loopfilter.mode_ref_deltas.mode_delta[0]) |
                signed7(frame->loopfilter.mode_ref_deltas.mode_delta[1]) << 8;
    if (cdef) {
        const unsigned count = 1U << frame->cdef.n_bits;
        filter[5] = pack_cdef(frame->cdef.y_strength, 0, count) | (uint32_t)frame->cdef.n_bits << 28 |
                    (uint32_t)(frame->cdef.damping - 3) << 30;
        filter[6] = pack_cdef(frame->cdef.y_strength, 4, count);
        filter[7] = pack_cdef(frame->cdef.uv_strength, 0, count);
        filter[8] = pack_cdef(frame->cdef.uv_strength, 4, count);
    }
    filter[9] = 8U << 16 | (uint32_t)(frame->width[1] - 1);
    *packets = output;
    return 0;
}
