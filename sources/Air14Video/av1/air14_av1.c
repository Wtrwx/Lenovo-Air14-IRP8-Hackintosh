#include <dav1d/air14_av1.h>

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "src/internal.h"
#include "src/obu.h"

struct Air14AV1Parser {
    Dav1dContext *context;
    Air14AV1PictureSink sink;
    void *opaque;
    int error;
    uint8_t segment_maps[8];
    Air14AV1Tile tiles[DAV1D_MAX_TILE_COLS * DAV1D_MAX_TILE_ROWS];
};

static int reject_picture_alloc(Dav1dPicture *picture, void *opaque) {
    (void)picture;
    (void)opaque;
    return DAV1D_ERR(ENOSYS);
}

static void release_picture(Dav1dPicture *picture, void *opaque) {
    (void)picture;
    (void)opaque;
}

int air14_av1_open(Air14AV1Parser **out, Air14AV1PictureSink sink, void *opaque) {
    if (!out || !sink) return DAV1D_ERR(EINVAL);
    *out = NULL;
    Air14AV1Parser *parser = calloc(1, sizeof(*parser));
    if (!parser) return DAV1D_ERR(ENOMEM);
    Dav1dSettings settings;
    dav1d_default_settings(&settings);
    settings.n_threads = 1;
    settings.max_frame_delay = 1;
    settings.all_layers = 0;
    settings.apply_grain = 0;
    settings.allocator.alloc_picture_callback = reject_picture_alloc;
    settings.allocator.release_picture_callback = release_picture;
    int status = dav1d_open(&parser->context, &settings);
    if (status < 0) {
        free(parser);
        return status;
    }
    parser->sink = sink;
    parser->opaque = opaque;
    parser->context->air14_parser = parser;
    *out = parser;
    return 0;
}

int air14_av1_feed(Air14AV1Parser *parser, const Dav1dData *packet) {
    if (!parser || !packet || !packet->data || !packet->ref ||
        !packet->sz || packet->sz > PTRDIFF_MAX) return DAV1D_ERR(EINVAL);
    if (parser->error) return parser->error;
    Dav1dData input = {0};
    dav1d_data_ref(&input, packet);
    while (input.sz) {
        const ptrdiff_t consumed = dav1d_parse_obus(parser->context, &input);
        if (consumed <= 0 || (size_t)consumed > input.sz) {
            parser->error = consumed < 0 ? (int)consumed : DAV1D_ERR(EINVAL);
            break;
        }
        input.data += consumed;
        input.sz -= consumed;
    }
    dav1d_data_unref_internal(&input);
    return parser->error;
}

int air14_av1_finish(Air14AV1Parser *parser) {
    if (!parser) return DAV1D_ERR(EINVAL);
    if (parser->error) return parser->error;
    if (parser->context->frame_hdr) return DAV1D_ERR(EINVAL);
    return 0;
}

void air14_av1_reset(Air14AV1Parser *parser) {
    if (!parser) return;
    Dav1dContext *c = parser->context;
    for (int i = 0; i < c->n_tile_data; ++i)
        dav1d_data_unref_internal(&c->tile[i].data);
    c->n_tile_data = 0;
    c->n_tiles = 0;
    c->frame_flags = 0;
    dav1d_ref_dec(&c->frame_hdr_ref);
    dav1d_flush(c);
    memset(parser->segment_maps, 0, sizeof(parser->segment_maps));
    parser->error = 0;
}

void air14_av1_close(Air14AV1Parser **parser) {
    if (!parser || !*parser) return;
    dav1d_close(&(*parser)->context);
    free(*parser);
    *parser = NULL;
}

static int collect_tiles(Air14AV1Parser *parser, size_t *tile_count) {
    const Dav1dContext *c = parser->context;
    const unsigned columns = c->frame_hdr->tiling.cols;
    const unsigned rows = c->frame_hdr->tiling.rows;
    const unsigned size_bytes = c->frame_hdr->tiling.n_bytes;
    const unsigned total = columns * rows;
    if (!total || total > sizeof(parser->tiles) / sizeof(*parser->tiles) ||
        size_bytes > 4 || c->n_tile_data == 0) return DAV1D_ERR(EINVAL);

    unsigned next = 0;
    for (int group = 0; group < c->n_tile_data; ++group) {
        const struct Dav1dTileGroup *const source = &c->tile[group];
        if (source->start != (int)next || source->end < source->start ||
            (unsigned)source->end >= total) return DAV1D_ERR(EINVAL);
        const uint8_t *data = source->data.data;
        size_t remaining = source->data.sz;
        const unsigned end = (unsigned)source->end;
        while (next <= end) {
            size_t size = remaining;
            if (next != end) {
                if (!size_bytes || size_bytes > remaining) return DAV1D_ERR(EINVAL);
                uint64_t encoded_size = 1;
                for (unsigned i = 0; i < size_bytes; ++i)
                    encoded_size += (uint64_t)data[i] << (i * 8);
                data += size_bytes;
                remaining -= size_bytes;
                if (encoded_size > remaining) return DAV1D_ERR(EINVAL);
                size = (size_t)encoded_size;
            }
            if (!size) return DAV1D_ERR(EINVAL);
            parser->tiles[next] = (Air14AV1Tile){
                .data = data, .size = size, .column = next % columns, .row = next / columns,
                .group = (unsigned)group, .index_in_group = next - (unsigned)source->start,
                .last_in_group = next == end,
            };
            ++next;
            data += size;
            remaining -= size;
        }
    }
    if (next != total) return DAV1D_ERR(EINVAL);
    *tile_count = next;
    return 0;
}

