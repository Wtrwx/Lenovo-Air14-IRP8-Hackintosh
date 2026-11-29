#include "air14_avp_decoder.h"
#include "air14_media_session.h"

#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#include <IOKit/IOReturn.h>
#include <stdlib.h>
#include <string.h>

extern Air14NativeVideoResource IOAccelResourceCreate(void *, const void *, size_t);
extern void IOAccelResourceRelease(Air14NativeVideoResource);
extern const void *IOAccelResourceGetDataBytes(Air14NativeVideoResource);
extern uint64_t IOAccelResourceGetDataSize(Air14NativeVideoResource);
extern kern_return_t IOSurfaceBindAccel(IOSurfaceRef, uint32_t, uint32_t);

typedef struct {
    unsigned references;
    Air14NativeVideoResource resource;
    uint8_t *mapping;
    uint32_t id;
    uint32_t size;
} LinearBuffer;

typedef struct {
    LinearBuffer *buffer;
    uint32_t offset;
    uint32_t bytes;
} Slice;

typedef struct {
    IOSurfaceRef image;
    Air14NativeVideoResource plane[2];
    uint32_t id;
} VideoSurface;

typedef struct {
    unsigned references;
    VideoSurface surface;
    LinearBuffer *workspace;
    Slice cdf;
    Slice motion;
    Slice segment_map;
} DecodedPicture;

struct Air14AVPDecoder {
    Air14MediaSession *session;
    LinearBuffer *status_buffer;
    DecodedPicture *dpb[AIR14_AVP_DPB_SLOTS];
    int status;
};

static void release_buffer(LinearBuffer *buffer) {
    if (!buffer || --buffer->references) return;
    IOAccelResourceRelease(buffer->resource);
    free(buffer);
}

static LinearBuffer *allocate_buffer(Air14MediaSession *session, uint32_t bytes) {
    if (!bytes || (bytes & 4095U)) return NULL;
    LinearBuffer *buffer = calloc(1, sizeof(*buffer));
    if (!buffer) return NULL;
    buffer->references = 1;
    buffer->resource = air14CreateLinearVideoResource(air14_media_shared(session), bytes);
    if (!buffer->resource) {
        free(buffer);
        return NULL;
    }
    bool client = false;
    buffer->id = air14VideoResourceID(buffer->resource, &client);
    buffer->mapping = (uint8_t *)IOAccelResourceGetDataBytes(buffer->resource);
    if (!client || !buffer->id || buffer->id > UINT16_MAX || !buffer->mapping ||
        IOAccelResourceGetDataSize(buffer->resource) != bytes) {
        release_buffer(buffer);
        return NULL;
    }
    buffer->size = bytes;
    return buffer;
}

static void set_slice(Slice *destination, Slice source) {
    if (source.buffer) ++source.buffer->references;
    release_buffer(destination->buffer);
    *destination = source;
}

static void release_surface(VideoSurface *surface) {
    for (unsigned i = 0; i < 2; ++i)
        if (surface->plane[i]) IOAccelResourceRelease(surface->plane[i]);
    if (surface->image) CFRelease(surface->image);
}

static void release_picture(DecodedPicture *picture) {
    if (!picture || --picture->references) return;
    release_buffer(picture->workspace);
    release_buffer(picture->cdf.buffer);
    release_buffer(picture->motion.buffer);
    release_buffer(picture->segment_map.buffer);
    release_surface(&picture->surface);
    free(picture);
}

OSType air14_avp_pixel_format(bool high_depth, bool full_range) {
    if (high_depth)
        return full_range ? kCVPixelFormatType_420YpCbCr10BiPlanarFullRange :
                            kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange;
    return full_range ? kCVPixelFormatType_420YpCbCr8BiPlanarFullRange :
                        kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
}

