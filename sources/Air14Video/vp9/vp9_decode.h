#ifndef AIR14_VP9_DECODE_H
#define AIR14_VP9_DECODE_H

#include <array>
#include <cstddef>
#include <cstdint>

namespace air14::vp9 {

struct Picture {
    unsigned width = 0, height = 0;
    unsigned renderWidth = 0, renderHeight = 0;
    unsigned profile = 0, depth = 0;
    unsigned colorSpace = 0;
    bool fullRange = false;
    bool inter = false;
    bool intraOnly = false;
    bool shown = false;
};

struct LoopFilter {
    unsigned level = 0, sharpness = 0;
    bool useDeltas = false;
    std::array<int, 4> referenceDelta{1, 0, -1, -1};
    std::array<int, 2> modeDelta{0, 0};
};

struct Segment {
    std::array<int, 4> value{};
    std::array<bool, 4> enabled{};
};

struct Segmentation {
    bool enabled = false, updateMap = false, temporal = false, absolute = false;
    std::array<uint8_t, 7> treeProb{255, 255, 255, 255, 255, 255, 255};
    std::array<uint8_t, 3> predictionProb{255, 255, 255};
    std::array<Segment, 8> segments{};
};

struct Tile {
    size_t offset, length;
};

struct Frame {
    Picture picture;
    Picture previous;
    std::array<Picture, 3> references{};
    std::array<unsigned, 3> referenceIndex{};
    unsigned referenceSign = 0;
    unsigned existingIndex = 8;
    unsigned refreshMask = 0;
    unsigned resetContext = 0, contextIndex = 0;
    unsigned interpolationFilter = 0;
    bool errorResilient = false, refreshContext = false, parallel = false;
    bool allowHighPrecisionMV = false;
    LoopFilter filter;
    unsigned baseQ = 0;
    std::array<int, 3> quantDelta{};
    Segmentation segmentation;
    unsigned log2Columns = 0, log2Rows = 0;
    size_t headerBytes = 0, firstPartitionBytes = 0;
    // The frame bytes and tile descriptors are valid during the sink call.
    const uint8_t *data = nullptr;
    size_t size = 0;
    const Tile *tiles = nullptr;
    size_t tileCount = 0;

    bool showExisting() const { return existingIndex < 8; }
};

// Return false to decline a frame without committing its reference updates.
using FrameSink = bool (*)(void *, const Frame &);

class DecoderInput {
public:
    bool feed(const uint8_t *data, size_t size, FrameSink sink, void *opaque);
    void reset();
private:
    bool readFrame(const uint8_t *data, size_t size, FrameSink sink, void *opaque);
    std::array<Picture, 8> references{};
    Picture previous;
    LoopFilter filter;
    Segmentation segmentation;
};

struct Gen12PicturePackets {
    std::array<uint32_t, 42> picture;
    std::array<uint32_t, 3> bitstream;
};

// The resource-dependent commands and context ownership are handled separately.
bool writeGen12Picture(const Frame &frame, Gen12PicturePackets &out);

} // namespace air14::vp9
#endif
