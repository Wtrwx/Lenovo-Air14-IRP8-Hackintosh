#include "air14_vdenc_batch.h"

#include <IOKit/IOReturn.h>
#include <string.h>

enum {
    batch_end = 0x05000000,
    mfx_pipe_mode = 0x70000003,
    mfx_surface_state = 0x70010004,
    avc_image_state = 0x71000013,
    avc_slice_state = 0x71030009,
    legacy_pipe_mode = 0x70800000,
    vdenc_pipe_mode = 0x70800004,
    vdenc_src_surface = 0x70810004,
    vdenc_ref_surface = 0x70820004,
    vdenc_ds_surface = 0x70830004,
    short_address = 0x70840023,
    gen12_address = 0x70840045,
    short_walker = 0x70870002,
    gen12_walker = 0x70870019,
    address_words = 71,
    walker_words = 27,
    fixup_word_bits = 0xfffffU << 5,
};

static const uint32_t avc_nv12_mode[] = {vdenc_pipe_mode, 0x82, 0x002b030a, 0x07000303, 0, 0};

static unsigned packet_words(uint32_t header) {
    if ((header >> 29) == 3)
        return ((header >> 27) & 3) == 1 ? 1 : (header & 4095) + 2;
    switch (header) {
        case 0:
        case batch_end:
            return 1;
        case 0x10000003: // MI_STORE_DATA_IMM
        case 0x13000003: // MI_FLUSH_DW
        case 0x13000083:
            return 5;
        case 0x12000002: // MI_STORE_REGISTER_MEM
            return 4;
        default:
            return 0;
    }
}

static int relocate_fixups(Air14VDEncBatch *page, const Air14MediaFixup *fixups, unsigned count,
                           const uint16_t *destinations, unsigned input_words) {
    for (unsigned i = 0; i < count; ++i) {
        const Air14MediaFixup *original = &fixups[i];
        const unsigned word = (original->location & fixup_word_bits) >> 5;
        if (!word || word >= input_words - 1 || !original->resource_id ||
            original->reserved[0] || original->reserved[1]) return kIOReturnBadArgument;
        page->fixups[i] = *original;
        page->fixups[i].location = (original->location & ~fixup_word_bits) | ((uint32_t)destinations[word] << 5);
    }
    page->fixup_count = count;
    return 0;
}

static bool repair_surface(uint32_t *output, const uint32_t *vdenc, const uint32_t *mfx,
                           unsigned padded_width, unsigned padded_height) {
    static const uint32_t mfx_format = 0x48000003; // NV12 with chroma interleave in DW3[27].
    static const uint32_t vdenc_format = 0x20000003; // NV12 is 4 in DW3[31:27].
    static const uint32_t pitch_bits = 0x000ffff8;
    if (!mfx || vdenc[1] || vdenc[2] != mfx[2] || vdenc[4] != mfx[4] || vdenc[5] != mfx[5]) return false;
    const uint32_t layout = vdenc[3];
    const uint32_t pitch = ((layout & pitch_bits) >> 3) + 1;
    const uint32_t expected = mfx[3];
    if ((expected & ~pitch_bits) != mfx_format ||
        (layout != expected && layout != ((expected & pitch_bits) | vdenc_format)) ||
        (vdenc[2] & 15) || ((vdenc[2] >> 4) & 16383) + 1 != padded_width ||
        (vdenc[2] >> 18) + 1 != padded_height || pitch < padded_width || (pitch & 127) ||
        vdenc[4] != vdenc[5] || vdenc[4] < padded_height || vdenc[4] > ((padded_height + 31) & ~31U))
        return false;
    output[3] = (expected & pitch_bits) | vdenc_format;
    return true;
}

static bool repair_slice(uint32_t *slice, unsigned width, unsigned height, unsigned start, unsigned end, bool mbaff) {
    const bool last = (slice[6] & (1U << 19)) != 0;
    if (last != (end == height)) return false;
    const unsigned native_start = mbaff ? start * 2 : start;
    const unsigned native_end = mbaff && !last ? end * 2 : end;
    if (native_start > UINT8_MAX || start * width > 0x7fff ||
        slice[4] != ((native_start << 24) | ((native_start * width) & 0x7fff)) ||
        slice[5] != native_end << 16) return false;
    slice[4] = (start << 24) | (start * width);
    slice[5] = end << 16;
    return true;
}

