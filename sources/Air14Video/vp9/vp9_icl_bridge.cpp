#include "vp9_icl_bridge.h"
#include "native_vp9_translate.h"

#include <algorithm>
#include <iterator>

namespace air14::vp9 {
namespace {

enum class PacketRole {
    passthrough, wait, mode, surface, pipeAddresses, indirectAddress, picture, bitstream, pipelineFlush, end,
};

struct Packet {
    uint32_t oldHeader;
    uint32_t newHeader;
    unsigned sourceWords;
    unsigned outputWords;
    PacketRole role = PacketRole::passthrough;
};

// The MI and HCP commands here have fixed lengths in the native ICL path.
// New HCP lengths come from Intel's Gen12 command definitions. The ICL
// picture writer leaves a 30-dword zero tail in its 42-dword allocation.
constexpr Packet packets[] = {
    {0x00000000, 0x00000000, 1, 1},
    {0x13000082, 0x13000082, 4, 4},
    {0x13000002, 0x13000002, 4, 4},
    {0x10000002, 0x10000002, 4, 4},
    {0x68000100, 0x68000100, 1, 1, PacketRole::wait},
    {0x73800004, 0x73800005, 6, 7, PacketRole::mode},
    {0x73810002, 0x73810003, 4, 5, PacketRole::surface},
    {0x73820077, 0x73820077, 121, 121, PacketRole::pipeAddresses},
    {0x7383001b, 0x7383001b, 29, 29, PacketRole::indirectAddress},
    {0x73b20006, 0x73b20006, 8, 8},
    {0x73b0000a, 0x73b00028, 42, 42, PacketRole::picture},
    {0x73a00001, 0x73a00001, 3, 3, PacketRole::bitstream},
    {0x77800000, 0x77800000, 2, 2, PacketRole::pipelineFlush},
    {0x12080002, 0x12080002, 4, 4},
    {0x05000000, 0x05000000, 1, 1, PacketRole::end},
};

const Packet *packetFor(uint32_t header) {
    for (const auto &packet : packets) {
        if (packet.oldHeader == header) return &packet;
    }
    return nullptr;
}

constexpr PacketRole sequence[] {
    PacketRole::wait, PacketRole::mode, PacketRole::wait, PacketRole::surface, PacketRole::pipeAddresses,
    PacketRole::indirectAddress, PacketRole::picture, PacketRole::bitstream, PacketRole::pipelineFlush,
    PacketRole::end,
};

// CodechalDecodeVp9G12 emits VD_CONTROL_STATE for initialization before the
// HCP pipe mode, and for memory implicit flush after the BSD object.
constexpr uint32_t hcpInitialize[] = {0x738a0001, 1, 0};
constexpr uint32_t hcpMemoryFlush[] = {0x738a0001, 0, 4};

bool matchesCodec(const Packet &packet, const uint32_t *source) {
    if (packet.role == PacketRole::mode) {
        // VP9 legacy decode, single pipe. The Gen12-only last word is zero.
        return source[1] == 0x20 && source[4] == 0 && source[5] == 0;
    }
    if (packet.role == PacketRole::picture) {
        const uint32_t profile = source[3] >> 24;
        const bool zeroTail = std::all_of(source + 12, source + packet.sourceWords,
                                         [](uint32_t word) { return word == 0; });
        return (profile == 0 || profile == 0x22) && source[11] == 2 && zeroTail;
    }
    return true;
}

void describeFixups(const Packet &packet, VP9Fixup *fixups) {
    switch (packet.role) {
        case PacketRole::surface:
            fixups[1] = VP9Fixup::pitch;
            fixups[2] = VP9Fixup::chromaOffset;
            break;
        case PacketRole::pipeAddresses: {
            // Gen12 HCP_PIPE_BUF_ADDR_STATE DWs for decode surfaces, rowstore
            // buffers, reference motion vectors, probability and segment IDs.
            constexpr unsigned addresses[] = {
                1, 4, 7, 10, 13, 16, 19, 31, 37, 39, 41, 43, 45, 47, 49, 51,
                60, 66, 68, 70, 72, 74, 76, 78, 80, 83, 86, 89, 92,
            };
            for (unsigned slot : addresses) fixups[slot] = VP9Fixup::address;
            break;
        }
        case PacketRole::indirectAddress:
            fixups[1] = VP9Fixup::address;
            fixups[4] = VP9Fixup::address;
            break;
        case PacketRole::passthrough:
            // MI Store Data Immediate and MI Store Register Memory.
            if (packet.oldHeader == 0x10000002) fixups[1] = VP9Fixup::address;
            if (packet.oldHeader == 0x12080002) fixups[2] = VP9Fixup::address;
            break;
        default:
            break;
    }
}

} // namespace

bool translateICLVP9(const uint32_t *page, size_t words, Gen12VP9Translation &translation) {
    if (!page || words != iclVideoCommandPageWords) return false;
    Gen12VP9Translation output{};
    output.wordOffsets.fill(unmappedVP9Word);
    size_t position = 0, nextStage = 0;
    for (size_t source = 0; source < words;) {
        const Packet *packet = packetFor(page[source]);
        if (!packet || packet->sourceWords > words - source || !matchesCodec(*packet, page + source))
            return false;
        const PacketRole role = packet->role;
        const uint32_t *control = nullptr;
        if (role == PacketRole::wait && nextStage == 0) control = hcpInitialize;
        if (role == PacketRole::pipelineFlush) control = hcpMemoryFlush;
        const size_t controlWords = control ? std::size(hcpInitialize) : 0;
        if (controlWords + packet->outputWords > output.page.size() - position) return false;
        if (role != PacketRole::passthrough) {
            if (nextStage == std::size(sequence)) return false;
            // Inter pictures send additional reference surface states before
            // the buffer-address packet.
            if (role != PacketRole::surface || sequence[nextStage] != PacketRole::pipeAddresses) {
                if (sequence[nextStage] != role) return false;
                ++nextStage;
            }
        }
        if (control) std::copy_n(control, controlWords, output.page.data() + position);
        position += controlWords;
        describeFixups(*packet, output.fixupKinds.data() + source);
        output.page[position] = packet->newHeader;
        for (size_t i = 1; i < packet->sourceWords; ++i) {
            output.page[position + i] = page[source + i];
            output.wordOffsets[source + i] = static_cast<uint16_t>(position + i);
        }
        position += packet->outputWords;
        source += packet->sourceWords;
        if (role != PacketRole::end) continue;
        if (nextStage != std::size(sequence) ||
            !std::all_of(page + source, page + words, [](uint32_t word) { return word == 0; }))
            return false;
        output.sourceWordsUsed = source;
        output.wordsUsed = position;
        translation = output;
        return true;
    }
    return false;
}

bool rebaseICLVP9Sideband(const uint32_t *sideband, size_t activeWords, size_t batchWords,
                        const Gen12VP9Translation &translation, Gen12VP9Sideband &rebased) {
    // 25G332 ICL puts this 0x8200 CodecHAL token between the class-0
    // attachment and the 0x8000 fence. Each entry has five dwords.
    constexpr size_t firstFixup = 0x30 / 4, fenceToken = 0x1024 / 4;
    constexpr uint32_t targetMask = 0xfffffU << 5;
    if (!sideband || activeWords != iclVP9ActiveSidebandWords || batchWords < iclVideoCommandPageWords ||
        translation.sourceWordsUsed >= iclVideoCommandPageWords ||
        translation.wordsUsed >= iclVideoCommandPageWords ||
        sideband[0] != 0x00007ffc || sideband[1] != 0x0007fffc ||
        sideband[2] != iclVP9ActiveSidebandWords - 4 || sideband[3] != 0 ||
        sideband[4] != 0x00020100 || sideband[5] != 0 ||
        sideband[6] != 0x00030000 || sideband[7] != 0 || sideband[8] == 0 ||
        sideband[9] != 0x04008200 || sideband[10] != 0 || sideband[11] != 0 ||
        sideband[fenceToken] != 0x00038000 || sideband[fenceToken + 1] != translation.sourceWordsUsed ||
        sideband[fenceToken + 3] != 0x00000200 || sideband[fenceToken + 4] != batchWords)
        return false;

    Gen12VP9Sideband output{};
    std::copy_n(sideband, output.active.size(), output.active.begin());
    std::array<bool, iclVideoCommandPageWords> used{};
    size_t entry = firstFixup;
    for (; entry + 5 <= fenceToken && (sideband[entry] & 1U); entry += 5) {
        const uint32_t packed = sideband[entry];
        VP9Fixup kind;
        switch (packed & ~targetMask) {
            case 0x00000001:
            case 0x00000011:
            case 0x18000001:
            case 0x80000001:
            case 0x80000011: kind = VP9Fixup::address; break;
            case 0x80000013: kind = VP9Fixup::pitch; break;
            case 0x80000015: kind = VP9Fixup::chromaOffset; break;
            default: return false;
        }
        const size_t old = (packed & targetMask) >> 5;
        if (old >= translation.sourceWordsUsed || translation.fixupKinds[old] != kind ||
            !(sideband[entry + 1] & 0xffff) || sideband[entry + 3] || sideband[entry + 4])
            return false;
        const uint32_t target = translation.wordOffsets[old];
        const unsigned width = kind == VP9Fixup::address ? 2 : 1;
        if (target == unmappedVP9Word || target + width > translation.wordsUsed) return false;
        for (unsigned word = 0; word < width; ++word) {
            if (used[target + word] || translation.wordOffsets[old + word] != target + word) return false;
            used[target + word] = true;
        }
        output.active[entry] = (packed & ~targetMask) | (target << 5);
        ++output.fixups;
    }
    if (!output.fixups || !std::all_of(sideband + entry, sideband + fenceToken,
                                      [](uint32_t word) { return word == 0; })) return false;
    output.active[fenceToken + 1] = static_cast<uint32_t>(translation.wordsUsed);
    rebased = output;
    return true;
}

} // namespace air14::vp9

