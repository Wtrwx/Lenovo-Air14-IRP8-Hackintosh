#include "vp9_decode.h"

#include <algorithm>
#include <limits>

namespace air14::vp9 {
namespace {

class Bits {
public:
    Bits(const uint8_t *data, size_t size) : data(data), size(size) {}

    unsigned read(unsigned count) {
        if (count > 32 || count > size * 8 - position) {
            valid = false;
            return 0;
        }
        uint32_t value = 0;
        for (unsigned i = 0; i < count; ++i, ++position)
            value = (value << 1) | ((data[position / 8] >> (7 - position % 8)) & 1U);
        return value;
    }

    int readSigned(unsigned count) {
        const int value = static_cast<int>(read(count));
        return read(1) ? -value : value;
    }

    uint8_t probability() { return read(1) ? static_cast<uint8_t>(read(8)) : 255; }
    size_t bytesRead() const { return (position + 7) / 8; }
    bool ok() const { return valid; }
    bool align() { return read((8 - position % 8) % 8) == 0 && ok(); }

private:
    const uint8_t *data;
    size_t size;
    size_t position = 0;
    bool valid = true;
};

bool colorConfig(Bits &bits, Picture &picture) {
    picture.depth = picture.profile == 2 ? 10 + 2 * bits.read(1) : 8;
    picture.colorSpace = bits.read(3);
    picture.fullRange = bits.read(1);
    return picture.colorSpace != 7 && picture.depth != 12 && bits.ok();
}

void codedSize(Bits &bits, Picture &picture) {
    picture.width = bits.read(16) + 1;
    picture.height = bits.read(16) + 1;
}

void renderSize(Bits &bits, Picture &picture) {
    const bool explicitSize = bits.read(1);
    picture.renderWidth = explicitSize ? bits.read(16) + 1 : picture.width;
    picture.renderHeight = explicitSize ? bits.read(16) + 1 : picture.height;
}

void readLoopFilter(Bits &bits, LoopFilter &filter) {
    filter.level = bits.read(6);
    filter.sharpness = bits.read(3);
    filter.useDeltas = bits.read(1);
    if (!filter.useDeltas || !bits.read(1)) return;
    for (auto &delta : filter.referenceDelta) {
        if (bits.read(1)) delta = bits.readSigned(6);
    }
    for (auto &delta : filter.modeDelta) {
        if (bits.read(1)) delta = bits.readSigned(6);
    }
}

void readSegments(Bits &bits, Segmentation &segmentation) {
    segmentation.enabled = bits.read(1);
    segmentation.updateMap = false;
    segmentation.temporal = false;
    if (!segmentation.enabled) return;
    segmentation.updateMap = bits.read(1);
    if (segmentation.updateMap) {
        for (auto &prob : segmentation.treeProb) prob = bits.probability();
        segmentation.temporal = bits.read(1);
        for (auto &prob : segmentation.predictionProb)
            prob = segmentation.temporal ? bits.probability() : 255;
    }
    if (!bits.read(1)) return;
    segmentation.absolute = bits.read(1);
    static constexpr std::array<unsigned, 4> depth{8, 6, 2, 0};
    for (auto &segment : segmentation.segments) {
        for (size_t i = 0; i < depth.size(); ++i) {
            segment.enabled[i] = bits.read(1);
            segment.value[i] = !segment.enabled[i] ? 0 :
                i < 2 ? bits.readSigned(depth[i]) : static_cast<int>(bits.read(depth[i]));
        }
    }
}

void tileLayout(Bits &bits, Frame &frame) {
    const unsigned superblocks = (frame.picture.width + 63) / 64;
    while ((64U << frame.log2Columns) < superblocks) ++frame.log2Columns;
    unsigned maximum = 0;
    while ((superblocks >> maximum) >= 4) ++maximum;
    if (maximum) --maximum;
    while (frame.log2Columns < maximum && bits.read(1)) ++frame.log2Columns;
    if (bits.read(1)) frame.log2Rows = 1 + bits.read(1);
}

uint32_t bigEndian32(const uint8_t *data) {
    return (uint32_t(data[0]) << 24) | (uint32_t(data[1]) << 16) | (uint32_t(data[2]) << 8) | data[3];
}

bool readTiles(Frame &frame, std::array<Tile, 256> &tiles) {
    size_t offset = frame.headerBytes + frame.firstPartitionBytes;
    const size_t count = size_t(1) << (frame.log2Columns + frame.log2Rows);
    if (count > tiles.size() || offset >= frame.size) return false;
    for (size_t i = 0; i < count; ++i) {
        size_t length = frame.size - offset;
        if (i + 1 < count) {
            if (length < 4) return false;
            length = bigEndian32(frame.data + offset);
            offset += 4;
        }
        if (!length || length > frame.size - offset) return false;
        tiles[i] = {offset, length};
        offset += length;
    }
    frame.tiles = tiles.data();
    frame.tileCount = count;
    return offset == frame.size;
}

} // namespace

void DecoderInput::reset() {
    *this = DecoderInput{};
}

bool DecoderInput::readFrame(const uint8_t *data, size_t size, FrameSink sink, void *opaque) {
    Bits bits(data, size);
    if (bits.read(2) != 2) return false;
    Frame frame;
    frame.data = data;
    frame.size = size;
    frame.previous = previous;
    Picture &picture = frame.picture;
    picture.profile = bits.read(1);
    picture.profile |= bits.read(1) << 1;
    if (picture.profile != 0 && picture.profile != 2) return false;
    if (bits.read(1)) {
        frame.existingIndex = bits.read(3);
        const Picture &existing = references[frame.existingIndex];
        if (!existing.width || picture.profile != existing.profile || !bits.ok()) return false;
        picture = existing;
        picture.shown = true;
        return sink(opaque, frame);
    }

    picture.inter = bits.read(1);
    picture.shown = bits.read(1);
    frame.errorResilient = bits.read(1);
    if (!picture.inter) {
        if (bits.read(24) != 0x498342 || !colorConfig(bits, picture)) return false;
        codedSize(bits, picture);
        frame.refreshMask = 255;
    } else {
        picture.intraOnly = !picture.shown && bits.read(1);
        if (!frame.errorResilient) frame.resetContext = bits.read(2);
        if (picture.intraOnly) {
            if (bits.read(24) != 0x498342) return false;
            if (picture.profile && !colorConfig(bits, picture)) return false;
            if (!picture.profile) {
                picture.depth = 8;
                picture.colorSpace = 1; // BT.601 for a profile 0 intra-only frame.
            }
            frame.refreshMask = bits.read(8);
            codedSize(bits, picture);
        } else {
            frame.refreshMask = bits.read(8);
            for (unsigned i = 0; i < frame.references.size(); ++i) {
                frame.referenceIndex[i] = bits.read(3);
                frame.referenceSign |= bits.read(1) << i;
                const Picture &reference = references[frame.referenceIndex[i]];
                if (!reference.width || reference.profile != picture.profile) return false;
                frame.references[i] = reference;
            }
            picture.depth = frame.references[0].depth;
            picture.colorSpace = frame.references[0].colorSpace;
            picture.fullRange = frame.references[0].fullRange;
            for (const auto &reference : frame.references) {
                if (reference.depth != picture.depth) return false;
                if (bits.read(1)) {
                    picture.width = reference.width;
                    picture.height = reference.height;
                    break;
                }
            }
            if (!picture.width) codedSize(bits, picture);
        }
    }
    renderSize(bits, picture);
    if (picture.inter && !picture.intraOnly) {
        frame.allowHighPrecisionMV = bits.read(1);
        // VP9 literal order is smooth, regular, sharp, bilinear. Gen12
        // MCOMP_FILTER_TYPE orders regular before smooth.
        static constexpr std::array<unsigned, 4> filters{1, 0, 2, 3};
        frame.interpolationFilter = bits.read(1) ? 4 : filters[bits.read(2)];
    }
    frame.parallel = true;
    if (!frame.errorResilient) {
        frame.refreshContext = bits.read(1);
        frame.parallel = bits.read(1);
    }
    frame.contextIndex = bits.read(2);
    if (picture.inter && !picture.intraOnly && !frame.errorResilient) {
        frame.filter = filter;
        frame.segmentation = segmentation;
    }
    readLoopFilter(bits, frame.filter);
    frame.baseQ = bits.read(8);
    for (auto &delta : frame.quantDelta) delta = bits.read(1) ? bits.readSigned(4) : 0;
    readSegments(bits, frame.segmentation);
    tileLayout(bits, frame);
    frame.firstPartitionBytes = bits.read(16);
    if (!bits.align()) return false;
    frame.headerBytes = bits.bytesRead();
    if (!frame.firstPartitionBytes || frame.firstPartitionBytes > size - frame.headerBytes) return false;
    std::array<Tile, 256> tiles;
    if (!readTiles(frame, tiles) || !sink(opaque, frame)) return false;

    filter = frame.filter;
    segmentation = frame.segmentation;
    previous = picture;
    for (unsigned i = 0; i < references.size(); ++i) {
        if (frame.refreshMask & (1U << i)) references[i] = picture;
    }
    return true;
}

bool DecoderInput::feed(const uint8_t *data, size_t size, FrameSink sink, void *opaque) {
    if (!data || !size || size > std::numeric_limits<size_t>::max() / 8 || !sink) return false;
    const uint8_t marker = data[size - 1];
    if ((marker & 0xe0) != 0xc0) return readFrame(data, size, sink, opaque);
    const size_t count = (marker & 7) + 1;
    const size_t magnitude = ((marker >> 3) & 3) + 1;
    const size_t indexSize = 2 + count * magnitude;
    if (size < indexSize || data[size - indexSize] != marker)
        return readFrame(data, size, sink, opaque);

    const size_t payloadSize = size - indexSize;
    const uint8_t *index = data + payloadSize + 1;
    std::array<size_t, 8> lengths{};
    size_t offset = 0;
    for (size_t i = 0; i < count; ++i) {
        for (size_t j = 0; j < magnitude; ++j) lengths[i] |= size_t(*index++) << (8 * j);
        if (!lengths[i] || lengths[i] > payloadSize - offset) return false;
        offset += lengths[i];
    }
    if (offset != payloadSize) return false;

    offset = 0;
    for (size_t i = 0; i < count; ++i) {
        if (!readFrame(data + offset, lengths[i], sink, opaque)) return false;
        offset += lengths[i];
    }
    return true;
}

} // namespace air14::vp9
