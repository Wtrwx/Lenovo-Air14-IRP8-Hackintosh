#include "air14_avp_input.h"
#include "air14_ivf.h"

#include <errno.h>
#include <stdbool.h>
#include <stdlib.h>

typedef struct PreparedPicture {
    struct PreparedPicture *next;
    Air14AVPInputPicture picture;
    uint8_t *payload;
    Air14AVPTilePacket tiles[];
} PreparedPicture;

struct Air14AVPStream {
    Air14AV1Parser *parser;
    PreparedPicture *pending;
    PreparedPicture **tail;
    PreparedPicture *current;
    int status;
    bool finished;
};

struct Air14AVPInput {
    FILE *file;
    Air14AVPStream *stream;
    int status;
    bool eof;
};

static void free_picture(PreparedPicture *event) {
    if (!event) return;
    free(event->payload);
    free(event);
}

static void clear_pending(Air14AVPStream *stream) {
    while (stream->pending) {
        PreparedPicture *event = stream->pending;
        stream->pending = event->next;
        free_picture(event);
    }
    stream->tail = &stream->pending;
}

static int prepare_coded_picture(const Air14AV1Picture *picture, PreparedPicture *event) {
    enum { max_bitstream = 64 * 1024 * 1024 };
    size_t size = 0;
    for (size_t i = 0; i < picture->tile_count; ++i) {
        const size_t tile_bytes = picture->tiles[i].size;
        if (!tile_bytes || tile_bytes > max_bitstream - size) return DAV1D_ERR(EINVAL);
        size += tile_bytes;
    }

    event->payload = malloc(size);
    if (!event->payload) return DAV1D_ERR(ENOMEM);
    size_t used = 0;
    const int packed = air14_avp_write_tiles(picture, event->tiles, picture->tile_count, event->payload, size, &used);
    if (packed) return packed;
    if (used != size) return DAV1D_ERR(EINVAL);

    const unsigned hbd = picture->sequence->hbd;
    const Air14AVPSurface layout = air14_avp_surface_layout(picture->frame, hbd);
    Air14AVPSurface refs[AIR14_AVP_DPB_SLOTS] = {0};
    for (unsigned i = 0; i < AIR14_AVP_DPB_SLOTS; ++i)
        refs[i] = air14_avp_surface_layout(picture->references[i], hbd);
    const Air14AVPSurface *intra_bc = picture->frame->allow_intrabc ? &layout : NULL;
    const int built = air14_avp_build_tile(picture, event->tiles, used, &layout, intra_bc, refs, 0x1a,
                                         &event->picture.job);
    if (built) return built;
    event->picture.tiles = event->tiles;
    event->picture.tile_count = (unsigned)picture->tile_count;
    event->picture.bitstream = event->payload;
    event->picture.bitstream_bytes = used;
    event->picture.base_q = picture->frame->quant.yac;
    event->picture.full_range = picture->sequence->color_range != 0;
    return 0;
}

static int prepare_picture(void *opaque, const Air14AV1Picture *picture) {
    Air14AVPStream *stream = opaque;
    const unsigned tiles = (unsigned)picture->tile_count;
    const bool repeat = picture->displayed_reference != NULL;
    if (picture->tile_count > AIR14_AVP_MAX_TILES || (repeat ? tiles != 0 : tiles == 0))
        return DAV1D_ERR(EINVAL);
    PreparedPicture *event = calloc(1, sizeof(*event) + tiles * sizeof(*event->tiles));
    if (!event) return DAV1D_ERR(ENOMEM);

    event->picture.timestamp = picture->input->timestamp;
    event->picture.show = repeat || picture->frame->show_frame;
    event->picture.new_sequence = !!picture->new_sequence;
    event->picture.displayed_slot = -1;
    if (repeat) {
        event->picture.displayed_slot = picture->frame->existing_frame_idx;
        if (picture->displayed_reference->frame_type == DAV1D_FRAME_TYPE_KEY)
            event->picture.job.refresh_slots = UINT8_MAX;
    } else {
        const int status = prepare_coded_picture(picture, event);
        if (status) {
            free_picture(event);
            return status;
        }
    }
    *stream->tail = event;
    stream->tail = &event->next;
    return 0;
}

