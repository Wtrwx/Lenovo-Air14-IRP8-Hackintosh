#!/usr/bin/env python3
"""Host ASan/UBSan + semantic mutation test for coupled Gen12 render domain + RCU_MODE reset."""
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]

DRIVER = r'''
#include "tgl_render_reset_fixture.inc"

int main() {
	FakeRig rig;
	gRig = &rig;
	TGLRenderReset::SavedSnapshot scratch[TGLRenderReset::MaxSavedRegs] {};
	TGLRenderReset::Ops ops = makeOps(rig);
	TGLRenderReset::TraceRecord trace {};

	// 1. RCS hang (engine 0) -> GDRST clears RCU_MODE to 0; getDefaultResetValue callback restores RCU_MODE
	// BEFORE any CCS write; peer CCS halted, snapshotted, CSB drained, restored, replayed while CCS is enabled.
	uint32_t busy = 1;
	memcpy(rig.streamer1 + TGLRenderReset::StreamerOffsets::CsbInFlight, &busy, 4);
	rig.csbSpinsBeforeClear = 4;
	assert(TGLRenderReset::resetCoupled(rig.ring, reinterpret_cast<void *>(0x1234), ops, scratch, TGLRenderReset::MaxSavedRegs, &trace, &rig.activeState));
	assert(trace.outcome == TGLRenderReset::OutcomeCoupledOK);
	assert(trace.initiatingEngine == 0 && trace.peerEngine == 1);
	assert(trace.csbWaitSpins == 4 && !trace.csbTimedOut);
	assert(trace.ccsNonPrivRestored);
	assert(trace.rcuBefore == 1u && trace.rcuAfterGdrst == 0u && trace.rcuAfterRestore == 1u && trace.rcuRestoredInCallback);
	assert(rig.droppedCCSRegWrites == 0 && rig.ccsReplayWhileDisabled == 0);
	assert(rig.forceWakeDepth == 0 && rig.sawZeroForceWake);
	assert(rig.haltedEngines.size() == 1 && rig.haltedEngines[0] == 1);
	assert(rig.resumedEngines.empty());
	// Both initiating RCS (inside origReset) and peer CCS (after origReset) replayed once each!
	assert(rig.replayedEngines.size() == 2 && rig.replayedEngines[0] == 0 && rig.replayedEngines[1] == 1 && rig.replayContexts[1] == nullptr);
	assert((rig.mmio.read32(TGLRenderReset::RegRcuMode) & 1u) == 1u);
	assert((rig.mmio.read32(TGLRenderReset::RegRcuAsyncFlush) & 0x10001u) == 0x10001u);
	assert(rig.mmio.read32(TGLRenderReset::RegCCSRcPsmiCtrl) == 0x10801080u);
	assert(rig.mmio.read32(TGLRenderReset::RegCCSHwsPga) == 0x40008000u);
	assert(rig.mmio.read32(0x1a0c0u) == 0xffff0240u);
	assert(rig.mmio.read32(0x1a09cu) == 0xffff0010u);
	assert(rig.mmio.read32(TGLRenderReset::RegCCSGfxMode) == 0xffff0008u);
	assert(rig.mmio.read32(TGLRenderReset::RegCCSForceToNonPriv0) == TGLRenderReset::CCSScratchFallbackVal);

	// 2. CCS hang (engine 1) -> GDRST clears RCU_MODE to 0; getDefaultResetValue restores RCU_MODE BEFORE
	// native origReset writes _ccsResetRegisters and calls processGPUReset(CCS); peer RCS also restored + replayed.
	// Also verify getDefaultResetValue (0x0000e100) overrides corrupted non-zero RegRCSForceToNonPriv0 (0x0000e000).
	rig.resetRig(1);
	rig.mmio.write32(TGLRenderReset::RegRCSForceToNonPriv0, 0x0000e000u, false);
	ops = makeOps(rig);
	assert(TGLRenderReset::resetCoupled(rig.ring, reinterpret_cast<void *>(0x5678), ops, scratch, TGLRenderReset::MaxSavedRegs, &trace, &rig.activeState));
	assert(trace.outcome == TGLRenderReset::OutcomeCoupledOK);
	assert(trace.initiatingEngine == 1 && trace.peerEngine == 0);
	assert(trace.rcuBefore == 1u && trace.rcuAfterGdrst == 0u && trace.rcuAfterRestore == 1u && trace.rcuRestoredInCallback);
	assert(rig.droppedCCSRegWrites == 0 && rig.ccsReplayWhileDisabled == 0);
	assert(rig.forceWakeDepth == 0);
	assert(rig.haltedEngines.size() == 1 && rig.haltedEngines[0] == 0);
	assert(rig.replayedEngines.size() == 2 && rig.replayedEngines[0] == 1 && rig.replayedEngines[1] == 0);
	// Initiating CCS0 stayed alive & configured:
	assert((rig.mmio.read32(TGLRenderReset::RegRcuMode) & 1u) == 1u);
	assert(rig.mmio.read32(TGLRenderReset::RegCCSHwsPga) == 0x40008000u);
	assert(rig.mmio.read32(TGLRenderReset::RegCCSGfxMode) == 0xffff0008u);
	assert(rig.mmio.read32(TGLRenderReset::RegCCSForceToNonPriv0) == TGLRenderReset::CCSScratchFallbackVal);
	// Peer RCS0 restored cleanly:
	assert(rig.mmio.read32(TGLRenderReset::RegRCSHwsPga) == 0x40004000u);
	assert(rig.mmio.read32(0x020c0u) == 0xffff0120u);
	assert(rig.mmio.read32(TGLRenderReset::RegRCSGfxMode) == 0xffff0008u);
	assert(rig.mmio.read32(TGLRenderReset::RegRCSForceToNonPriv0) == 0x0000e100u);

	// 3. Defense-in-depth: CCS already wiped before snapshot (0x1a080=0, 0x1a29c=0, 0x1a4d0=0xe000).
	rig.resetRig(0);
	ops = makeOps(rig);
	rig.mmio.write32(TGLRenderReset::RegCCSHwsPga, 0, false);
	rig.mmio.write32(TGLRenderReset::RegCCSGfxMode, 0, false);
	rig.mmio.write32(TGLRenderReset::RegCCSForceToNonPriv0, TGLRenderReset::CCSScratchGdrstDefault, false);
	assert(TGLRenderReset::resetCoupled(rig.ring, nullptr, ops, scratch, TGLRenderReset::MaxSavedRegs, &trace, &rig.activeState));
	assert(rig.droppedCCSRegWrites == 0 && rig.ccsReplayWhileDisabled == 0);
	assert(rig.mmio.read32(TGLRenderReset::RegCCSHwsPga) == 0x40008000u);
	assert(rig.mmio.read32(TGLRenderReset::RegCCSGfxMode) == 0xffff0008u);
	assert(rig.mmio.read32(TGLRenderReset::RegCCSForceToNonPriv0) == TGLRenderReset::CCSScratchFallbackVal);

	// 4. Early abort: STOP_RING bit remains set -> resumeCS peer, no MMIO write, no peer processGPUReset.
	rig.resetRig(0);
	ops = makeOps(rig);
	rig.simulateEarlyAbort = true;
	assert(TGLRenderReset::resetCoupled(rig.ring, nullptr, ops, scratch, TGLRenderReset::MaxSavedRegs, &trace, &rig.activeState));
	assert(trace.outcome == TGLRenderReset::OutcomeAbortedEarlyResumed);
	assert(rig.haltedEngines.size() == 1 && rig.resumedEngines.size() == 1 && rig.resumedEngines[0] == 1);
	assert(rig.replayedEngines.empty() && rig.mmio.writeRegs.empty() && rig.forceWakeDepth == 0);

	// 5. origReset returns false -> resumeCS peer, propagate false, balanced forceWake.
	rig.resetRig(1);
	ops = makeOps(rig);
	rig.origReturnValue = false;
	assert(!TGLRenderReset::resetCoupled(rig.ring, nullptr, ops, scratch, TGLRenderReset::MaxSavedRegs, &trace, &rig.activeState));
	assert(trace.outcome == TGLRenderReset::OutcomeOrigFailedResumed);
	assert(rig.resumedEngines.size() == 1 && rig.resumedEngines[0] == 0);
	assert(rig.replayedEngines.empty() && rig.forceWakeDepth == 0);

	// 6. Bounded CSB wait timeout never deadlocks and still completes recovery.
	rig.resetRig(0);
	ops = makeOps(rig);
	memcpy(rig.streamer1 + TGLRenderReset::StreamerOffsets::CsbInFlight, &busy, 4);
	rig.keepCsbBusyForever = true;
	assert(TGLRenderReset::resetCoupled(rig.ring, nullptr, ops, scratch, TGLRenderReset::MaxSavedRegs, &trace, &rig.activeState));
	assert(trace.csbTimedOut && trace.csbWaitSpins == TGLRenderReset::MaxCsbWaitSpins);
	assert(rig.replayedEngines.size() == 2 && rig.forceWakeDepth == 0);

	// 7. Non-render domain (BCS) / disabled peer -> clean passthrough without coupled side effects.
	rig.resetRig(2);
	rig.writeVal<uint32_t>(rig.ring, TGLRenderReset::RingOffsets::GdrstMask, 0x4u);
	ops = makeOps(rig);
	assert(TGLRenderReset::resetCoupled(rig.ring, nullptr, ops, scratch, TGLRenderReset::MaxSavedRegs, &trace, &rig.activeState));
	assert(trace.outcome == TGLRenderReset::OutcomePassthrough);
	assert(rig.origCalls == 1 && rig.haltedEngines.empty() && rig.replayedEngines.empty() && rig.forceWakeDepth == 0);

	rig.resetRig(0);
	rig.writeVal<uint64_t>(rig.owner, TGLRenderReset::OwnerOffsets::EnabledMask, 0x1ull);
	ops = makeOps(rig);
	assert(TGLRenderReset::resetCoupled(rig.ring, nullptr, ops, scratch, TGLRenderReset::MaxSavedRegs, &trace, &rig.activeState));
	assert(trace.outcome == TGLRenderReset::OutcomePassthrough && rig.origCalls == 1);

	printf("PASS: tgl_render_reset ASan/UBSan functional suite (RCS+CCS+RCU_MODE)\n");
	return 0;
}
'''

