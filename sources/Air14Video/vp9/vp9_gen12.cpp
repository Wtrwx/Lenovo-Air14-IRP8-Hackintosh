#include "vp9_decode.h"

#include <cstring>
#include <limits>

#include "mhw_vdbox_hcp_hwcmd_g12_X.h"

namespace air14::vp9 {
namespace {

using Gen12 = mhw_vdbox_hcp_g12_X;

bool validSize(const Picture &picture) {
    return picture.width > 0 && picture.height > 0 &&
           picture.width <= 0x4000 && picture.height <= 0x4000;
}

uint32_t dimensions(unsigned width, unsigned height) {
    return (width - 1) | ((height - 1) << 16);
}

uint32_t ratio(unsigned reference, unsigned current) {
    return uint32_t((uint64_t(reference) << 14) / current);
}

bool referenceGeometry(const Frame &frame, Gen12::HCP_VP9_PIC_STATE_CMD &packet) {
    const auto &picture = frame.picture;
    std::array<uint32_t, 3> scales{}, sizes{};
    for (size_t i = 0; i < frame.references.size(); ++i) {
        const Picture &ref = frame.references[i];
        if (!validSize(ref) || ref.profile != picture.profile || ref.depth != picture.depth) return false;
        if (ref.width > 2 * picture.width || ref.height > 2 * picture.height ||
            picture.width > 16 * ref.width || picture.height > 16 * ref.height) return false;
        scales[i] = ratio(ref.height, picture.height) | (ratio(ref.width, picture.width) << 16);
        sizes[i] = dimensions(ref.width, ref.height);
    }
    packet.DW4.Value = scales[0];
    packet.DW5.Value = scales[1];
    packet.DW6.Value = scales[2];
    packet.DW7.Value = sizes[0];
    packet.DW8.Value = sizes[1];
    packet.DW9.Value = sizes[2];
    return true;
}

} // namespace

bool writeGen12Picture(const Frame &frame, Gen12PicturePackets &out) {
    const auto &picture = frame.picture;
    if (frame.showExisting() || !validSize(picture) || !frame.headerBytes ||
        !frame.firstPartitionBytes || frame.headerBytes > 0xff || frame.firstPartitionBytes > 0xffff ||
        frame.size <= frame.headerBytes || frame.firstPartitionBytes > frame.size - frame.headerBytes ||
        frame.size - frame.headerBytes > std::numeric_limits<uint32_t>::max() ||
        frame.log2Columns > 6 || frame.log2Rows > 2 ||
        frame.interpolationFilter > 4 || frame.referenceSign > 7 ||
        frame.filter.level > 63 || frame.filter.sharpness > 7 ||
        !((picture.profile == 0 && picture.depth == 8) ||
          (picture.profile == 2 && picture.depth == 10))) return false;

    Gen12::HCP_VP9_PIC_STATE_CMD packet;
    static_assert(sizeof(packet) == sizeof(out.picture));
    const unsigned widthAligned = (picture.width + 7) & ~7U;
    const unsigned heightAligned = (picture.height + 7) & ~7U;
    packet.DW1.Value = dimensions(widthAligned, heightAligned);
    packet.DW2.FrameType = picture.inter;
    packet.DW2.AdaptProbabilitiesFlag = !frame.errorResilient && !frame.parallel;
    packet.DW2.IntraonlyFlag = picture.intraOnly;
    packet.DW2.AllowHiPrecisionMv = frame.allowHighPrecisionMV;
    packet.DW2.McompFilterType = frame.interpolationFilter;
    packet.DW2.RefFrameSignBias02 = frame.referenceSign;
    packet.DW2.LastFrameType = frame.previous.inter;
    packet.DW2.RefreshFrameContext = frame.refreshContext;
    packet.DW2.ErrorResilientMode = frame.errorResilient;
    packet.DW2.FrameParallelDecodingMode = frame.parallel;
    packet.DW2.FilterLevel = frame.filter.level;
    packet.DW2.SharpnessLevel = frame.filter.sharpness;
    packet.DW2.SegmentationEnabled = frame.segmentation.enabled;
    packet.DW2.SegmentationUpdateMap = frame.segmentation.updateMap;
    packet.DW2.SegmentationTemporalUpdate = frame.segmentation.temporal;
    packet.DW2.LosslessMode = frame.baseQ == 0 && frame.quantDelta == std::array<int, 3>{};
    packet.DW3.Log2TileColumn = frame.log2Columns;
    packet.DW3.Log2TileRow = frame.log2Rows;
    packet.DW3.ChromaSamplingFormat = Gen12::HCP_VP9_PIC_STATE_CMD::CHROMA_SAMPLING_FORMAT_FORMAT420;
    packet.DW3.Bitdepthminus8 = picture.depth - 8;
    packet.DW3.ProfileLevel = picture.profile;
    packet.DW10.UncompressedHeaderLengthInBytes70 = static_cast<uint32_t>(frame.headerBytes);
    packet.DW10.FirstPartitionSizeInBytes150 = static_cast<uint32_t>(frame.firstPartitionBytes);
    packet.DW11.MotionCompScalingEnableBit = 1;

    if (picture.inter && !picture.intraOnly) {
        if (!referenceGeometry(frame, packet)) return false;
        const auto &previous = frame.previous;
        packet.DW2.UsePrevInFindMvReferences = !frame.errorResilient &&
            previous.inter && !previous.intraOnly && previous.shown &&
            previous.width == picture.width && previous.height == picture.height;
    }

    Gen12::HCP_BSD_OBJECT_CMD data;
    static_assert(sizeof(data) == sizeof(out.bitstream));
    // Intel's single-pipe VP9 decode starts after the uncompressed header.
    // The BSD engine consumes the compressed first partition and tile payload.
    data.DW1.IndirectBsdDataLength = static_cast<uint32_t>(frame.size - frame.headerBytes);
    data.DW2.IndirectDataStartAddress = static_cast<uint32_t>(frame.headerBytes);
    memcpy(out.picture.data(), &packet, sizeof(packet));
    memcpy(out.bitstream.data(), &data, sizeof(data));
    return true;
}

} // namespace air14::vp9