int air14_avp_stream_open(Air14AVPStream **destination) {
    if (!destination) return DAV1D_ERR(EINVAL);
    *destination = NULL;
    Air14AVPStream *stream = calloc(1, sizeof(*stream));
    if (!stream) return DAV1D_ERR(ENOMEM);
    stream->tail = &stream->pending;
    const int status = air14_av1_open(&stream->parser, prepare_picture, stream);
    if (status) {
        free(stream);
        return status;
    }
    *destination = stream;
    return 0;
}

int air14_avp_stream_feed(Air14AVPStream *stream, const Dav1dData *packet) {
    if (!stream || !packet || stream->finished) return DAV1D_ERR(EINVAL);
    if (stream->status) return stream->status;
    if (stream->pending) return DAV1D_ERR(EAGAIN);
    stream->status = air14_av1_feed(stream->parser, packet);
    if (stream->status) clear_pending(stream);
    return stream->status;
}

int air14_avp_stream_next(Air14AVPStream *stream, const Air14AVPInputPicture **picture) {
    if (!stream || !picture) return DAV1D_ERR(EINVAL);
    *picture = NULL;
    free_picture(stream->current);
    stream->current = NULL;
    if (stream->status) return stream->status;
    if (!stream->pending) return 0;
    stream->current = stream->pending;
    stream->pending = stream->pending->next;
    if (!stream->pending) stream->tail = &stream->pending;
    *picture = &stream->current->picture;
    return 1;
}

int air14_avp_stream_finish(Air14AVPStream *stream) {
    if (!stream) return DAV1D_ERR(EINVAL);
    if (!stream->finished && !stream->status) stream->status = air14_av1_finish(stream->parser);
    stream->finished = true;
    if (stream->status) clear_pending(stream);
    return stream->status;
}

void air14_avp_stream_close(Air14AVPStream **stream) {
    if (!stream || !*stream) return;
    Air14AVPStream *state = *stream;
    clear_pending(state);
    free_picture(state->current);
    air14_av1_close(&state->parser);
    free(state);
    *stream = NULL;
}

int air14_avp_input_open(Air14AVPInput **destination, const char *path) {
    if (!destination || !path) return DAV1D_ERR(EINVAL);
    *destination = NULL;
    Air14AVPInput *input = calloc(1, sizeof(*input));
    if (!input) return DAV1D_ERR(ENOMEM);
    input->file = fopen(path, "rb");
    int status = input->file ? air14_ivf_read_header(input->file) : DAV1D_ERR(errno);
    if (!status) status = air14_avp_stream_open(&input->stream);
    if (status) {
        air14_avp_input_close(&input);
        return status;
    }
    *destination = input;
    return 0;
}

int air14_avp_input_next(Air14AVPInput *input, const Air14AVPInputPicture **picture) {
    if (!input || !picture) return DAV1D_ERR(EINVAL);
    *picture = NULL;
    if (input->status) return input->status;
    for (;;) {
        const int ready = air14_avp_stream_next(input->stream, picture);
        if (ready || input->eof) return ready;
        Dav1dData data = {0};
        const int read = air14_ivf_read_packet(input->file, &data);
        if (read <= 0) {
            input->eof = true;
            input->status = read < 0 ? read : air14_avp_stream_finish(input->stream);
            return input->status;
        }
        input->status = air14_avp_stream_feed(input->stream, &data);
        dav1d_data_unref(&data);
        if (input->status) return input->status;
    }
}

void air14_avp_input_close(Air14AVPInput **input) {
    if (!input || !*input) return;
    Air14AVPInput *state = *input;
    air14_avp_stream_close(&state->stream);
    if (state->file) fclose(state->file);
    free(state);
    *input = NULL;
}