bool air14StageVP9Frame(const uint32_t *commands, const uint32_t *activeSideband,
                       Air14TranslatedVP9Frame *frame) {
    using namespace air14::vp9;
    static_assert(AIR14_VP9_COMMAND_WORDS == iclVideoCommandPageWords);
    static_assert(AIR14_VP9_ACTIVE_SIDEBAND_WORDS == iclVP9ActiveSidebandWords);
    static_assert(AIR14_VP9_SIDEBAND_BYTES / sizeof(uint32_t) == iclVP9SidebandWords);
    if (!frame) return false;
    Gen12VP9Translation commandsForGen12;
    Gen12VP9Sideband sidebandForGen12;
    if (!translateICLVP9(commands, iclVideoCommandPageWords, commandsForGen12) ||
        !rebaseICLVP9Sideband(activeSideband, iclVP9ActiveSidebandWords,
                             AIR14_VP9_CAPTURE_BATCH_BYTES / sizeof(uint32_t),
                             commandsForGen12, sidebandForGen12))
        return false;
    std::copy(commandsForGen12.page.begin(), commandsForGen12.page.end(), frame->commands);
    std::copy(sidebandForGen12.active.begin(), sidebandForGen12.active.end(), frame->sideband);
    frame->commandWords = commandsForGen12.wordsUsed;
    frame->resourceFixups = sidebandForGen12.fixups;
    return true;
}
