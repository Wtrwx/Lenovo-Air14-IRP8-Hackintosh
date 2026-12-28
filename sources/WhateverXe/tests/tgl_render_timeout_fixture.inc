#include "kern_tgl_recovery.hpp"
#include "kern_tgl_recovery_channel.hpp"
#include "kern_xelp_os.hpp"
#include "kern_xelp_platform.hpp"
#include <assert.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <fstream>
#include <iterator>
#include <vector>

using mach_vm_address_t = uintptr_t;
using TGLRecovery::field;
constexpr size_t Site = 0x16045;
constexpr unsigned Requested = 16, Active = 18;
static uint8_t *image;
static unsigned nativeReason, pauses, halts, resumes, notifications, preparations, queries, reports;
static unsigned lastEngine, lastIndex, queued, unfinished;
alignas(16) static uint8_t owner[0x1300], events[0x30], scheduler[0x1000], vtable[0x200];
alignas(16) static uint8_t streamer[0x2000], active[0xD0], channel[0x140], ring[0x90], task[0x10];
alignas(16) static uint8_t requestQueue[0x4050], activeQueue[0x4050], stamps[0x1000];
static bool makingProgress, moveQueue;
static uint64_t ticks;

struct TGLPushMemory {
    uintptr_t getter;
    template<class T> bool read(uintptr_t address, T &value) {
        value = *reinterpret_cast<const T *>(address);
        if (moveQueue && address == reinterpret_cast<uintptr_t>(requestQueue + 0x18))
            field<uint64_t>(requestQueue, 0x4048) = 2;
        return true;
    }
    uintptr_t getStamps(uintptr_t value) {
        return reinterpret_cast<uintptr_t (*)(void *)>(getter)(reinterpret_cast<void *>(value));
    }
};

static void record(const char *, const char *, unsigned engine, unsigned index, unsigned pending,
                   unsigned depth, bool, int, unsigned, unsigned, bool, unsigned) {
    ++reports;
    lastEngine = engine;
    lastIndex = index;
    queued = depth;
    unfinished = pending;
}
#define SYSLOG(...) record(__VA_ARGS__)

struct KernelPatcher {
    enum class Error { NoError, Failed };
    enum class Write { Full, Refuse, Partial };
    Write write = Write::Full;
    unsigned writes = 0;
    Error error = Error::NoError;
    bool wrongSymbol = false;
    void clearError() { error = Error::NoError; }
    Error getError() const { return error; }

    template<class T> T solveSymbol(size_t, const char *name, uintptr_t base, size_t) {
        if (!strcmp(name, "__ZN19IGAccelEventMachine12eventTimeoutEi"))
            return base + 0x15F22;
        if (!strcmp(name, "__ZN11IGScheduler21resumeCommandStreamerE10IGHwCsType"))
            return base + 0x56A2E;
        if (!strcmp(name, "__ZN12IGScheduler56notifyE10IGHwCsType"))
            return base + 0x37EDC;
        assert(!strcmp(name, "__ZN12IGScheduler517getActiveContextsE10IGHwCsTypePP17IGHardwareContextPyS3_"));
        return wrongSymbol ? 0 : base + 0x380EC;
    }
    void routeBlock(uintptr_t location, const uint8_t *bytes, size_t length) {
        assert(location == reinterpret_cast<uintptr_t>(image + Site) && length == 49);
        ++writes;
        auto destination = reinterpret_cast<uint8_t *>(location);
        if (write == Write::Full)
            memcpy(destination, bytes, length);
        else {
            if (write == Write::Partial)
                destination[0] = bytes[0];
            error = Error::Failed;
        }
    }
};

// ENTRY

struct IORegistryEntry {
    bool ready = false;
    static IORegistryEntry *getRegistryRoot() { static IORegistryEntry root; return &root; }
    void setProperty(const char *name, bool value) {
        assert(!strcmp(name, "TGLRenderTimeoutRecoveryReady"));
        ready = value;
    }
};