int air14_vdenc_expand_avc(const uint32_t *words, unsigned count, unsigned width, unsigned height,
                          const Air14MediaFixup *fixups, unsigned fixup_count, Air14VDEncBatch *destination) {
    if (!words || !destination || count < 2 || count > AIR14_MEDIA_PAGE_WORDS || words[count - 1] != batch_end ||
        !width || !height || width > 4096 || height > 4096 ||
        fixup_count > AIR14_MEDIA_MAX_FIXUPS || (fixup_count && !fixups)) return kIOReturnBadArgument;

    Air14VDEncBatch page = {0};
    uint16_t destinations[AIR14_MEDIA_PAGE_WORDS];
    const unsigned mb_width = (width + 15) / 16;
    const unsigned mb_height = (height + 15) / 16;
    bool mfx_avc = false, vdenc_avc = false, addresses = false, image = false;
    bool mbaff = false;
    const uint32_t *mfx_surfaces[3] = {0};
    unsigned vdenc_surfaces = 0;
    uint32_t *slice = NULL;
    unsigned walker_row = 0;
    for (unsigned source = 0; source < count;) {
        const uint32_t *packet = words + source;
        const uint32_t header = packet[0];
        const unsigned length = packet_words(header);
        if (!length || length > count - source || (header == batch_end && source + 1 != count))
            return kIOReturnBadMedia;

        unsigned output_length = length;
        switch (header) {
            case mfx_pipe_mode:
                if (mfx_avc || (packet[1] & 0x201fU) != 0x2012U) return kIOReturnUnsupported;
                mfx_avc = true;
                break;
            case legacy_pipe_mode:
                if (!mfx_avc || vdenc_avc || packet[1] != avc_nv12_mode[1]) return kIOReturnUnsupported;
                vdenc_avc = true;
                output_length = sizeof(avc_nv12_mode) / sizeof(*avc_nv12_mode);
                break;
            case vdenc_pipe_mode:
                if (!mfx_avc || vdenc_avc || memcmp(packet, avc_nv12_mode, sizeof(avc_nv12_mode)))
                    return kIOReturnUnsupported;
                vdenc_avc = true;
                break;
            case mfx_surface_state: {
                unsigned slot;
                switch (packet[1]) {
                    case 4: slot = 0; break;
                    case 0: slot = 1; break;
                    case 5: slot = 2; break;
                    default: return kIOReturnUnsupported;
                }
                if (!mfx_avc || image || mfx_surfaces[slot]) return kIOReturnBadMedia;
                mfx_surfaces[slot] = packet;
                break;
            }
            case short_address:
            case gen12_address:
                if (!vdenc_avc || vdenc_surfaces != 7 || addresses || image) return kIOReturnBadMedia;
                addresses = true;
                output_length = address_words;
                break;
            case avc_image_state: {
                const uint32_t dimensions = packet[2];
                if (!addresses || image || (dimensions & 255) + 1 != mb_width ||
                    ((dimensions >> 16) & 255) + 1 != mb_height || (packet[1] & 0xffffU) != mb_width * mb_height ||
                    (packet[3] & 0x300) || (packet[4] & 5) != 4) return kIOReturnBadMedia;
                image = true;
                mbaff = (packet[4] & 2) != 0;
                break;
            }
            case avc_slice_state:
                if (!image || slice || walker_row == mb_height) return kIOReturnBadMedia;
                break;
            case short_walker:
            case gen12_walker: {
                const unsigned next_row = packet[2] & 0x3ff;
                if (!slice || packet[1] != walker_row || packet[2] != next_row || packet[3] ||
                    next_row <= walker_row || next_row > mb_height ||
                    !repair_slice(slice, mb_width, mb_height, walker_row, next_row, mbaff))
                    return kIOReturnBadMedia;
                if (header == gen12_walker && (packet[5] & 0xffffU) != width - 1)
                    return kIOReturnBadMedia;
                walker_row = next_row;
                slice = NULL;
                output_length = walker_words;
                break;
            }
        }
        if (output_length > AIR14_MEDIA_PAGE_WORDS - page.command_words) return kIOReturnNoSpace;
        uint32_t *out = page.words + page.command_words;
        memcpy(out, packet, length * sizeof(*out));
        if (header == legacy_pipe_mode) memcpy(out, avc_nv12_mode, sizeof(avc_nv12_mode));
        if (header == avc_image_state) out[4] &= ~2U;
        if (header == avc_slice_state) slice = out;
        if (header == vdenc_src_surface || header == vdenc_ref_surface || header == vdenc_ds_surface) {
            const unsigned slot = (header - vdenc_src_surface) >> 16;
            const unsigned scale = slot == 2 ? 4 : 16;
            if (!vdenc_avc || addresses || (vdenc_surfaces & (1U << slot)) ||
                !repair_surface(out, packet, mfx_surfaces[slot], mb_width * scale, mb_height * scale))
                return kIOReturnBadMedia;
            vdenc_surfaces |= 1U << slot;
        }
        if (header == short_address) out[0] = gen12_address;
        if (header == short_walker) {
            // Intel media-driver Gen12 AVC walker and command constructor.
            out[0] = gen12_walker;
            out[5] = width - 1;
            out[14] = 0x3f400000;
            out[16] = 0x003f3f3f;
        }
        for (unsigned word = 0; word < length; ++word)
            destinations[source + word] = (uint16_t)(page.command_words + word);
        source += length;
        page.command_words += output_length;
    }

    if (walker_row != mb_height) return kIOReturnBadMedia;
    const int status = relocate_fixups(&page, fixups, fixup_count, destinations, count);
    if (status) return status;
    *destination = page;
    return 0;
}

