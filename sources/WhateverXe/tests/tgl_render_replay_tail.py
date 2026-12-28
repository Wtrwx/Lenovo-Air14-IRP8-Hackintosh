#!/usr/bin/env python3
"""Check the exact replay call site and the context image seen by native submission."""

from hashlib import sha256
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory


root = Path(__file__).resolve().parents[1]
driver = root / "WhateverXe"
donor = Path(sys.argv[1]).resolve()
assert sha256(donor.read_bytes()).hexdigest() == (
    "6c8ab6cce50b9529679ee4fdf5b1c37d091677d945076f41cb4b7f8196c51449"
)
source = (driver / "kern_xe.cpp").read_text()
installer = source[source.index("TGLRecovery::EndReset tglReplayEndReset"):
                   source.index("bool tglRecoverySerialize")]
policy = source[source.index("const bool replayTailRequested="):
                source.index("// These resource checks also precede probe/start.")]
assert "contextCacheOK && replayTailSafe" in source

fixture = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <fstream>
#include <iterator>
#include <vector>
#include "kern_tgl_recovery.hpp"
#include "kern_xelp_os.hpp"
#include "kern_xelp_platform.hpp"

using mach_vm_address_t = uintptr_t;
constexpr size_t Call = 0x3A4D6;
alignas(16) static uint8_t image[2*1024*1024];
unsigned reports;
#define SYSLOG(...) (++reports)

struct KernelPatcher {
    enum class Error { NoError, Failed };
    enum class Write { Full, Refuse, Partial };
    Write write = Write::Full;
    bool missingSymbol = false;
    unsigned calls = 0;
    Error error = Error::NoError;

    template<typename T>
    T solveSymbol(size_t index, const char *name, uintptr_t base, size_t) {
        assert(index == 5);
        if (!strcmp(name, "__ZN26IGHardwareCommandStreamer515processGPUResetEv")) return base + 0x3A396;
        if (!strcmp(name, "__ZN17IGHardwareContext8endResetEv")) return base + 0x7C99E;
        if (!strcmp(name, "__ZN17IGHardwareContext17initRingRegistersEv")) return base + 0x7C46C;
        assert(!strcmp(name, "__ZN17IGHardwareContext14updateRingTailEj"));
        return missingSymbol ? 0 : base + 0x7C5B6;
    }
    void clearError() { error = Error::NoError; }
    Error getError() const { return error; }
    void routeBlock(mach_vm_address_t location, const uint8_t *bytes, size_t count) {
        assert(location == reinterpret_cast<uintptr_t>(image + Call));
        assert(count == 5 && *bytes == 0xe8);
        ++calls;
        auto site = reinterpret_cast<uint8_t *>(location);
        if (write == Write::Full) memcpy(site, bytes, count);
        if (write == Write::Partial) { site[1] ^= 0x08; error = Error::Failed; }
        if (write == Write::Refuse) error = Error::Failed;
    }
};

// INSTALLER

struct IORegistryEntry {
    bool ready = false;
    static IORegistryEntry *getRegistryRoot() { static IORegistryEntry entry; return &entry; }
    void setProperty(const char *name, bool value) {
        assert(!strcmp(name, "TGLRenderReplayTailReady"));
        ready = value;
    }
};

struct Options {
    bool enabled = true, eligible = true, mobile = true, recoveryReady = true, tahoe = true;
    uint32_t device = 0xA7A08086, revision = 4, override = 0;
};

static bool configure(KernelPatcher &patcher, size_t size, const Options &options = {}) {
    constexpr size_t index = 5;
    const auto address = reinterpret_cast<uintptr_t>(image);
    const bool recoveryRequested = options.eligible, adlnDetected = options.mobile, recoveryOK = options.recoveryReady;
    const auto xeProfile = XELP::identify(options.device, options.revision,
                                         options.override ? options.override : options.device);
    const char *version = options.tahoe ? "Darwin Kernel Version 25.7.0: harness/RELEASE_X86_64" :
                                         "Darwin Kernel Version 24.6.0: harness/RELEASE_X86_64";
    const auto checkKernelArgument = [&](const char *arg) {
        assert(!strcmp(arg, "-wex-air14-replay-tail"));
        return options.enabled;
    };
    // POLICY
    return replayTailSafe;
}

using TGLRecovery::field;
struct Context {
    alignas(8) uint8_t self[0xc0] {}, channel[0x138] {}, ring[0x90] {}, map[0x40] {}, pages[0x2000] {};
    unsigned resets = 0, updates = 0;
    uint32_t nativeTail = 0;
    Context() {
        field<void *>(self, 0xb8) = channel;
        field<void *>(self, 0x98) = map;
        field<void *>(channel, 0x130) = ring;
        field<void *>(ring, 0x20) = self;
        field<void *>(ring, 0x18) = pages;
        field<void *>(map, 0x38) = pages;
        field<uint32_t>(ring, 0x8c) = 0x8000;
        field<uint32_t>(ring, 0x64) = 0x2240;
        field<uint32_t>(pages, 0x101c) = 0x2158;
    }
};
static Context *gpu;
static void nativeEndReset(void *context) {
    assert(context == gpu->self && gpu->resets == 0 && gpu->updates == 0);
    ++gpu->resets;
    field<uint32_t>(gpu->pages, 0x101c) = gpu->nativeTail;
}
static void nativeUpdateTail(void *context, uint32_t tail) {
    assert(context == gpu->self && gpu->resets == 1 && gpu->updates == 0);
    assert(field<uint32_t>(gpu->pages, 0x101c) == 0);
    ++gpu->updates;
    field<uint32_t>(gpu->pages, 0x101c) = tail;
}

