// Queue ownership at the exact host-scheduler GPU reset attribution site.
#ifndef kern_tgl_recovery_channel_hpp
#define kern_tgl_recovery_channel_hpp

#include "kern_tgl_push_wait.hpp"

namespace TGLRecovery {

using GetActiveContexts = void (*)(void *, unsigned, void **, uint64_t *, void **);
using SchedulerEngineAction = void (*)(void *, unsigned);
// Native checkForProgress already observed no context switch over its
// 25,000 100-microsecond waits. Require the current item to span that poll.
constexpr uint64_t RenderTimeout = TGLPushWait::NativeSleeps * 100000ULL;

struct RecoveryQueue {
    bool observed {};
    unsigned queued {}, unfinished {};
    bool currentUnfinished {};
};

template<class Memory>
RecoveryQueue observeQueue(Memory &memory, uintptr_t scheduler, uintptr_t stamps,
                          unsigned index, uintptr_t current = 0, uintptr_t active = 0) {
    constexpr unsigned mask = TGLPushWait::Slots - 1;
    const auto queueSlot = scheduler + 0xAA0 + index * sizeof(uintptr_t);
    const auto stampSlot = stamps + index * 64;
    uintptr_t queue {}, finalQueue {};
    uint64_t retired {}, pushed {}, finalRetired {}, finalPushed {};
    uint32_t returned {}, finalReturned {};
    if (index >= 64 || !stamps || !memory.read(queueSlot, queue) || !queue ||
        !memory.read(queue + 0x4000, retired) || !memory.read(queue + 0x4048, pushed) ||
        retired > mask || pushed > mask || !memory.read(stampSlot, returned))
        return {};

    RecoveryQueue result {};
    for (auto slot = retired; slot != pushed; slot = (slot + 1) & mask) {
        const auto item = queue + slot * 32;
        uintptr_t context {};
        uint32_t stamp {};
        if (!memory.read(item, context) || !context || !memory.read(item + 0x18, stamp))
            return {};
        ++result.queued;
        if (TGLPushWait::forward(returned, stamp)) {
            ++result.unfinished;
            result.currentUnfinished |= item == current && context == active;
        }
    }
    if (!memory.read(queueSlot, finalQueue) || !memory.read(queue + 0x4000, finalRetired) ||
        !memory.read(queue + 0x4048, finalPushed) || !memory.read(stampSlot, finalReturned) ||
        queue != finalQueue || retired != finalRetired || pushed != finalPushed || returned != finalReturned)
        return {};
    result.observed = true;
    return result;
}

struct RecoveryAttribution {
    RecoveryQueue requested {}, active {};
    int activeIndex {-1};
    bool selectActive {}, notifyIdle {};
};

// Called after the native timeout has detected no progress, paused scheduling
// and halted the streamer. Permit the native active-channel branch only with
// unfinished work on both queues and ownership of the current exec-list item.
template<class Memory>
RecoveryAttribution attributeRenderTimeout(Memory &memory, uintptr_t owner, uintptr_t scheduler,
                                            unsigned engine, unsigned index, uintptr_t active,
                                            uint64_t elapsed) {
    RecoveryAttribution result {};
    uintptr_t task {};
    uint8_t paused {};
    if (index >= 64 || !memory.read(scheduler + 0xA88, paused) || paused != 1 ||
        !memory.read(owner + 0x150, task) || !task)
        return result;
    const auto stamps = memory.getStamps(task);
    result.requested = observeQueue(memory, scheduler, stamps, index);
    if (engine != 0 || index >= 24)
        return result;

    uintptr_t streamer {}, streamOwner {}, streamScheduler {}, current {};
    uint32_t port {}, finalPort {};
    if (!memory.read(scheduler + 0xCA0, streamer) || !streamer ||
        !memory.read(streamer + 0x10, streamOwner) || streamOwner != owner ||
        !memory.read(streamer + 0x20, streamScheduler) || streamScheduler != scheduler ||
        !memory.read(streamer + 0x50, port) || port > 1)
        return result;
    const auto portSlot = streamer + 0x30 + port * 16;
    if (!memory.read(portSlot, current))
        return result;
    if (!active) {
        uintptr_t next {}, finalCurrent {};
        result.notifyIdle = result.requested.unfinished && !current &&
            memory.read(portSlot + 8, next) && !next &&
            memory.read(streamer + 0x50, finalPort) && finalPort == port &&
            memory.read(portSlot, finalCurrent) && !finalCurrent;
        return result;
    }

    uintptr_t channel {}, channelOwner {}, ring {}, ringContext {}, ringStamps {};
    uint32_t activeIndex {}, ringIndex {};
    uint8_t ringEngine {};
    if (!memory.read(active + 0xB8, channel) || !channel ||
        !memory.read(channel + 0x18, channelOwner) || channelOwner != owner ||
        !memory.read(channel + 0x20, activeIndex) || activeIndex >= 24 ||
        !memory.read(channel + 0x130, ring) || !ring ||
        !memory.read(ring + 0x20, ringContext) || ringContext != active ||
        !memory.read(ring + 0x30, ringStamps) || ringStamps != stamps ||
        !memory.read(ring + 0x38, ringIndex) || ringIndex != activeIndex ||
        !memory.read(ring + 0x40, ringEngine) || ringEngine != 0)
        return result;
    result.activeIndex = static_cast<int>(activeIndex);

    if (!current)
        return result;
    result.active = observeQueue(memory, scheduler, stamps, activeIndex, current, active);
    uintptr_t finalCurrent {};
    result.selectActive = index != activeIndex && elapsed >= RenderTimeout &&
        result.requested.unfinished && result.active.currentUnfinished &&
        memory.read(streamer + 0x50, finalPort) && port == finalPort &&
        memory.read(portSlot, finalCurrent) && current == finalCurrent;
    return result;
}

}
#endif
