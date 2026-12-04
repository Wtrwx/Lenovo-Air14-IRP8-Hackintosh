#include "../WhateverXe/kern_tgl_hang_wake.hpp"

#include <cassert>
#include <fstream>
#include <iterator>
#include <vector>

static void checkReport(unsigned engine, int initialRefs) {
    int refs = initialRefs;
    unsigned added = 0;
    unsigned calls = 0;
    unsigned owner = 42;
    const bool noRing = engine == 1; // Native gather dispatch table entry 1.

    auto acquire = [&](void *accelerator, bool enabled, uint32_t domain) {
        assert(accelerator == &owner && enabled && domain == 4);
        assert(calls == 0);
        ++refs;
        ++added;
    };
    auto native = [&](void *accelerator, uint32_t selected) {
        assert(accelerator == &owner && selected == engine);
        ++calls;
        if (noRing) {
            assert(refs == initialRefs + 1);
            --refs; // The real case 1 does not acquire before its common release.
        } else {
            assert(refs == initialRefs);
        }
        return engine <= 5;
    };

    assert(TGLHangWake::gather(&owner, engine, acquire, native) == (engine <= 5));
    assert(calls == 1 && refs == initialRefs && added == (noRing ? 1U : 0U));
}

static void checkDonor(const char *path) {
    std::ifstream file(path, std::ios::binary);
    assert(file);
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)), {});
    const auto matches = [&] { return TGLHangWake::matchesDonor(bytes.data(), bytes.size()); };
    assert(matches());
    for (auto index : {TGLHangWake::Gather, TGLHangWake::Dispatch, TGLHangWake::Table + 4,
                       TGLHangWake::WithoutRing, TGLHangWake::Release + 8}) {
        bytes[index] ^= 1;
        assert(!matches());
        bytes[index] ^= 1;
        assert(matches());
    }
    assert(!TGLHangWake::matchesDonor(bytes.data(), TGLHangWake::Table + 7));
}

int main(int argc, char **argv) {
    for (unsigned engine : {0U, 1U, 2U, 3U, 4U, 5U, 6U, UINT32_MAX}) {
        checkReport(engine, 0);
        checkReport(engine, 2);
    }
    assert(!TGLHangWake::matchesDonor(nullptr, 0));
    if (argc > 1)
        checkDonor(argv[1]);
}