int air14_vdenc_prepare_native(uint32_t *commands, size_t command_bytes, uint32_t *sideband,
                              size_t sideband_bytes, unsigned width, unsigned height) {
    if (!commands || !sideband || command_bytes != AIR14_MEDIA_COMMAND_BYTES ||
        sideband_bytes != AIR14_MEDIA_SIDEBAND_BYTES) return kIOReturnBadArgument;

    const unsigned fixup_start = AIR14_MEDIA_FIXUP_START / sizeof(*sideband);
    const unsigned fence = AIR14_MEDIA_FIXUP_END / sizeof(*sideband);
    static const uint32_t header[] = {0x7ffc, 0x7fffc, 0x40a, 0, 0x20100, 0, 0x30000, 0};
    if (memcmp(sideband, header, sizeof(header)) || !sideband[8] || sideband[8] > UINT16_MAX ||
        sideband[9] != 0x04008200 || sideband[10] || sideband[11] ||
        sideband[fence] != 0x38000 || sideband[fence + 3] != 0x200 ||
        sideband[fence + 4] != command_bytes / sizeof(*commands)) return kIOReturnUnsupported;

    Air14MediaFixup fixups[AIR14_MEDIA_MAX_FIXUPS];
    unsigned fixup_count = 0, cursor = fixup_start;
    const unsigned fixup_words = sizeof(*fixups) / sizeof(*sideband);
    while (cursor < fence && sideband[cursor]) {
        if (fixup_count == AIR14_MEDIA_MAX_FIXUPS || fixup_words > fence - cursor)
            return kIOReturnBadMedia;
        memcpy(&fixups[fixup_count++], sideband + cursor, sizeof(*fixups));
        cursor += fixup_words;
    }
    for (; cursor < fence; ++cursor)
        if (sideband[cursor]) return kIOReturnBadMedia;

    Air14VDEncBatch expanded;
    const int status = air14_vdenc_expand_avc(commands, sideband[fence + 1], width, height,
                                             fixups, fixup_count, &expanded);
    if (status) return status;
    memcpy(commands, expanded.words, expanded.command_words * sizeof(*commands));
    memcpy(sideband + fixup_start, expanded.fixups, expanded.fixup_count * sizeof(*expanded.fixups));
    sideband[fence + 1] = expanded.command_words;
    return 0;
}