def run_mutation(tmp_path, name, header, old_snippet, new_snippet):
    mutated_dir = tmp_path / name
    mutated_dir.mkdir()
    (mutated_dir / 'tgl_render_reset_fixture.inc').write_text(
        (ROOT / 'tests/tgl_render_reset_fixture.inc').read_text().replace(
            '"../WhateverXe/kern_tgl_render_reset.hpp"', '"kern_tgl_render_reset.hpp"'
        )
    )
    mutated_hdr = header.replace(old_snippet, new_snippet)
    assert mutated_hdr != header, f'Mutation {name} did not match header'
    (mutated_dir / 'kern_tgl_render_reset.hpp').write_text(mutated_hdr)
    mut_cpp = mutated_dir / 'driver.cpp'
    mut_cpp.write_text(DRIVER)
    mut_exe = mutated_dir / 'mut_test'
    subprocess.run([
        'clang++', '-std=c++17', '-O1', '-g',
        '-I' + str(mutated_dir),
        str(mut_cpp), '-o', str(mut_exe)
    ], check=True)
    rc = subprocess.run([str(mut_exe)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode
    assert rc != 0, f'Mutation {name} unexpectedly passed!'

def main():
    header = (ROOT / 'WhateverXe/kern_tgl_render_reset.hpp').read_text()
    with tempfile.TemporaryDirectory() as tmp:
        tmp_path = pathlib.Path(tmp)
        (tmp_path / 'tgl_render_reset_fixture.inc').write_text((ROOT / 'tests/tgl_render_reset_fixture.inc').read_text())
        driver_cpp = tmp_path / 'driver.cpp'
        driver_cpp.write_text(DRIVER)
        exe = tmp_path / 'test_render_reset'
        subprocess.run([
            'clang++', '-std=c++17', '-O1', '-g', '-fsanitize=address,undefined',
            '-fno-omit-frame-pointer',
            '-I' + str(ROOT / 'tests'),
            '-I' + str(ROOT / 'WhateverXe'),
            str(driver_cpp), '-o', str(exe)
        ], check=True)
        subprocess.run([str(exe)], check=True)

        run_mutation(tmp_path, 'mut_mask', header, 'val |= 0xffff0000u;', '/* mutated */')
        run_mutation(tmp_path, 'mut_rcu', header, 'writeReg(state.bar, RegRcuMode, rcuWrite);', '/* mutated */')
        print('PASS: semantic mutations caught (masking + RCU_MODE invariants enforced)')

if __name__ == '__main__':
    main()