static IOSurfaceRef create_image(unsigned width, unsigned height, unsigned hbd, bool full_range) {
    const unsigned bytes = 1U << hbd;
    const unsigned stride = ((width * bytes + 127U) & ~127U);
    const unsigned y_size = stride * ((height + 31U) & ~31U);
    const unsigned uv_height = (height + 1) / 2;
    const unsigned uv_size = stride * ((uv_height + 31U) & ~31U);
    const OSType format = air14_avp_pixel_format(hbd != 0, full_range);
    IOSurfaceRef image = IOSurfaceCreate((__bridge CFDictionaryRef)@{
        (__bridge NSString *)kIOSurfaceWidth: @(width),
        (__bridge NSString *)kIOSurfaceHeight: @(height),
        (__bridge NSString *)kIOSurfacePixelFormat: @(format),
        (__bridge NSString *)kIOSurfaceAllocSize: @(y_size + uv_size),
        (__bridge NSString *)kIOSurfacePlaneInfo: @[
            @{
                (__bridge NSString *)kIOSurfacePlaneWidth: @(width),
                (__bridge NSString *)kIOSurfacePlaneHeight: @(height),
                (__bridge NSString *)kIOSurfacePlaneBytesPerElement: @(bytes),
                (__bridge NSString *)kIOSurfacePlaneBytesPerRow: @(stride),
                (__bridge NSString *)kIOSurfacePlaneOffset: @0,
                (__bridge NSString *)kIOSurfacePlaneSize: @(y_size),
            },
            @{
                (__bridge NSString *)kIOSurfacePlaneWidth: @((width + 1) / 2),
                (__bridge NSString *)kIOSurfacePlaneHeight: @(uv_height),
                (__bridge NSString *)kIOSurfacePlaneBytesPerElement: @(2 * bytes),
                (__bridge NSString *)kIOSurfacePlaneBytesPerRow: @(stride),
                (__bridge NSString *)kIOSurfacePlaneOffset: @(y_size),
                (__bridge NSString *)kIOSurfacePlaneSize: @(uv_size),
            },
        ],
    });
    if (!image) return NULL;
    if (IOSurfaceGetPlaneCount(image) != 2 || IOSurfaceGetWidth(image) != width ||
        IOSurfaceGetHeight(image) != height || IOSurfaceGetPixelFormat(image) != format ||
        IOSurfaceGetBytesPerRowOfPlane(image, 0) != stride ||
        IOSurfaceGetBytesPerRowOfPlane(image, 1) != stride || IOSurfaceGetAllocSize(image) < y_size + uv_size) {
        CFRelease(image);
        return NULL;
    }
    return image;
}

static Air14NativeVideoResource bind_plane(Air14MediaSession *session, IOSurfaceRef image,
                                           unsigned index, unsigned hbd, uint32_t *id) {
    struct SurfaceDescriptor {
        uint32_t type;
        uint32_t flags;
        uint16_t width, height, depth;
        uint8_t reserved0[0x20 - 0x0e];
        uint16_t mapping;
        uint8_t reserved1, bytes_per_element;
        uint8_t reserved2[0x40 - 0x24];
        uint32_t surface_id, plane, reserved3, options;
        uint8_t tail[0xec8 - 0x50];
    } descriptor = {
        .type = 0x82, .width = (uint16_t)IOSurfaceGetWidth(image),
        .height = (uint16_t)(IOSurfaceGetHeight(image) >> index), .depth = 1,
        .mapping = 0x101, .bytes_per_element = 1U << hbd,
        .surface_id = IOSurfaceGetID(image), .plane = index, .options = 0xc0,
    };
    _Static_assert(sizeof(descriptor) == 0xec8 && offsetof(struct SurfaceDescriptor, surface_id) == 0x40,
                   "Intel 25G332 IOSurface resource descriptor");
    Air14NativeVideoResource resource = IOAccelResourceCreate(air14_media_shared(session), &descriptor, sizeof(descriptor));
    bool client = false;
    const uint32_t resource_id = air14VideoResourceID(resource, &client);
    if (!resource || !client || !resource_id || resource_id > UINT16_MAX) {
        if (resource) IOAccelResourceRelease(resource);
        return NULL;
    }
    *id = resource_id;
    return resource;
}