int air14_av1_primary_segment_map(const Air14AV1Picture *picture) {
    const Dav1dFrameHeader *frame = picture->frame;
    if (frame->primary_ref_frame >= DAV1D_REFS_PER_FRAME) return -1;
    const unsigned slot = (unsigned)frame->refidx[frame->primary_ref_frame];
    if (slot >= 8 || !picture->reference_segment_maps[slot]) return -1;
    const Dav1dFrameHeader *reference = picture->references[slot];
    if (!reference || (reference->width[0] + 7) / 8 != (frame->width[0] + 7) / 8 ||
        (reference->height + 7) / 8 != (frame->height + 7) / 8) return -1;
    return (int)slot;
}

static void update_coded_references(Dav1dContext *c, const Air14AV1Picture *picture) {
    const Dav1dFrameHeader *frame = picture->frame;
    const unsigned refresh = frame->refresh_frame_flags;
    const uint8_t has_map = frame->segmentation.enabled &&
        (frame->segmentation.update_map || air14_av1_primary_segment_map(picture) >= 0);
    unsigned order_hints[DAV1D_REFS_PER_FRAME] = {0};
    if (frame->frame_type == DAV1D_FRAME_TYPE_INTER || frame->frame_type == DAV1D_FRAME_TYPE_SWITCH) {
        for (unsigned i = 0; i < DAV1D_REFS_PER_FRAME; ++i) {
            const unsigned slot = (unsigned)frame->refidx[i];
            if (slot < 8 && picture->references[slot])
                order_hints[i] = picture->references[slot]->frame_offset;
        }
    }
    for (unsigned i = 0; i < 8; ++i) {
        if (!(refresh & (1U << i))) continue;
        Dav1dThreadPicture *const reference = &c->refs[i].p;
        dav1d_thread_picture_unref(reference);
        // Mirror dav1d's header-only reference updates for skipped pictures.
        reference->p.frame_hdr = c->frame_hdr;
        reference->p.seq_hdr = c->seq_hdr;
        reference->p.frame_hdr_ref = c->frame_hdr_ref;
        reference->p.seq_hdr_ref = c->seq_hdr_ref;
        reference->showable = c->frame_hdr->showable_frame;
        c->air14_parser->segment_maps[i] = has_map;
        memcpy(c->refs[i].refpoc, order_hints, sizeof(order_hints));
        dav1d_ref_inc(c->frame_hdr_ref);
        dav1d_ref_inc(c->seq_hdr_ref);
    }
}

int air14_av1_emit_picture(Dav1dContext *c, const Dav1dData *input) {
    Air14AV1Parser *parser = c->air14_parser;
    const int visible = c->frame_hdr->show_frame || c->frame_hdr->show_existing_frame;
    Air14AV1Picture picture = {
        .sequence = c->seq_hdr, .frame = c->frame_hdr, .input = &input->m,
        .content_light = visible ? c->content_light : NULL,
        .mastering_display = visible ? c->mastering_display : NULL,
        .itut_t35 = visible ? c->itut_t35 : NULL, .itut_t35_count = visible ? c->n_itut_t35 : 0,
    };
    picture.new_sequence = !!(c->frame_flags & PICTURE_FLAG_NEW_SEQUENCE);
    for (unsigned i = 0; i < 8; ++i) {
        picture.references[i] = c->refs[i].p.p.frame_hdr;
        if (picture.references[i]) {
            picture.reference_order_hints[i] = c->refs[i].refpoc;
            picture.reference_segment_maps[i] = parser->segment_maps[i];
        }
    }
    unsigned existing = 0;
    if (c->frame_hdr->show_existing_frame) {
        existing = c->frame_hdr->existing_frame_idx;
        picture.displayed_reference = picture.references[existing];
        if (!picture.displayed_reference || (c->strict_std_compliance && !c->refs[existing].p.showable))
            return DAV1D_ERR(EINVAL);
    } else {
        int status = collect_tiles(parser, &picture.tile_count);
        if (status < 0) return status;
        picture.tiles = parser->tiles;
        picture.input = &c->tile[0].data.m;
    }

    int status = parser->sink(parser->opaque, &picture);
    if (status) return status < 0 ? status : DAV1D_ERR(EINVAL);
    if (!picture.displayed_reference) {
        update_coded_references(c, &picture);
    } else if (picture.displayed_reference->frame_type == DAV1D_FRAME_TYPE_KEY) {
        Dav1dThreadPicture *const reference = &c->refs[existing].p;
        reference->showable = 0;
        for (unsigned i = 0; i < 8; ++i) {
            if (i == existing) continue;
            dav1d_thread_picture_unref(&c->refs[i].p);
            dav1d_thread_picture_ref(&c->refs[i].p, reference);
            memcpy(c->refs[i].refpoc, c->refs[existing].refpoc, sizeof(c->refs[i].refpoc));
            parser->segment_maps[i] = parser->segment_maps[existing];
        }
    }
    for (int i = 0; i < c->n_tile_data; ++i)
        dav1d_data_unref_internal(&c->tile[i].data);
    c->n_tile_data = 0;
    c->n_tiles = 0;
    c->frame_flags = 0;
    // dav1d retains static metadata. T.35 is consumed by the next shown frame.
    if (visible) {
        dav1d_ref_dec(&c->itut_t35_ref);
        c->itut_t35 = NULL;
        c->n_itut_t35 = 0;
    }
    dav1d_ref_dec(&c->frame_hdr_ref);
    c->frame_hdr = NULL;
    return 0;
}