static bool configure(KernelPatcher &patcher, size_t size, bool enable = true, bool dependencies = true,
                      uint32_t device = 0xA7A08086, unsigned revision = 4) {
    const size_t index = 5;
    const auto address = reinterpret_cast<uintptr_t>(image);
    const auto tglPushGetStamps = address + 0x8248;
    const auto xeProfile = XELP::identify(device, revision, device);
    const char *version = "Darwin Kernel Version 25.6.0: fixture/RELEASE_X86_64";
    const bool recoveryRequested = true, adlnDetected = true, recoveryOK = true, pushWaitReady = dependencies;
    const auto checkKernelArgument = [&](const char *argument) {
        assert(!strcmp(argument, "-wex-air14-rcs-recovery"));
        return enable;
    };
    // POLICY
    return renderTimeoutSafe;
}

static bool progress(void *self, unsigned) {
    assert(self == scheduler);
    return makingProgress;
}
static void pauseScheduler(void *self) {
    assert(self == scheduler && !pauses && !makingProgress);
    ++pauses;
    field<uint8_t>(scheduler, 0xA88) = 1;
}
static void halt(void *self, unsigned) {
    assert(self == scheduler && pauses == 1 && !halts);
    ++halts;
}
static void resumeStreamer(void *self, unsigned) {
    assert(self == scheduler && halts == 1 && !preparations);
    ++resumes;
}
static void resumeScheduler(void *self) {
    assert(self == scheduler && resumes == 1);
    field<uint8_t>(scheduler, 0xA88) = 0;
}
static void notify(void *self, unsigned engine) {
    assert(self == scheduler && engine == 0 && resumes == 1 && !nativeReason);
    assert(field<uint8_t>(scheduler, 0xA88) == 0 && !notifications);
    ++notifications;
}
static void prepare(void *self, unsigned engine) {
    assert(self == scheduler && halts == 1 && nativeReason == 6 && !resumes);
    assert(engine == lastEngine);
    ++preparations;
}
static uint64_t readTime() {
    assert(halts == 1);
    ++queries;
    return ticks;
}
static uintptr_t getStamps(void *self) {
    assert(self == task);
    return reinterpret_cast<uintptr_t>(stamps);
}
static void encodeReason(void *self, unsigned reason) {
    assert(self == owner);
    nativeReason = reason;
}

template<class Target> static void stub(size_t offset, Target function) {
    uint8_t jump[] {0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xE0};
    const auto destination = reinterpret_cast<uintptr_t>(function);
    memcpy(jump + 2, &destination, sizeof(destination));
    memcpy(image + offset, jump, sizeof(jump));
}