static int allocate_surface(Air14MediaSession *session, VideoSurface *surface, unsigned width, unsigned height,
                            unsigned hbd, bool full_range) {
    surface->image = create_image(width, height, hbd, full_range);
    if (!surface->image) return kIOReturnNoMemory;
    uint32_t plane_id[2];
    for (unsigned i = 0; i < 2; ++i) {
        surface->plane[i] = bind_plane(session, surface->image, i, hbd, &plane_id[i]);
        if (!surface->plane[i]) return kIOReturnBadMedia;
    }
    const int status = IOSurfaceBindAccel(surface->image, air14_media_accelerator_id(session), 0);
    if (status) return status;
    surface->id = plane_id[0] | (plane_id[1] << 16);
    return 0;
}

static int allocate_picture(Air14MediaSession *session, DecodedPicture **out, unsigned width, unsigned height,
                            unsigned hbd, const Air14AVPInputPicture *input) {
    DecodedPicture *picture = calloc(1, sizeof(*picture));
    if (!picture) return kIOReturnNoMemory;
    picture->references = 1;
    *out = picture;
    picture->workspace = allocate_buffer(session, input->job.workspace_bytes);
    if (!picture->workspace) return kIOReturnNoMemory;
    const int initialized = air14_avp_initialize_workspace(&input->job, input->base_q, input->bitstream,
        input->bitstream_bytes, picture->workspace->mapping, picture->workspace->size);
    if (initialized) return initialized;
    return allocate_surface(session, &picture->surface, width, height, hbd, input->full_range);
}

typedef struct {
    uint32_t words[AIR14_MEDIA_PAGE_WORDS];
    Air14MediaFixup fixups[AIR14_MEDIA_MAX_FIXUPS];
    unsigned count;
    unsigned fixup_count;
} CommandPage;

static void bind_resource(CommandPage *page, unsigned word, uint32_t mode, uint32_t id, uint32_t offset) {
    page->fixups[page->fixup_count++] = (Air14MediaFixup){
        .location = (word << 5) | mode, .resource_id = id, .offset = offset,
    };
}

static void bind_layout(CommandPage *page, unsigned word, unsigned index, unsigned format, uint32_t id) {
    page->words[word + 1] = 0;
    page->words[word + 2] = format << 27;
    bind_resource(page, word + 1, 0x80000013, id, index << 28);
    bind_resource(page, word + 2, 0x80000015, id, format << 27);
}

static const uint32_t prefix[] = {0x13000082, 0, 0, 0, 0, 0x10000002, 0, 0, 1, 0};
static const uint32_t suffix[] = {
    0x12080002, 0x800, 0, 0, 0x12080002, 0x868, 0, 0,
    0x10000002, 0, 0, 0xff, 0, 0x13000002, 0, 0, 0, 0, 0x05000000,
};
enum { prefix_length = sizeof(prefix) / sizeof(*prefix), suffix_length = sizeof(suffix) / sizeof(*suffix) };
_Static_assert(prefix_length + AIR14_AVP_BATCH_DWORDS + suffix_length <= AIR14_MEDIA_PAGE_WORDS,
               "AVP words must fit the native command page");
_Static_assert(AIR14_AVP_MAX_BINDINGS + 22 < AIR14_MEDIA_MAX_FIXUPS,
               "AVP locations must fit the native sideband");

