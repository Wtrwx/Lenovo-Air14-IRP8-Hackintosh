#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

#include "../WhateverXe/kern_tgl_render_reset.hpp"

namespace {

struct FakeMMIO {
	static constexpr size_t Size = 0x20000;
	uint8_t mem[Size] {};
	std::vector<uint32_t> writeRegs;
	std::vector<uint32_t> writeVals;

	uint32_t read32(uint32_t reg) const {
		if (reg + 4 > Size)
			abort();
		uint32_t v = 0;
		memcpy(&v, mem + reg, 4);
		return v;
	}
	void write32(uint32_t reg, uint32_t val, bool record = true) {
		if (reg + 4 > Size)
			abort();
		if (record) {
			writeRegs.push_back(reg);
			writeVals.push_back(val);
		}
		memcpy(mem + reg, &val, 4);
	}
};

struct FakeRig {
	uint8_t owner[0x1500] {};
	uint8_t scheduler[0xd00] {};
	uint8_t streamer0[0x1d00] {};
	uint8_t streamer1[0x1d00] {};
	uint8_t ring[0x100] {};
	uint8_t hwsp0[16] {};
	uint8_t hwsp1[16] {};
	FakeMMIO mmio {};

	TGLRenderReset::ResetRegEntry rcsEntries[4] {};
	TGLRenderReset::ResetRegEntry ccsEntries[4] {};
	TGLRenderReset::ResetRegTable rcsTable {};
	TGLRenderReset::ResetRegTable ccsTable {};
	TGLRenderReset::ActiveResetState activeState {};
	TGLRenderReset::Ops ops {};

	int forceWakeDepth = 0;
	int maxForceWakeDepth = 0;
	bool sawZeroForceWake = false;
	std::vector<uint32_t> haltedEngines;
	std::vector<uint32_t> resumedEngines;
	std::vector<uint32_t> replayedEngines;
	std::vector<void *> replayContexts;
	int origCalls = 0;
	int droppedCCSRegWrites = 0;
	int ccsReplayWhileDisabled = 0;
	bool simulateGDRSTWipe = true;
	bool simulateEarlyAbort = false;
	bool origReturnValue = true;
	uint32_t csbSpinsBeforeClear = 0;
	bool keepCsbBusyForever = false;

	void writePtr(uint8_t *buf, size_t off, const void *ptr) {
		memcpy(buf + off, &ptr, sizeof(ptr));
	}
	template <typename T>
	void writeVal(uint8_t *buf, size_t off, T v) {
		memcpy(buf + off, &v, sizeof(v));
	}

	FakeRig() {
		resetRig(0);
	}