static void setup(unsigned engine = 0) {
    memset(requestQueue, 0, sizeof(requestQueue));
    memset(activeQueue, 0, sizeof(activeQueue));
    memset(stamps, 0, sizeof(stamps));
    nativeReason = pauses = halts = resumes = notifications = preparations = queries = reports = 0;
    makingProgress = moveQueue = false;
    ticks = 4500000000ULL;
    field<void *>(events, 0x10) = owner;
    field<void *>(owner, 0x1250) = scheduler;
    field<void *>(owner, 0x150) = task;
    field<uint32_t>(owner, 0x11A0) = 60;
    field<uint32_t>(owner, 0x11A4) = 63;
    field<void *>(scheduler, 0) = vtable;
    field<uint8_t>(scheduler, 0xA88) = 0;
    field<void *>(scheduler, 0xCA0 + 8 * engine) = streamer;
    field<void *>(scheduler, 0xAA0 + 8 * Requested) = requestQueue;
    field<void *>(scheduler, 0xAA0 + 8 * Active) = activeQueue;
    field<void *>(streamer, 0x10) = owner;
    field<void *>(streamer, 0x20) = scheduler;
    const auto query = reinterpret_cast<TGLRecovery::GetActiveContexts>(image + 0x380EC);
    field<TGLRecovery::GetActiveContexts>(vtable, 0x198) = query;
    field<decltype(&progress)>(vtable, 0x150) = progress;
    field<decltype(&pauseScheduler)>(vtable, 0x178) = pauseScheduler;
    field<decltype(&resumeScheduler)>(vtable, 0x180) = resumeScheduler;
    field<decltype(&prepare)>(vtable, 0x188) = prepare;
    field<uint32_t>(streamer, 0x50) = 1;
    field<void *>(streamer, 0x40) = activeQueue + 511 * 32;
    field<void *>(streamer, 0x48) = nullptr;
    field<uint64_t>(streamer, 0x1C48) = 1000000000ULL;
    field<void *>(active, 0xB8) = channel;
    field<void *>(channel, 0x18) = owner;
    field<uint32_t>(channel, 0x20) = Active;
    field<void *>(channel, 0x130) = ring;
    field<void *>(ring, 0x20) = active;
    field<void *>(ring, 0x30) = stamps;
    field<uint32_t>(ring, 0x38) = Active;
    field<uint8_t>(ring, 0x40) = engine;
    field<void *>(requestQueue, 0) = task;
    field<uint32_t>(requestQueue, 0x18) = 0x00001517;
    field<uint64_t>(requestQueue, 0x4048) = 1;
    field<uint32_t>(stamps, 64 * Requested) = 0x00001514;
    field<uint64_t>(activeQueue, 0x4000) = 511;
    field<uint64_t>(activeQueue, 0x4048) = 0;
    field<void *>(activeQueue, 511 * 32) = active;
    field<uint32_t>(activeQueue, 511 * 32 + 0x18) = 0x00022903;
    field<uint32_t>(stamps, 64 * Active) = 0x000228FD;
}