static bool make_job_bindings(const Air14AVPDecoder *decoder, DecodedPicture *current,
                              const Air14AVPJob *job, unsigned format, uint32_t intra_bc, CommandPage *page) {
    const unsigned pipe = job->pipe_word;
    const bool update_map = (job->words[pipe + 188 + 6 + 4] & (1U << 13)) != 0;
    bool used_intra_bc = false;
    for (unsigned i = 0; i < job->binding_count; ++i) {
        const Air14AVPBinding *binding = &job->bindings[i];
        if (!binding->bytes || binding->word <= pipe || binding->word > pipe + 189 ||
            binding->reference_slot >= AIR14_AVP_DPB_SLOTS) return false;
        const unsigned word = prefix_length + binding->word;
        const uint32_t mode = binding->written ? 0x11 : 1;
        if (binding->buffer == AIR14_AVP_OUTPUT) {
            bind_resource(page, word, mode | 0x80000000U, current->surface.id, 0);
            continue;
        }
        if (binding->buffer == AIR14_AVP_INTRA_BC) {
            if (!intra_bc || used_intra_bc || binding->word != pipe + 24 || !binding->written || binding->offset)
                return false;
            bind_resource(page, word, mode | 0x80000000U, intra_bc, 0);
            used_intra_bc = true;
            continue;
        }
        const DecodedPicture *prior = decoder->dpb[binding->reference_slot];
        Slice slice;
        switch (binding->buffer) {
            case AIR14_AVP_WORKSPACE:
            case AIR14_AVP_CURRENT_MOTION:
                slice = (Slice){current->workspace, binding->offset, binding->bytes};
                break;
            case AIR14_AVP_REFERENCE_SURFACE: {
                if (!prior || !job->inter || binding->written || binding->word < pipe + 3 ||
                    binding->word > pipe + 15 || !((binding->word - pipe) & 1U)) return false;
                const unsigned ref = (binding->word - pipe - 3) / 2;
                bind_layout(page, prefix_length + 21 + 5 * ref, 7 + ref, format, prior->surface.id);
                bind_resource(page, word, mode | 0x80000000U, prior->surface.id, 0);
                continue;
            }
            case AIR14_AVP_REFERENCE_CDF:
                if (!prior) return false;
                slice = prior->cdf;
                break;
            case AIR14_AVP_REFERENCE_MOTION:
                if (!prior) return false;
                slice = prior->motion;
                break;
            case AIR14_AVP_REFERENCE_SEGMENT_MAP:
                if (!prior) return false;
                slice = prior->segment_map;
                break;
            default:
                return false;
        }
        if (!slice.buffer || slice.offset > slice.buffer->size ||
            slice.bytes > slice.buffer->size - slice.offset || slice.bytes < binding->bytes) return false;
        if (binding->word == pipe + 30 ||
            (binding->word == pipe + 27 && job->updated_cdf_offset == AIR14_AVP_ABSENT_OFFSET))
            set_slice(&current->cdf, slice);
        if (binding->word == pipe + 36 || (binding->word == pipe + 33 && !update_map))
            set_slice(&current->segment_map, slice);
        if (binding->word == pipe + 56) set_slice(&current->motion, slice);
        bind_resource(page, word, mode, slice.buffer->id, slice.offset);
    }
    return current->cdf.buffer && current->motion.buffer && used_intra_bc == (intra_bc != 0);
}

static bool valid_tiles(const Air14AVPInputPicture *input) {
    if (!input->tiles || !input->tile_count || input->tile_count > AIR14_AVP_MAX_TILES) return false;
    size_t offset = 0;
    for (unsigned i = 0; i < input->tile_count; ++i) {
        const Air14AVPTilePacket *tile = &input->tiles[i];
        if (tile->coding[0] != 0x71950004 || (tile->coding[1] & 0xfffU) != i ||
            ((tile->coding[4] >> 29) & 1U) != (i + 1 == input->tile_count) ||
            tile->object[0] != 0x71a00001 || tile->object[2] != offset ||
            !tile->object[1] || tile->object[1] > input->bitstream_bytes - offset)
            return false;
        offset += tile->object[1];
    }
    return offset == input->bitstream_bytes;
}