int main(int argc, char **argv) {
    assert(argc == 2);
    std::ifstream file(argv[1], std::ios::binary);
    const std::vector<uint8_t> donor((std::istreambuf_iterator<char>(file)), {});
    assert(donor.size() < sizeof(image) && donor.size() > 0x7c9a8);
    const auto resetImage = [&] { memcpy(image, donor.data(), donor.size()); };
    const auto unchanged = [&] { assert(!memcmp(image, donor.data(), donor.size())); };
    const auto ready = [] { return IORegistryEntry::getRegistryRoot()->ready; };

    resetImage();
    KernelPatcher patcher;
    assert(configure(patcher, donor.size()) && ready() && patcher.calls == 1);
    assert(!memcmp(image, donor.data(), Call));
    assert(!memcmp(image + Call + 5, donor.data() + Call + 5, donor.size() - Call - 5));
    int32_t displacement;
    memcpy(&displacement, image + Call + 1, sizeof(displacement));
    const auto destination = reinterpret_cast<intptr_t>(image + Call + 5) + displacement;
    assert(destination == reinterpret_cast<intptr_t>(tglFinishRenderReplay));
    assert(reinterpret_cast<uintptr_t>(tglReplayEndReset) == reinterpret_cast<uintptr_t>(image + 0x7C99E));
    assert(reinterpret_cast<uintptr_t>(tglReplayUpdateTail) == reinterpret_cast<uintptr_t>(image + 0x7C5B6));

    tglReplayEndReset = nativeEndReset;
    tglReplayUpdateTail = nativeUpdateTail;
    const auto invoke = reinterpret_cast<TGLRecovery::EndReset>(destination);
    Context positive;
    gpu = &positive;
    invoke(gpu->self);
    assert(gpu->resets == 1 && gpu->updates == 1 && reports == 1);
    assert(field<uint32_t>(gpu->pages, 0x101c) == 0x2240);
    Context wrap;
    gpu = &wrap;
    field<uint32_t>(gpu->ring, 0x64) = 8;
    invoke(gpu->self);
    assert(gpu->resets == 1 && gpu->updates == 1 && reports == 1);
    assert(field<uint32_t>(gpu->pages, 0x101c) == 8);

    const auto skip = [&](Context &input) {
        gpu = &input;
        invoke(gpu->self);
        assert(gpu->resets == 1 && gpu->updates == 0 && reports == 1);
        assert(field<uint32_t>(gpu->pages, 0x101c) == gpu->nativeTail);
    };
    Context published, absent, foreign, copy, blit, unaligned, pastEnd, badLength;
    published.nativeTail = 0x1628;
    field<void *>(absent.channel, 0x130) = nullptr;
    field<void *>(foreign.ring, 0x20) = published.self;
    field<void *>(copy.map, 0x38) = published.pages;
    field<uint8_t>(blit.ring, 0x40) = 2;
    field<uint32_t>(unaligned.ring, 0x64) = 9;
    field<uint32_t>(pastEnd.ring, 0x64) = 0x8000;
    field<uint32_t>(badLength.ring, 0x8c) = 0x7000;
    for (auto input : {&published, &absent, &foreign, &copy, &blit, &unaligned, &pastEnd, &badLength}) skip(*input);
    Context empty;
    field<uint32_t>(empty.ring, 0x64) = 0;
    skip(empty);

    resetImage();
    auto rejected = [&](const Options &options) {
        KernelPatcher unused;
        assert(configure(unused, donor.size(), options) && !ready() && !unused.calls);
        unchanged();
    };
    Options option;
    option.enabled = false; rejected(option);
    option = {}; option.eligible = false; rejected(option);
    option = {}; option.mobile = false; rejected(option);
    option = {}; option.recoveryReady = false; rejected(option);
    option = {}; option.tahoe = false; rejected(option);
    option = {}; option.device = 0x46A68086; rejected(option);
    option = {}; option.revision = 3; rejected(option);
    option = {}; option.override = 0x46A68086; rejected(option);

    for (size_t byte : {0x3A4D6, 0x3A526, 0x432C7, 0x7C48E, 0x7C5BE, 0x7C99E}) {
        KernelPatcher guarded;
        image[byte] ^= 1;
        assert(configure(guarded, donor.size()) && !ready() && !guarded.calls);
        image[byte] ^= 1;
        unchanged();
    }
    KernelPatcher badSymbol;
    badSymbol.missingSymbol = true;
    assert(configure(badSymbol, donor.size()) && !ready() && !badSymbol.calls);
    assert(configure(badSymbol, 0x7C99E) && !ready() && !badSymbol.calls);
    unchanged();

    KernelPatcher denied;
    denied.write = KernelPatcher::Write::Refuse;
    assert(configure(denied, donor.size()) && !ready() && denied.calls == 1);
    unchanged();
    KernelPatcher partial;
    partial.write = KernelPatcher::Write::Partial;
    assert(!configure(partial, donor.size()) && !ready() && partial.calls == 1);
    puts("Exact native replay redirect, reset order, guarded tail and fallback passed.");
}
'''

with TemporaryDirectory(prefix="tgl-render-replay-") as directory:
    temp = Path(directory)
    harness = temp / "replay.cpp"
    harness.write_text(fixture.replace("// INSTALLER", installer).replace("// POLICY", policy))
    binary = temp / "replay"
    subprocess.run(["clang++", "-std=c++17", "-g", "-fsanitize=address,undefined",
                    "-I", str(driver), str(harness), "-o", str(binary)], check=True)
    subprocess.run([str(binary), str(donor)], check=True)