int main(int argc, char **argv) {
    assert(argc == 2);
    std::ifstream file(argv[1], std::ios::binary);
    const std::vector<uint8_t> donor((std::istreambuf_iterator<char>(file)), {});
    assert(donor.size() > 0x60000);
    const auto hint = (reinterpret_cast<uintptr_t>(&tglCheckRenderTimeout) + 0x10000000) & ~uintptr_t(4095);
    image = static_cast<uint8_t *>(mmap(reinterpret_cast<void *>(hint), donor.size(),
        PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANON, -1, 0));
    assert(image != MAP_FAILED);

    const auto resetImage = [&] { memcpy(image, donor.data(), donor.size()); };
    const auto unchanged = [&] { assert(!memcmp(image, donor.data(), donor.size())); };
    const auto ready = [] { return IORegistryEntry::getRegistryRoot()->ready; };
    resetImage();
    KernelPatcher patcher;
    assert(configure(patcher, donor.size(), false) && !ready() && !patcher.writes);
    assert(configure(patcher, donor.size(), true, false) && !ready() && !patcher.writes);
    assert(configure(patcher, donor.size(), true, true, 0x46A68086) && !ready() && !patcher.writes);
    assert(configure(patcher, donor.size(), true, true, 0xA7A08086, 3) && !ready() && !patcher.writes);
    assert(configure(patcher, 0x56A2E) && !ready() && !patcher.writes);
    patcher.wrongSymbol = true;
    assert(configure(patcher, donor.size()) && !ready() && !patcher.writes);
    patcher.wrongSymbol = false;
    for (size_t offset : {0x15F7BU, 0x1603CU, 0x16045U, 0x16098U, 0x160B0U, 0x1612AU,
                          0x380ECU, 0x3A331U, 0x38D14U, 0x37F2EU}) {
        image[offset] ^= 1;
        assert(configure(patcher, donor.size()) && !ready() && !patcher.writes);
        image[offset] ^= 1;
    }
    unchanged();
    patcher.write = KernelPatcher::Write::Refuse;
    assert(configure(patcher, donor.size()) && !ready() && patcher.writes == 1);
    unchanged();
    patcher.write = KernelPatcher::Write::Partial;
    assert(!configure(patcher, donor.size()) && !ready() && patcher.writes == 2);
    resetImage();
    patcher.write = KernelPatcher::Write::Full;
    assert(configure(patcher, donor.size()) && ready() && patcher.writes == 3);
    assert(!memcmp(image, donor.data(), Site));
    assert(!memcmp(image + Site + 49, donor.data() + Site + 49, donor.size() - Site - 49));

    // Run the original caller and active-context query. Hardware and kernel
    // imports are modeled at their original call boundaries.
    stub(0x8248, getStamps);
    stub(0x2E460, encodeReason);
    stub(0x56978, halt);
    stub(0x56A2E, resumeStreamer);
    stub(0x37EDC, notify);
    stub(0x15F00, readTime);
    const int32_t clockCall = 0x15F00 - 0x3A34A;
    memcpy(image + 0x3A346, &clockCall, sizeof(clockCall));
    const auto timeout = reinterpret_cast<void *(*)(void *, int)>(image + 0x15F22);

    setup();
    assert(timeout(events, Requested) == channel && preparations == 1 && queries == 1 && reports == 1 && !notifications);
    assert(lastIndex == Requested && unfinished == 1 && queued == 1);
    assert(field<uint32_t>(stamps, 64 * Requested) == 0x1514);
    assert(field<uint32_t>(stamps, 64 * Active) == 0x228FD);

    setup();
    // A stamp can still have work queued after its actual current item retired.
    field<uint64_t>(activeQueue, 0x4048) = 1;
    field<void *>(activeQueue, 0) = active;
    field<uint32_t>(activeQueue, 0x18) = 0x22906;
    field<uint32_t>(stamps, 64 * Active) = 0x22903;
    const bool retired_current_item = timeout(events, Requested) == nullptr &&
        nativeReason == 5 && resumes == 1 && !preparations;
    assert(retired_current_item);

    setup();
    field<void *>(streamer, 0x40) = nullptr;
    assert(timeout(events, Requested) == nullptr && nativeReason == 4 && resumes == 1);
    assert(unfinished == 1 && queued == 1 && !preparations && notifications == 1);
    setup();
    field<void *>(streamer, 0x40) = nullptr;
    field<void *>(streamer, 0x48) = activeQueue;
    assert(timeout(events, Requested) == nullptr && nativeReason == 4 && resumes == 1 && !notifications);
    setup();
    field<void *>(streamer, 0x40) = nullptr;
    field<uint32_t>(stamps, 64 * Requested) = 0x1517;
    assert(timeout(events, Requested) == nullptr && nativeReason == 4 && resumes == 1 && !notifications);
    setup();
    field<uint64_t>(requestQueue, 0x4048) = 0;
    assert(timeout(events, Requested) == nullptr && nativeReason == 5 && queued == 0);
    setup();
    field<uint32_t>(stamps, 64 * Requested) = 0x1517;
    assert(timeout(events, Requested) == nullptr && nativeReason == 5 && unfinished == 0 && queued == 1);
    setup();
    moveQueue = true;
    assert(timeout(events, Requested) == nullptr && nativeReason == 5 && !preparations);
    setup();
    field<void *>(ring, 0x20) = task;
    assert(timeout(events, Requested) == nullptr && nativeReason == 5 && !preparations);
    setup();
    ticks = 3499999999ULL;
    assert(timeout(events, Requested) == nullptr && nativeReason == 5 && !preparations);
    setup();
    ticks = 1000000001ULL;
    assert(timeout(events, Active) == channel && nativeReason == 6 && preparations == 1);
    setup();
    field<uint64_t>(requestQueue, 0x4048) = 0;
    ticks = 6000000000ULL;
    assert(timeout(events, Requested) == channel && nativeReason == 6 && preparations == 1);
    setup(1);
    field<void *>(scheduler, 0xAA0 + 8 * 25) = requestQueue;
    field<uint32_t>(stamps, 64 * 25) = 0x1514;
    assert(timeout(events, 25) == nullptr && nativeReason == 5 && lastEngine == 1);
    setup();
    makingProgress = true;
    assert(timeout(events, Requested) == nullptr && nativeReason == 3 && !halts && !reports);

    assert(munmap(image, donor.size()) == 0);
    puts("Passed exact donor timeout dispatch, native fallbacks, and active and requested queue ownership.");
}
