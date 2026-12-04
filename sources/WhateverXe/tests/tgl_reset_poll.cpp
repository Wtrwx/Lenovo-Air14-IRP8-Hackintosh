#include "kern_tgl_reset_poll.hpp"
#include <cassert>
#include <cstdio>
#include <utility>
#include <vector>

struct ResetRegisters {
    uint32_t domain;
    uint32_t otherDomains;
    unsigned acknowledgeOnRead;
    bool clockRuns = true;
    bool scratchHandshake = false;
    uint64_t nanos = 0;
    unsigned reads = 0;
    unsigned delays = 0;
    std::vector<std::pair<uint32_t, uint32_t>> writes {};

    uint32_t read(uint32_t reg) {
        if (reg == 0xcec4) return scratchHandshake ? 5 : 0;
        assert(reg == 0x941c);
        ++reads;
        return otherDomains | (reads < acknowledgeOnRead ? domain : 0);
    }

    void write(uint32_t reg, uint32_t value) {
        writes.emplace_back(reg, value);
        if (reg == 0xcec4) scratchHandshake = false;
    }

    uint64_t now() { return nanos; }
    void delay() {
        ++delays;
        if (clockRuns) nanos += 10000;
    }
};

int main() {
    ResetRegisters video{0x2000, 0x2, 4};
    video.scratchHandshake = true;
    assert(TGLResetPoll::wait(video, 0x2000));
    assert(video.reads == 4 && video.delays == 3);
    const std::vector<std::pair<uint32_t, uint32_t>> scratchWrites{
        {0x4100, 0xf0f0b1b1}, {0x4104, 0xf0f0b2b2}, {0xcec4, 4}};
    assert(video.writes == scratchWrites);

    ResetRegisters render{0x2, 0x2000, 3};
    assert(TGLResetPoll::wait(render, 0x2));
    assert(render.reads == 3 && render.writes.empty());

    const std::vector<std::pair<uint32_t, uint32_t>> timeoutWrites{{0x4a08, 0x40000}};
    ResetRegisters timeLimit{0x2000, 0, 500};
    assert(!TGLResetPoll::wait(timeLimit, 0x2000));
    assert(timeLimit.nanos == 2000000 && timeLimit.writes == timeoutWrites);

    ResetRegisters readLimit{0x2000, 0, 500};
    readLimit.clockRuns = false;
    assert(!TGLResetPoll::wait(readLimit, 0x2000));
    assert(readLimit.reads == 201 && readLimit.delays == 200 && readLimit.writes == timeoutWrites);
    puts("Full VECS and render domains, scratch handshake and both timeout bounds passed.");
}
