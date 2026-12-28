// Host Scheduler 5, RCS only. Based on the reset-accounting analysis and
// native replay by 91270, WhateverXe commit 3622118b314b60e86cadb08072491c46fc1ed6cf.
// This path handles a single active context with a verified queue prefix.
// The existing CSB12 wrapper remains the sole reset entry.
#ifndef kern_tgl_render_queue_hpp
#define kern_tgl_render_queue_hpp

#include "kern_tgl_recovery.hpp"

namespace TGLRenderQueue {
using TGLRecovery::field;
using One = void (*)(void *);
using Emit = void (*)(void *, uint32_t, uint32_t *);
using Enable = void (*)(void *, int);
using Submit = void (*)(void *, uint32_t);

struct Targets {
    One begin, reset;
    Emit emit;
    TGLRecovery::UpdateTail publish;
    One finish;  // The already-qualified endReset + hardware tail repair.
    Enable irq;
    Submit submit;
    bool valid() const { return begin && reset && emit && publish && finish && irq && submit; }
};

// Fixed Tahoe TGL donor. No relocated calls, CSB head constant, routed
// entry points or the existing endReset branch in the compared spans.
struct Span { unsigned start, length; uint64_t hash; };
constexpr Span spans[] {
    {0x3A3AF,0x120,0x26FD158C69853406ULL}, // reset through active reference
    {0x3A4DB,0x50,0x1FEB57FBB952D70EULL},  // IRQ, bank switch, submit
    {0x4322E,0x4E,0xBF2BFC564ADAA941ULL},  // resetRing before memset
    {0x43280,0x67,0x8723287733F66FFAULL},  // resubmitStampToRing
    {0x3A53A,0x1C,0x2802A2023F7D0E60ULL},  // enableStampInterrupt
    {0x3A695,0x23,0xE0F4CCF6D146C949ULL},  // submit consumes opposite bank
    {0x3CA44,0x1B,0x42C048441ADBFB2CULL},  // active to idle
    {0x3D2C6,0xC,0x79447F83EDB77D5FULL},   // render skips flag 8
    {0x3BA2B,0x12,0x70AEB9FB6C8881D1ULL},  // prepareExecList
    {0x3BA58,0x46,0x58C658D87D1182E2ULL},
    {0x38D28,0xF,0x9F1A6F32D0D227B2ULL},   // push
    {0x7C8EC,0x14,0xCE5F7776259FD38CULL},  // beginReset
    {0xA0290,0x40,0xB930C50A38B5AB0DULL}   // stamp -> engine
};

inline bool matches(const uint8_t *image, unsigned long size) {
    if (!image || size < 0xA02D0) return false;
    for (const auto &span : spans) {
        uint64_t h = 14695981039346656037ULL;
        for (unsigned i=0; i<span.length; ++i)
            h = (h ^ image[span.start+i]) * 1099511628211ULL;
        if (h != span.hash) return false;
    }
    return true;
}

constexpr unsigned Mask = 511;
constexpr uint32_t Stamp = 2, Skip = 8;
inline uint8_t *slot(void *queue, unsigned pos) {
    return static_cast<uint8_t *>(queue) + (pos & Mask) * 32;
}
inline int16_t refs(void *context, unsigned off) {
    return __atomic_load_n(&field<int16_t>(context,off),__ATOMIC_ACQUIRE);
}

struct Plan {
    void *st, *queue, *context, *ring, *item;
    unsigned bank, index, next, count, skips, prefix;
};

// Same serialized, paused reset site as the donor. Qualify before the first
// ring write. No temporarily advanced retirement cursor or synthetic stamp.
inline bool prepare(void *st, Plan &p) {
    if (!st) return false;
    auto desc=field<void *>(st,0x28);
    auto owner=field<void *>(st,0x10);
    auto scheduler=field<void *>(st,0x20);
    if (!desc || field<uint8_t>(desc,0) || !owner || !scheduler ||
        field<void *>(owner,0x1250)!=scheduler || field<void *>(scheduler,0x10)!=owner ||
        field<void *>(scheduler,0xCA0)!=st) return false;
    const unsigned bank=field<uint32_t>(st,0x50);
    if (bank>1 || field<uint8_t>(st,0x1C3C)!=1) return false;
    const unsigned active=0x30+bank*16, other=0x30+(1-bank)*16;
    auto item=field<void *>(st,active);
    if (!item || field<void *>(st,active+8) || field<void *>(st,other) ||
        field<void *>(st,other+8)) return false;
    auto ctx=field<void *>(item,0);
    if (!ctx || field<uint8_t>(ctx,0x6C)!=0 || refs(ctx,0x62)!=1 || refs(ctx,0x64)!=0) return false;
    auto ch=field<void *>(ctx,0xB8);
    if (!ch || field<void *>(ch,0x18)!=owner) return false;
    const unsigned idx=field<uint32_t>(ch,0x20);
    auto ring=field<void *>(ch,0x130);
    if (idx>=24 || !ring || field<void *>(ring,0x10)!=owner ||
        field<void *>(ring,0x20)!=ctx || field<uint32_t>(ring,0x38)!=idx ||
        field<uint8_t>(ring,0x40)!=0 || field<void *>(st,0x1400+idx*32) ||
        field<void *>(st,0x1410+idx*32)) return false;
    const auto qoff=0xAA0+idx*8;
    auto q=field<void *>(scheduler,qoff);
    if (!q) return false;
    const auto r=field<uint64_t>(q,0x4000), e=field<uint64_t>(q,0x4040);
    const auto u=field<uint64_t>(q,0x4048), n=field<uint64_t>(item,0x10);
    if (r>Mask || e>Mask || u>Mask || n!=e || item!=slot(q,(unsigned(e)+Mask)&Mask)) return false;
    const unsigned prefix=(e-r)&Mask, total=(u-r)&Mask, suffix=(u-e)&Mask;
    if (!prefix || prefix>total ||
        !(field<uint32_t>(item,0x1C)&Stamp)) return false;
    unsigned skips=0, released=0;
    for (unsigned i=0; i<total; ++i) {
        auto entry=slot(q,static_cast<unsigned>(r)+i);
        const auto flags=field<uint32_t>(entry,0x1C);
        if (field<void *>(entry,0)!=ctx || !(flags&1) || (flags&~15U)) return false;
        if (flags&Skip) {
            if (i<prefix || (flags&Stamp)) return false;
            ++released;
        } else if (i>=prefix && !(flags&Stamp)) ++skips;
    }
    // Reject ownership/cursor changes across observation. A second reset
    // before evaluation can see skips that have already released their refs.
    if (field<void *volatile>(scheduler,qoff)!=q || field<void *volatile>(st,active)!=item ||
        field<volatile uint32_t>(st,0x50)!=bank || field<volatile uint8_t>(st,0x1C3C)!=1 ||
        field<volatile uint64_t>(q,0x4000)!=r || field<volatile uint64_t>(q,0x4040)!=e ||
        field<volatile uint64_t>(q,0x4048)!=u || field<volatile uint64_t>(item,0x10)!=n ||
        refs(ctx,0x60)!=static_cast<int16_t>(suffix-released) || refs(ctx,0x62)!=1 || refs(ctx,0x64)!=0)
        return false;
    p={st,q,ctx,ring,item,bank,idx,static_cast<unsigned>(e),suffix,skips,prefix};
    return true;
}

// Called only after the existing CSB12 initialization and validated posting
// read. The one active reference transfers with the same work item. The
// native ActiveToIdle handler releases it exactly once.
inline void replay(const Plan &p, const Targets &t) {
    field<uint32_t>(p.item,0xC)=0;
    t.begin(p.context);
    t.reset(p.ring);
    uint32_t tail=0;
    t.emit(p.ring,field<uint32_t>(p.item,0x18),&tail);
    t.publish(p.context,tail);
    for (unsigned i=0; i<p.count; ++i) {
        auto entry=slot(p.queue,p.next+i);
        auto &flags=field<uint32_t>(entry,0x1C);
        if (flags&Stamp) {
            field<uint32_t>(entry,0xC)=0;
            t.emit(p.ring,field<uint32_t>(entry,0x18),&field<uint32_t>(entry,8));
        } else if (!(flags&Skip)) {
            // The donor marks non-stamps skipped. evalWorkQueues then
            // bypasses its usual decrement, so release that slot here.
            flags|=Skip;
            __atomic_fetch_sub(&field<int16_t>(p.context,0x60),1,__ATOMIC_ACQ_REL);
        }
    }
    field<uint8_t>(p.context,0xC9)=1;
    t.finish(p.context);
    if (!(field<uint64_t>(p.st,0xC0)&(1ULL<<p.index))) t.irq(p.st,static_cast<int>(p.index));
    field<uint32_t>(p.st,0x50)=1-p.bank;
    t.submit(p.st,0x80);
}
}
#endif