static int submit_tiles(Air14AVPDecoder *decoder, const Air14AVPInputPicture *input, CommandPage *page) {
    const unsigned tile_word = prefix_length + input->job.dwords - 19;
    volatile uint32_t *completion = (volatile uint32_t *)decoder->status_buffer->mapping;
    int status = 0;
    for (unsigned i = 0; !status && i < input->tile_count; ++i) {
        const Air14AVPTilePacket *tile = &input->tiles[i];
        // A native video batch processes one tile. All tiles of this picture
        // share the same surface, row-store buffers, bitstream and CDF.
        memcpy(page->words + tile_word, tile->coding, sizeof(tile->coding));
        memcpy(page->words + tile_word + 6, tile->object, sizeof(tile->object));
        completion[2] = 0;
        completion[4] = 0;
        completion[5] = 0;
        status = air14_media_submit(decoder->session, page->words, page->count, page->fixups, page->fixup_count);
        if (!status && completion[2] != 0xff) status = kIOReturnIOError;
        if (status)
            fprintf(stderr, "owned_avp_tile=%u status=%#x completion=%#x,%#x,%#x\n",
                    i, (unsigned)status, completion[2], completion[4], completion[5]);
    }
    return status;
}

static void clear_dpb(Air14AVPDecoder *decoder) {
    for (unsigned i = 0; i < AIR14_AVP_DPB_SLOTS; ++i) {
        release_picture(decoder->dpb[i]);
        decoder->dpb[i] = NULL;
    }
}

static void refresh_slots(Air14AVPDecoder *decoder, DecodedPicture *picture, unsigned slots) {
    for (unsigned i = 0; i < AIR14_AVP_DPB_SLOTS; ++i) {
        if (!(slots & (1U << i))) continue;
        ++picture->references;
        release_picture(decoder->dpb[i]);
        decoder->dpb[i] = picture;
    }
}

static int decode_picture(Air14AVPDecoder *decoder, const Air14AVPInputPicture *input, IOSurfaceRef *image) {
    const Air14AVPJob *job = &input->job;
    const unsigned pipe = job->pipe_word;
    if ((job->inter ? pipe != 56 : pipe != 16 && pipe != 21) || job->words[pipe] != 0x718200ba ||
        job->dwords < pipe + 298 || job->dwords > AIR14_AVP_BATCH_DWORDS ||
        job->words[job->dwords - 1] != 0x05000000 || job->binding_count > AIR14_AVP_MAX_BINDINGS ||
        !job->workspace_bytes || job->workspace_bytes > 64 * 1024 * 1024 || job->refresh_slots > UINT8_MAX)
        return kIOReturnBadArgument;
    const unsigned format = job->words[13] >> 27;
    const uint32_t dimensions = job->words[pipe + 188 + 6 + 1];
    const unsigned width = (dimensions & 0xffffU) + 1, height = (dimensions >> 16) + 1;
    const bool intra_copy = (job->words[pipe + 188 + 6 + 3] & (1U << 23)) != 0;
    if (intra_copy != (!job->inter && pipe == 21) ||
        (intra_copy && (job->words[16] != 0x71810003 || (job->words[17] >> 28) != 14 ||
                        job->words[18] >> 27 != format))) return kIOReturnBadArgument;
    if ((format != 4 && format != 13) || width < 16 || width > 8192 || height < 16 || height > 8192 ||
        ((width | height) & 1U)) return kIOReturnUnsupported;
    if (!valid_tiles(input)) return kIOReturnBadArgument;

    DecodedPicture *picture = NULL;
    VideoSurface intra_bc = {0};
    int status = allocate_picture(decoder->session, &picture, width, height, format == 13, input);
    if (!status && intra_copy)
        status = allocate_surface(decoder->session, &intra_bc, width, height, format == 13, input->full_range);
    if (status) {
        fprintf(stderr, "owned_avp_allocate status=%#x\n", (unsigned)status);
        release_surface(&intra_bc);
        release_picture(picture);
        return status;
    }
    CommandPage page = {0};
    const unsigned end = prefix_length + job->dwords - 1;
    memcpy(page.words, prefix, sizeof(prefix));
    memcpy(page.words + prefix_length, job->words, (job->dwords - 1) * sizeof(*page.words));
    memcpy(page.words + end, suffix, sizeof(suffix));
    page.count = end + suffix_length;
    const uint32_t id = decoder->status_buffer->id;
    bind_resource(&page, 6, 0x11, id, 8);
    bind_layout(&page, prefix_length + 11, 0, format, picture->surface.id);
    page.words[prefix_length + pipe + 20] = 0x41a;
    if (job->inter) {
        bind_layout(&page, prefix_length + 16, 6, format, picture->surface.id);
        page.words[prefix_length + pipe + 17] = 0x40e;
    }
    if (intra_copy) bind_layout(&page, prefix_length + 16, 14, format, intra_bc.id);
    if (!make_job_bindings(decoder, picture, job, format, intra_bc.id, &page)) {
        release_surface(&intra_bc);
        release_picture(picture);
        return kIOReturnBadMedia;
    }
    bind_resource(&page, end + 2, 0x11, id, 16);
    bind_resource(&page, end + 6, 0x11, id, 20);
    bind_resource(&page, end + 9, 0x11, id, 8);
    status = submit_tiles(decoder, input, &page);
    release_surface(&intra_bc);
    if (!status) {
        refresh_slots(decoder, picture, job->refresh_slots);
        if (input->show) *image = (IOSurfaceRef)CFRetain(picture->surface.image);
    }
    release_picture(picture);
    return status;
}

