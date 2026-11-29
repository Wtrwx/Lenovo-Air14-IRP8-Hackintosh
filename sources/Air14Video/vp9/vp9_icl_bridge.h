#ifndef AIR14_VP9_ICL_BRIDGE_H
#define AIR14_VP9_ICL_BRIDGE_H

#include <array>
#include <cstddef>
#include <cstdint>

namespace air14::vp9 {

constexpr size_t iclVideoCommandPageWords = 1024;
constexpr uint16_t unmappedVP9Word = UINT16_MAX;

enum class VP9Fixup : uint8_t { none, address, pitch, chromaOffset };

struct Gen12VP9Translation {
    std::array<uint32_t, iclVideoCommandPageWords> page;
    // Map original dword positions to translated positions for the transport's
    // address fixups. Byte addresses in the commands are not interpreted here.
    std::array<uint16_t, iclVideoCommandPageWords> wordOffsets;
    std::array<VP9Fixup, iclVideoCommandPageWords> fixupKinds;
    size_t sourceWordsUsed;
    size_t wordsUsed;
};

constexpr size_t iclVP9SidebandWords = 0x20000 / sizeof(uint32_t);
constexpr size_t iclVP9ActiveSidebandWords = 0x1038 / sizeof(uint32_t);

struct Gen12VP9Sideband {
    std::array<uint32_t, iclVP9ActiveSidebandWords> active;
    size_t fixups;
};

// Convert one owned ICL single-pipe VP9 command page. The companion sideband
// still refers to the original dword positions until it is rebased.
bool translateICLVP9(const uint32_t *page, size_t words, Gen12VP9Translation &translation);

// Preserve the native context's resource IDs, offsets and fence slot. Convert
// only the sideband locations that refer to positions in the command page.
bool rebaseICLVP9Sideband(const uint32_t *sideband, size_t activeWords, size_t batchWords,
                        const Gen12VP9Translation &translation, Gen12VP9Sideband &rebased);

} // namespace air14::vp9
#endif
