//
//  kern_tgl_render_reset.hpp
//  WhateverXe
//
//  Coupled Render Reset Domain (RCS0 + CCS0 + RCU_MODE) recovery for Gen12/TGL host mode.
//

#ifndef kern_tgl_render_reset_hpp
#define kern_tgl_render_reset_hpp

#include <stddef.h>
#include <stdint.h>

namespace TGLRenderReset {

inline constexpr uint32_t EngineRCS = 0;
inline constexpr uint32_t EngineCCS = 1;
inline constexpr uint32_t GDRSTRenderDomain = 0x2u;

inline constexpr uint32_t RegRCSHwsPga = 0x02080u;
inline constexpr uint32_t RegRCSResetCtrl = 0x020d0u;
inline constexpr uint32_t RegRCSGfxMode = 0x0229cu;
inline constexpr uint32_t RegRCSForceToNonPriv0 = 0x024d0u;

inline constexpr uint32_t RegRcuAsyncFlush = 0x0ce90u;
inline constexpr uint32_t RegRcuMode = 0x14800u;

inline constexpr uint32_t RegCCSRcPsmiCtrl = 0x1a050u;
inline constexpr uint32_t RegCCSHwsPga = 0x1a080u;
inline constexpr uint32_t RegCCSResetCtrl = 0x1a0d0u;
inline constexpr uint32_t RegCCSGfxMode = 0x1a29cu;
inline constexpr uint32_t RegCCSForceToNonPriv0 = 0x1a4d0u;

inline constexpr uint32_t CCSScratchFallbackVal = 0x0000b134u;
inline constexpr uint32_t CCSScratchGdrstDefault = 0x0000e000u;
inline constexpr uint32_t GfxModeExeclist12Bit = 0x00000008u;

inline constexpr size_t MaxSavedRegs = 48;
inline constexpr uint32_t MaxCsbWaitSpins = 10000;

struct ResetRegEntry {
	uint32_t reg;
	uint32_t saved;
	uint8_t masked;
	uint8_t reserved[27];
};
static_assert(sizeof(ResetRegEntry) == 0x24, "Unexpected ResetRegEntry size");

struct ResetRegTable {
	uint64_t count;
	uint64_t capacity;
	ResetRegEntry *entries;
};

struct SavedSnapshot {
	uint32_t reg;
	uint32_t value;
	bool masked;
};

struct ActiveResetState {
	void *owner {};
	volatile void *bar {};
	uint32_t rcuBefore {};
	uint32_t rcuAfterGdrst {};
	uint32_t rcuAfterRestore {};
	uint32_t savedCCS1a050 {};
	uint32_t savedCCS1a4d0 {};
	bool trackCCSNonPriv {};
	bool ccsEnabledFlag {};
	bool rcuAsyncFlushFlag {};
	bool rcuRestorePending {};
	bool rcuRestoredInCallback {};
};

enum Outcome : uint64_t {
	OutcomeCoupledOK = 1,
	OutcomeAbortedEarlyResumed = 2,
	OutcomeOrigFailedResumed = 3,
	OutcomePassthrough = 4,
	OutcomeReentrantSkip = 5,
};

struct TraceRecord {
	uint32_t initiatingEngine;
	uint32_t peerEngine;
	uint64_t outcome;
	uint64_t peerTableCount;
	uint32_t peerHwsBefore;
	uint32_t peerHwsAfter;
	uint32_t peerGfxModeBefore;
	uint32_t peerGfxModeAfter;
	uint32_t peerNonPrivBefore;
	uint32_t peerNonPrivAfter;
	uint32_t peerResetCtrlAfter;
	uint32_t csbWaitSpins;
	uint32_t rcuBefore;
	uint32_t rcuAfterGdrst;
	uint32_t rcuAfterRestore;
	bool csbTimedOut;
	bool ccsNonPrivRestored;
	bool origSucceeded;
	bool rcuRestoredInCallback;
};

struct RingOffsets {
	static constexpr size_t Owner = 0x10;
	static constexpr size_t Engine = 0x40;
	static constexpr size_t MMIO = 0x50;
	static constexpr size_t GdrstMask = 0x70;
};

struct OwnerOffsets {
	static constexpr size_t RcuFeatureByte = 0xfe9;  // bit 4 == btl $0x1c, 0xfe6(%rdi)
	static constexpr size_t Flags64 = 0x1190;        // bit 33 == RCU_MODE CCS enable
	static constexpr size_t CCSInitFlags = 0x1191;   // bit 0 == FORCE_TO_NONPRIV init
	static constexpr size_t Bar = 0x1240;
	static constexpr size_t Scheduler = 0x1250;
	static constexpr size_t EnabledMask = 0x1300;
	static constexpr size_t HwspBuffers = 0x1408;
};

struct SchedulerOffsets {
	static constexpr size_t Streamers = 0xca0;
};

struct StreamerOffsets {
	static constexpr size_t CsbInFlight = 0x1c38;
};

struct Ops {
	bool (*origReset)(void *ring, void *context) {};
	uint32_t (*mmioRead)(volatile void *bar, uint32_t reg) {};
	void (*mmioWrite)(volatile void *bar, uint32_t reg, uint32_t value) {};
	uint32_t (*getDefaultResetValue)(void *owner, uint32_t reg) {};
	void (*haltCS)(void *scheduler, uint32_t engine) {};
	void (*resumeCS)(void *scheduler, uint32_t engine) {};
	void (*processGPUReset)(void *scheduler, uint32_t engine, void *context) {};
	void (*forceWake)(void *owner, bool enable, unsigned domains) {};
	uint64_t (*getGPUAddress)(void *buffer) {};
	void (*pauseSpin)() {};
	uint32_t (*atomicLoad32)(const volatile uint32_t *ptr) {};
	const ResetRegTable *rcsResetTable {};
	const ResetRegTable *ccsResetTable {};
};

inline uint32_t defaultMMIORead(volatile void *bar, uint32_t reg) {
	return *reinterpret_cast<const volatile uint32_t *>(reinterpret_cast<const volatile uint8_t *>(bar) + reg);
}

inline void defaultMMIOWrite(volatile void *bar, uint32_t reg, uint32_t value) {
	*reinterpret_cast<volatile uint32_t *>(reinterpret_cast<volatile uint8_t *>(bar) + reg) = value;
}

inline uint32_t defaultAtomicLoad32(const volatile uint32_t *ptr) {
	return __atomic_load_n(ptr, __ATOMIC_ACQUIRE);
}

template <typename T>
inline T readField(const void *base, size_t offset) {
	T value {};
	__builtin_memcpy(&value, reinterpret_cast<const uint8_t *>(base) + offset, sizeof(T));
	return value;
}

inline uint32_t peerHwsReg(uint32_t engine) {
	return engine == EngineRCS ? RegRCSHwsPga : RegCCSHwsPga;
}

inline uint32_t peerResetCtrlReg(uint32_t engine) {
	return engine == EngineRCS ? RegRCSResetCtrl : RegCCSResetCtrl;
}

inline uint32_t peerGfxModeReg(uint32_t engine) {
	return engine == EngineRCS ? RegRCSGfxMode : RegCCSGfxMode;
}

inline uint32_t peerNonPrivReg(uint32_t engine) {
	return engine == EngineRCS ? RegRCSForceToNonPriv0 : RegCCSForceToNonPriv0;
}

inline uint32_t resolveFallbackValue(void *owner, uint32_t engine, uint32_t reg, uint32_t currentVal, const Ops &ops) {
	uint32_t val = currentVal;
	if (ops.getDefaultResetValue) {
		const uint32_t def = ops.getDefaultResetValue(owner, reg);
		if (def != 0)
			val = def;
	}
	if (val == 0 && reg == peerHwsReg(engine) && ops.getGPUAddress) {
		void *hwspBuf = readField<void *>(owner, OwnerOffsets::HwspBuffers + static_cast<size_t>(engine) * sizeof(void *));
		if (hwspBuf)
			val = static_cast<uint32_t>(ops.getGPUAddress(hwspBuf));
	}
	if (reg == peerGfxModeReg(engine))
		val |= GfxModeExeclist12Bit;
	return val;
}

// Restores Render-domain RCU_MODE (0x14800 bit 0 = CCS_ENABLE) and associated CCS setup registers
// immediately after GDRST=0x02 completes, before any 0x1a000..0x1afff writes or CCS ELSP replay.
inline void restoreRcuModeIfPending(ActiveResetState &state, const Ops &ops) {
	if (!state.rcuRestorePending || !state.bar)
		return;
	state.rcuRestorePending = false;
	const auto readReg = ops.mmioRead ? ops.mmioRead : defaultMMIORead;
	const auto writeReg = ops.mmioWrite ? ops.mmioWrite : defaultMMIOWrite;

	state.rcuAfterGdrst = readReg(state.bar, RegRcuMode);
	if (state.ccsEnabledFlag || (state.rcuBefore & 1u) != 0) {
		const uint32_t rcuWrite = (state.rcuAfterGdrst & 0xfffefffeu) | 0x00010001u;
		writeReg(state.bar, RegRcuMode, rcuWrite);
		state.rcuAfterRestore = readReg(state.bar, RegRcuMode);
	} else {
		state.rcuAfterRestore = state.rcuAfterGdrst;
	}

	if (state.ccsEnabledFlag && state.rcuAsyncFlushFlag) {
		const uint32_t ce = readReg(state.bar, RegRcuAsyncFlush);
		writeReg(state.bar, RegRcuAsyncFlush, ce | 0x00010001u);
		(void)readReg(state.bar, RegRcuAsyncFlush);
	}

	if (state.savedCCS1a050 != 0) {
		const uint32_t low = state.savedCCS1a050 & 0xffffu;
		if (low != 0) {
			writeReg(state.bar, RegCCSRcPsmiCtrl, low | (low << 16));
			(void)readReg(state.bar, RegCCSRcPsmiCtrl);
		}
	}

	if (state.trackCCSNonPriv) {
		writeReg(state.bar, RegCCSForceToNonPriv0, state.savedCCS1a4d0);
		(void)readReg(state.bar, RegCCSForceToNonPriv0);
	}
}

// Invoked from IntelAccelerator::getDefaultResetValue(owner, reg) wrapper.
// In AppleIntelTGLGraphics resetGraphicsEngine (0x4380c), this is called right after GDRST clears
// and strictly before the first register write (0x43832) or scheduler processGPUReset (0x4385b).
inline uint32_t handleGetDefaultResetValue(void *owner, uint32_t reg, ActiveResetState *activeState, const Ops &ops) {
	if (activeState && activeState->owner == owner && activeState->rcuRestorePending) {
		restoreRcuModeIfPending(*activeState, ops);
		activeState->rcuRestoredInCallback = true;
	}
	uint32_t def = ops.getDefaultResetValue ? ops.getDefaultResetValue(owner, reg) : 0;
	if (activeState && activeState->owner == owner && def == 0) {
		if (reg == RegCCSHwsPga && ops.getGPUAddress) {
			void *hwsp1 = readField<void *>(owner, OwnerOffsets::HwspBuffers + sizeof(void *));
			if (hwsp1)
				def = static_cast<uint32_t>(ops.getGPUAddress(hwsp1));
		} else if (reg == RegCCSGfxMode) {
			def = GfxModeExeclist12Bit;
		}
	}
	return def;
}

inline bool resetCoupled(void *ring, void *context, const Ops &ops, SavedSnapshot *scratch, size_t scratchCap,
                         TraceRecord *outTrace = nullptr, ActiveResetState *activeState = nullptr) {
	TraceRecord trace {};
	ActiveResetState localState {};
	ActiveResetState &state = activeState ? *activeState : localState;
	state = ActiveResetState {};

	auto finish = [&](bool result) {
		state.rcuRestorePending = false;
		state.owner = nullptr;
		state.bar = nullptr;
		if (outTrace)
			*outTrace = trace;
		return result;
	};

	if (!ops.origReset)
		return finish(false);
	if (!ring) {
		trace.outcome = OutcomePassthrough;
		trace.origSucceeded = ops.origReset(ring, context);
		return finish(trace.origSucceeded);
	}

	void *owner = readField<void *>(ring, RingOffsets::Owner);
	const uint32_t engine = readField<uint8_t>(ring, RingOffsets::Engine);
	const uint32_t gdrstMask = readField<uint32_t>(ring, RingOffsets::GdrstMask);
	trace.initiatingEngine = engine;

	if (!owner || gdrstMask != GDRSTRenderDomain || (engine != EngineRCS && engine != EngineCCS) ||
	    !ops.haltCS || !ops.resumeCS || !ops.processGPUReset || !ops.forceWake || !scratch || scratchCap == 0) {
		trace.outcome = OutcomePassthrough;
		trace.origSucceeded = ops.origReset(ring, context);
		return finish(trace.origSucceeded);
	}

	const uint32_t peerEngine = 1u - engine;
	trace.peerEngine = peerEngine;

	volatile void *bar = readField<volatile void *>(owner, OwnerOffsets::Bar);
	if (!bar)
		bar = readField<volatile void *>(ring, RingOffsets::MMIO);
	void *scheduler = readField<void *>(owner, OwnerOffsets::Scheduler);
	const uint64_t enabledMask = readField<uint64_t>(owner, OwnerOffsets::EnabledMask);
	void *peerStreamer = scheduler ? readField<void *>(scheduler, SchedulerOffsets::Streamers + static_cast<size_t>(peerEngine) * sizeof(void *)) : nullptr;
	const ResetRegTable *peerTable = (peerEngine == EngineRCS) ? ops.rcsResetTable : ops.ccsResetTable;

	if (!bar || !scheduler || ((enabledMask >> peerEngine) & 1ull) == 0 || !peerStreamer || !peerTable || !peerTable->entries) {
		trace.outcome = OutcomePassthrough;
		trace.origSucceeded = ops.origReset(ring, context);
		return finish(trace.origSucceeded);
	}

	const auto readReg = ops.mmioRead ? ops.mmioRead : defaultMMIORead;
	const auto writeReg = ops.mmioWrite ? ops.mmioWrite : defaultMMIOWrite;
	const auto loadAtomic = ops.atomicLoad32 ? ops.atomicLoad32 : defaultAtomicLoad32;

	const uint64_t regCount = (peerTable->count < scratchCap) ? peerTable->count : scratchCap;
	trace.peerTableCount = regCount;

	// Hold outer Render forcewake across halt, GDRST reset, RCU_MODE/peer restore, and peer scheduler replay.
	ops.forceWake(owner, true, 7);
	ops.haltCS(scheduler, peerEngine);

	trace.peerHwsBefore = readReg(bar, peerHwsReg(peerEngine));
	trace.peerGfxModeBefore = readReg(bar, peerGfxModeReg(peerEngine));
	trace.peerNonPrivBefore = readReg(bar, peerNonPrivReg(peerEngine));

	for (uint64_t i = 0; i < regCount; ++i) {
		const ResetRegEntry &entry = peerTable->entries[i];
		const uint32_t raw = readReg(bar, entry.reg);
		scratch[i] = {entry.reg, resolveFallbackValue(owner, peerEngine, entry.reg, raw, ops), entry.masked != 0};
	}

	const uint64_t flags64 = readField<uint64_t>(owner, OwnerOffsets::Flags64);
	const uint8_t ccsInitFlags = readField<uint8_t>(owner, OwnerOffsets::CCSInitFlags);
	const uint8_t rcuFeatureByte = readField<uint8_t>(owner, OwnerOffsets::RcuFeatureByte);

	const bool trackCCSNonPriv = (ccsInitFlags & 1u) != 0;
	uint32_t savedCCSNonPriv = 0;
	if (trackCCSNonPriv) {
		savedCCSNonPriv = readReg(bar, RegCCSForceToNonPriv0);
		if (savedCCSNonPriv == 0 || savedCCSNonPriv == CCSScratchGdrstDefault)
			savedCCSNonPriv = CCSScratchFallbackVal;
	}

	state.owner = owner;
	state.bar = bar;
	state.rcuBefore = readReg(bar, RegRcuMode);
	state.savedCCS1a050 = readReg(bar, RegCCSRcPsmiCtrl);
	state.savedCCS1a4d0 = savedCCSNonPriv;
	state.trackCCSNonPriv = trackCCSNonPriv;
	state.ccsEnabledFlag = (((flags64 >> 33) & 1ull) != 0) || (((enabledMask >> EngineCCS) & 1ull) != 0);
	state.rcuAsyncFlushFlag = (rcuFeatureByte & 0x10u) != 0;
	state.rcuRestorePending = true;
	state.rcuRestoredInCallback = false;
	trace.rcuBefore = state.rcuBefore;

	const bool ok = ops.origReset(ring, context);
	trace.origSucceeded = ok;

	const uint32_t resetCtrlAfter = readReg(bar, peerResetCtrlReg(peerEngine));
	trace.peerResetCtrlAfter = resetCtrlAfter;

	// If native reset returned false or aborted early before asserting GDRST,
	// peer's STOP_RING bit (bit 0) remains set. Resume peer CS cleanly without rewriting state.
	if (!ok || (resetCtrlAfter & 1u) != 0) {
		state.rcuRestorePending = false;
		ops.resumeCS(scheduler, peerEngine);
		trace.peerHwsAfter = readReg(bar, peerHwsReg(peerEngine));
		trace.peerGfxModeAfter = readReg(bar, peerGfxModeReg(peerEngine));
		trace.peerNonPrivAfter = readReg(bar, peerNonPrivReg(peerEngine));
		trace.rcuAfterGdrst = state.rcuAfterGdrst;
		trace.rcuAfterRestore = readReg(bar, RegRcuMode);
		trace.rcuRestoredInCallback = state.rcuRestoredInCallback;
		trace.outcome = ok ? OutcomeAbortedEarlyResumed : OutcomeOrigFailedResumed;
		ops.forceWake(owner, false, 7);
		return finish(ok);
	}

	// Fallback if the initiating table had 0 entries and getDefaultResetValue was never invoked.
	restoreRcuModeIfPending(state, ops);
	trace.rcuAfterGdrst = state.rcuAfterGdrst;
	trace.rcuAfterRestore = state.rcuAfterRestore;
	trace.rcuRestoredInCallback = state.rcuRestoredInCallback;

	// Drain any in-flight CSB interrupt work on the peer streamer before restoring MMIO and replaying.
	const volatile uint32_t *csbInFlightPtr = reinterpret_cast<const volatile uint32_t *>(
	    reinterpret_cast<const uint8_t *>(peerStreamer) + StreamerOffsets::CsbInFlight);
	uint32_t spins = 0;
	while (loadAtomic(csbInFlightPtr) != 0 && spins < MaxCsbWaitSpins) {
		if (ops.pauseSpin)
			ops.pauseSpin();
		++spins;
	}
	trace.csbWaitSpins = spins;
	trace.csbTimedOut = (loadAtomic(csbInFlightPtr) != 0);

	for (uint64_t i = 0; i < regCount; ++i) {
		uint32_t val = resolveFallbackValue(owner, peerEngine, scratch[i].reg, scratch[i].value, ops);
		if (scratch[i].masked)
			val |= 0xffff0000u;
		writeReg(bar, scratch[i].reg, val);
	}

	if (peerEngine == EngineCCS && trackCCSNonPriv) {
		writeReg(bar, RegCCSForceToNonPriv0, savedCCSNonPriv);
		trace.ccsNonPrivRestored = true;
	}

	ops.processGPUReset(scheduler, peerEngine, nullptr);

	trace.peerHwsAfter = readReg(bar, peerHwsReg(peerEngine));
	trace.peerGfxModeAfter = readReg(bar, peerGfxModeReg(peerEngine));
	trace.peerNonPrivAfter = readReg(bar, peerNonPrivReg(peerEngine));
	trace.outcome = OutcomeCoupledOK;

	ops.forceWake(owner, false, 7);
	return finish(true);
}

}  // namespace TGLRenderReset

#endif /* kern_tgl_render_reset_hpp */