static int show_existing(Air14AVPDecoder *decoder, const Air14AVPInputPicture *input, IOSurfaceRef *image) {
    const unsigned slot = (unsigned)input->displayed_slot;
    if (slot >= AIR14_AVP_DPB_SLOTS || !input->show || input->tile_count ||
        (input->job.refresh_slots != 0 && input->job.refresh_slots != UINT8_MAX))
        return kIOReturnBadArgument;
    DecodedPicture *picture = decoder->dpb[slot];
    if (!picture) return kIOReturnNotFound;
    *image = (IOSurfaceRef)CFRetain(picture->surface.image);
    refresh_slots(decoder, picture, input->job.refresh_slots);
    return 0;
}

int air14_avp_decoder_open(Air14AVPDecoder **destination, uint64_t registry_id) {
    if (!destination) return kIOReturnBadArgument;
    *destination = NULL;
    Air14AVPDecoder *decoder = calloc(1, sizeof(*decoder));
    if (!decoder) return kIOReturnNoMemory;
    int status = air14_media_open(&decoder->session, registry_id);
    if (!status) {
        decoder->status_buffer = allocate_buffer(decoder->session, 4096);
        if (!decoder->status_buffer) status = kIOReturnNoMemory;
    }
    if (status) {
        air14_avp_decoder_close(&decoder);
        return status;
    }
    *destination = decoder;
    return 0;
}

int air14_avp_decoder_decode(Air14AVPDecoder *decoder, const Air14AVPInputPicture *input, IOSurfaceRef *image) {
    if (!decoder || !input || !image) return kIOReturnBadArgument;
    *image = NULL;
    if (!decoder->status) {
        @autoreleasepool {
            if (input->new_sequence) clear_dpb(decoder);
            decoder->status = input->displayed_slot < 0 ? decode_picture(decoder, input, image) :
                show_existing(decoder, input, image);
        }
    }
    return decoder->status;
}

void air14_avp_decoder_close(Air14AVPDecoder **decoder) {
    if (!decoder || !*decoder) return;
    Air14AVPDecoder *state = *decoder;
    clear_dpb(state);
    release_buffer(state->status_buffer);
    air14_media_close(&state->session);
    free(state);
    *decoder = NULL;
}