	void resetRig(uint32_t initiatingEngine) {
		memset(owner, 0, sizeof(owner));
		memset(scheduler, 0, sizeof(scheduler));
		memset(streamer0, 0, sizeof(streamer0));
		memset(streamer1, 0, sizeof(streamer1));
		memset(ring, 0, sizeof(ring));
		memset(mmio.mem, 0, sizeof(mmio.mem));
		mmio.writeRegs.clear();
		mmio.writeVals.clear();
		activeState = TGLRenderReset::ActiveResetState {};
		forceWakeDepth = 0;
		maxForceWakeDepth = 0;
		sawZeroForceWake = false;
		haltedEngines.clear();
		resumedEngines.clear();
		replayedEngines.clear();
		replayContexts.clear();
		origCalls = 0;
		droppedCCSRegWrites = 0;
		ccsReplayWhileDisabled = 0;
		simulateGDRSTWipe = true;
		simulateEarlyAbort = false;
		origReturnValue = true;
		csbSpinsBeforeClear = 0;
		keepCsbBusyForever = false;

		writePtr(ring, TGLRenderReset::RingOffsets::Owner, owner);
		writeVal<uint8_t>(ring, TGLRenderReset::RingOffsets::Engine, static_cast<uint8_t>(initiatingEngine));
		writePtr(ring, TGLRenderReset::RingOffsets::MMIO, mmio.mem);
		writeVal<uint32_t>(ring, TGLRenderReset::RingOffsets::GdrstMask, TGLRenderReset::GDRSTRenderDomain);

		// Flags64: bit 33 (RCU_MODE CCS enable) | bit 8 (0x1191 bit 0 = FORCE_TO_NONPRIV init)
		writeVal<uint64_t>(owner, TGLRenderReset::OwnerOffsets::Flags64, (1ull << 33) | (1ull << 8));
		writeVal<uint8_t>(owner, TGLRenderReset::OwnerOffsets::RcuFeatureByte, 0x10u);
		writePtr(owner, TGLRenderReset::OwnerOffsets::Bar, mmio.mem);
		writePtr(owner, TGLRenderReset::OwnerOffsets::Scheduler, scheduler);
		writeVal<uint64_t>(owner, TGLRenderReset::OwnerOffsets::EnabledMask, 0x0full);
		writePtr(owner, TGLRenderReset::OwnerOffsets::HwspBuffers + 0 * sizeof(void *), hwsp0);
		writePtr(owner, TGLRenderReset::OwnerOffsets::HwspBuffers + 1 * sizeof(void *), hwsp1);

		writePtr(scheduler, TGLRenderReset::SchedulerOffsets::Streamers + 0 * sizeof(void *), streamer0);
		writePtr(scheduler, TGLRenderReset::SchedulerOffsets::Streamers + 1 * sizeof(void *), streamer1);

		rcsEntries[0] = {TGLRenderReset::RegRCSHwsPga, 0, 0, {}};
		rcsEntries[1] = {0x020c0u, 0, 1, {}};
		rcsEntries[2] = {TGLRenderReset::RegRCSGfxMode, 0, 1, {}};
		rcsEntries[3] = {TGLRenderReset::RegRCSForceToNonPriv0, 0, 0, {}};
		rcsTable = {4, 4, rcsEntries};

		ccsEntries[0] = {TGLRenderReset::RegCCSHwsPga, 0, 0, {}};
		ccsEntries[1] = {0x1a0c0u, 0, 1, {}};
		ccsEntries[2] = {0x1a09cu, 0, 1, {}};
		ccsEntries[3] = {TGLRenderReset::RegCCSGfxMode, 0, 1, {}};
		ccsTable = {4, 4, ccsEntries};

		// Healthy MMIO initial state for RCU_MODE, RCS0, and CCS0
		mmio.write32(TGLRenderReset::RegRcuMode, 0x00000001u, false);
		mmio.write32(TGLRenderReset::RegRcuAsyncFlush, 0x00000001u, false);

		mmio.write32(TGLRenderReset::RegRCSHwsPga, 0x40004000u, false);
		mmio.write32(0x020c0u, 0x00000120u, false);
		mmio.write32(TGLRenderReset::RegRCSGfxMode, 0x00000008u, false);
		mmio.write32(TGLRenderReset::RegRCSForceToNonPriv0, 0x0000e100u, false);

		mmio.write32(TGLRenderReset::RegCCSRcPsmiCtrl, 0x00001080u, false);
		mmio.write32(TGLRenderReset::RegCCSHwsPga, 0x40008000u, false);
		mmio.write32(0x1a0c0u, 0x00000240u, false);
		mmio.write32(0x1a09cu, 0x00000010u, false);
		mmio.write32(TGLRenderReset::RegCCSGfxMode, 0x00000008u, false);
		mmio.write32(TGLRenderReset::RegCCSForceToNonPriv0, TGLRenderReset::CCSScratchFallbackVal, false);
	}
};

FakeRig *gRig = nullptr;

uint32_t hookMMIORead(volatile void *, uint32_t reg) {
	// Emulate Gen12 hardware: when RCU_MODE bit 0 == 0, CCS0 MMIO reads as 0.
	if (reg >= 0x1a000u && reg < 0x1b000u && (gRig->mmio.read32(TGLRenderReset::RegRcuMode) & 1u) == 0)
		return 0;
	return gRig->mmio.read32(reg);
}

void hookMMIOWrite(volatile void *, uint32_t reg, uint32_t val) {
	if (reg == TGLRenderReset::RegRcuMode) {
		// Gen12 masked register: bit 16 enables write of bit 0.
		uint32_t cur = gRig->mmio.read32(reg);
		uint32_t mask = (val >> 16) & 0xffffu;
		uint32_t next = (cur & ~mask) | (val & mask);
		gRig->mmio.write32(reg, next, true);
		return;
	}
	// Emulate Gen12 hardware: writes to CCS0 (0x1a000..0x1afff) while RCU_MODE bit 0 == 0 are dropped!
	if (reg >= 0x1a000u && reg < 0x1b000u && (gRig->mmio.read32(TGLRenderReset::RegRcuMode) & 1u) == 0) {
		++gRig->droppedCCSRegWrites;
		return;
	}
	gRig->mmio.write32(reg, val, true);
}

uint32_t hookDefaultResetVal(void *, uint32_t reg) {
	if (reg == TGLRenderReset::RegRCSGfxMode)
		return 0x00000008u;
	if (reg == TGLRenderReset::RegRCSForceToNonPriv0)
		return 0x0000e100u;
	return 0;
}

void hookHaltCS(void *, uint32_t engine) {
	gRig->haltedEngines.push_back(engine);
	gRig->mmio.write32(TGLRenderReset::peerResetCtrlReg(engine), 0x3u, false);
}

void hookResumeCS(void *, uint32_t engine) {
	gRig->resumedEngines.push_back(engine);
	uint32_t ctrlReg = TGLRenderReset::peerResetCtrlReg(engine);
	gRig->mmio.write32(ctrlReg, gRig->mmio.read32(ctrlReg) & ~1u, false);
}

void hookProcessGPUReset(void *, uint32_t engine, void *ctx) {
	if (engine == TGLRenderReset::EngineCCS && (gRig->mmio.read32(TGLRenderReset::RegRcuMode) & 1u) == 0)
		++gRig->ccsReplayWhileDisabled;
	gRig->replayedEngines.push_back(engine);
	gRig->replayContexts.push_back(ctx);
}

void hookForceWake(void *, bool enable, unsigned) {
	if (enable) {
		++gRig->forceWakeDepth;
		if (gRig->forceWakeDepth > gRig->maxForceWakeDepth)
			gRig->maxForceWakeDepth = gRig->forceWakeDepth;
	} else {
		--gRig->forceWakeDepth;
		if (gRig->forceWakeDepth < 0)
			abort();
		if (gRig->forceWakeDepth == 0)
			gRig->sawZeroForceWake = true;
	}
}

uint64_t hookGetGPUAddress(void *buf) {
	if (buf == gRig->hwsp0)
		return 0x40004000ULL;
	if (buf == gRig->hwsp1)
		return 0x40008000ULL;
	return 0;
}

void hookPauseSpin() {
	if (!gRig->keepCsbBusyForever && gRig->csbSpinsBeforeClear > 0) {
		--gRig->csbSpinsBeforeClear;
		if (gRig->csbSpinsBeforeClear == 0) {
			uint32_t zero = 0;
			uint8_t *peerStreamer = (gRig->ring[TGLRenderReset::RingOffsets::Engine] == 0) ? gRig->streamer1 : gRig->streamer0;
			memcpy(peerStreamer + TGLRenderReset::StreamerOffsets::CsbInFlight, &zero, 4);
		}
	}
}

bool hookOrigReset(void *ring, void *context) {
	++gRig->origCalls;
	if (!gRig->origReturnValue)
		return false;
	if (gRig->simulateEarlyAbort)
		return true;

	const uint8_t initEngine = *reinterpret_cast<const uint8_t *>(reinterpret_cast<const uint8_t *>(ring) + TGLRenderReset::RingOffsets::Engine);
	if (gRig->simulateGDRSTWipe && (initEngine == TGLRenderReset::EngineRCS || initEngine == TGLRenderReset::EngineCCS)) {
		TGLRenderReset::ResetRegTable *initTbl = (initEngine == TGLRenderReset::EngineRCS) ? &gRig->rcsTable : &gRig->ccsTable;
		// Native 0x43739: snapshot initiating engine registers before GDRST
		for (uint64_t i = 0; i < initTbl->count; ++i)
			initTbl->entries[i].saved = hookMMIORead(gRig->mmio.mem, initTbl->entries[i].reg);

		// Native 0x43778: GDRST=0x02 clears RCU_MODE (0x14800), 0xce90, resetCtrl, and wipes both RCS0 & CCS0!
		const uint32_t peer = 1u - initEngine;
		gRig->mmio.write32(TGLRenderReset::peerResetCtrlReg(peer), 0, false);
		gRig->mmio.write32(TGLRenderReset::RegRcuMode, 0, false);
		gRig->mmio.write32(TGLRenderReset::RegRcuAsyncFlush, 0, false);

		gRig->mmio.write32(TGLRenderReset::RegCCSRcPsmiCtrl, 0, false);
		gRig->mmio.write32(TGLRenderReset::RegCCSHwsPga, 0, false);
		gRig->mmio.write32(0x1a0c0u, 0, false);
		gRig->mmio.write32(0x1a09cu, 0, false);
		gRig->mmio.write32(TGLRenderReset::RegCCSGfxMode, 0, false);
		gRig->mmio.write32(TGLRenderReset::RegCCSForceToNonPriv0, TGLRenderReset::CCSScratchGdrstDefault, false);

		gRig->mmio.write32(TGLRenderReset::RegRCSHwsPga, 0, false);
		gRig->mmio.write32(0x020c0u, 0, false);
		gRig->mmio.write32(TGLRenderReset::RegRCSGfxMode, 0, false);
		gRig->mmio.write32(TGLRenderReset::RegRCSForceToNonPriv0, TGLRenderReset::CCSScratchGdrstDefault, false);

		// Native 0x437fa..0x43840: restore initiating engine registers via wrapped getDefaultResetValue!
		void *owner = TGLRenderReset::readField<void *>(ring, TGLRenderReset::RingOffsets::Owner);
		for (uint64_t i = 0; i < initTbl->count; ++i) {
			uint32_t reg = initTbl->entries[i].reg;
			uint32_t val = initTbl->entries[i].saved;
			uint32_t def = TGLRenderReset::handleGetDefaultResetValue(owner, reg, &gRig->activeState, gRig->ops);
			if (def != 0)
				val = def;
			if (initTbl->entries[i].masked)
				val |= 0xffff0000u;
			hookMMIOWrite(gRig->mmio.mem, reg, val);
		}
		// Native 0x4385b: replay initiating engine
		hookProcessGPUReset(gRig->scheduler, initEngine, context);
	}
	return true;
}

TGLRenderReset::Ops makeOps(FakeRig &rig) {
	TGLRenderReset::Ops ops;
	ops.origReset = hookOrigReset;
	ops.mmioRead = hookMMIORead;
	ops.mmioWrite = hookMMIOWrite;
	ops.getDefaultResetValue = hookDefaultResetVal;
	ops.haltCS = hookHaltCS;
	ops.resumeCS = hookResumeCS;
	ops.processGPUReset = hookProcessGPUReset;
	ops.forceWake = hookForceWake;
	ops.getGPUAddress = hookGetGPUAddress;
	ops.pauseSpin = hookPauseSpin;
	ops.rcsResetTable = &rig.rcsTable;
	ops.ccsResetTable = &rig.ccsTable;
	rig.ops = ops;
	return ops;
}

}  // namespace
