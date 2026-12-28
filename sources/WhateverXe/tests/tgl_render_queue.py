"""Native host queue replay, pinned donor, actual CSB reset wrapper and tail repair.
Rig and native callback adapters derived from 91270/WhateverXe
3622118b314b60e86cadb08072491c46fc1ed6cf, tests/tgl_reset_accounting_native.py.
MMIO, physical GPU progress, Lilu, safety of locks and IRQ timing remain boundaries.
"""
import ctypes as C
import os
import hashlib
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
from native_macho import Image, address, get, put

ROOT = Path(__file__).resolve().parents[1]
DONOR = Path(sys.argv[1])
EXPECTED_SHA = "6c8ab6cce50b9529679ee4fdf5b1c37d091677d945076f41cb4b7f8196c51449"
donor_bytes = DONOR.read_bytes()
assert hashlib.sha256(donor_bytes).hexdigest() == EXPECTED_SHA

signal.alarm(120)

P, U, B, Q = C.c_void_p, C.c_uint32, C.c_bool, C.c_uint64
guard = C.c_uint64(0x1122334455667788)

def addr_get(addr, offset, kind="Q"):
    if kind == "Q":
        return C.c_uint64.from_address(addr + offset).value
    if kind == "I":
        return C.c_uint32.from_address(addr + offset).value
    if kind == "B":
        return C.c_uint8.from_address(addr + offset).value
    raise ValueError(kind)

def addr_put(addr, offset, value, kind="Q"):
    if kind == "Q":
        C.c_uint64.from_address(addr + offset).value = value & 0xffffffffffffffff
    elif kind == "I":
        C.c_uint32.from_address(addr + offset).value = value & 0xffffffff
    elif kind == "B":
        C.c_uint8.from_address(addr + offset).value = value & 0xff
    else:
        raise ValueError(kind)

def os_add_atomic16(delta, ptr):
    cell = C.c_int16.from_address(ptr)
    old = cell.value
    cell.value = C.c_int16(old + delta).value
    return old

def os_add_atomic64(delta, ptr):
    cell = C.c_int64.from_address(ptr)
    old = cell.value
    cell.value = C.c_int64(old + delta).value
    return old

def os_cas64(old_val, new_val, ptr):
    cell = C.c_uint64.from_address(ptr)
    if cell.value == (old_val & 0xffffffffffffffff):
        cell.value = new_val & 0xffffffffffffffff
        return True
    return False

def safe_memset(dst, val, n):
    assert 0 <= n <= 0x10000
    C.memset(dst, val, n)
    return dst

events = []
stamp_log = []
clock_ns = [1000000]

def get_uptime():
    clock_ns[0] += 1000
    return clock_ns[0]

def write_dword(ring, word):
    mapped = addr_get(ring, 0x80)
    cpu = addr_get(mapped, 0x38)
    tail = addr_get(ring, 0x64, "I")
    C.memmove(cpu + tail, C.byref(U(word)), 4)
    addr_put(ring, 0x64, tail + 4, "I")
    addr_put(ring, 0x88, addr_get(ring, 0x88, "I") - 4, "I")

def submit_exec_cb(s, reason):
    events.append(("submitExecList", reason, addr_get(s, 0x50, "I")))
    addr_put(s, 0x1c3c, 0, "B")

def emit_cb(r, stamp, flag):
    stamp_log.append(stamp)
    tail = addr_get(r, 0x64, "I")
    mapped = addr_get(r, 0x80)
    cpu = addr_get(mapped, 0x38)
    C.memmove(cpu + tail, C.byref(U(stamp)), 4)
    addr_put(r, 0x64, tail + 4, "I")
    addr_put(r, 0x88, addr_get(r, 0x88, "I") - 4, "I")

im = Image(DONOR)
im.link(bindings={
    "___stack_chk_guard": C.addressof(guard),
    "_OSAddAtomic16": im.callback(C.c_int16, (C.c_int16, P), os_add_atomic16),
    "_OSAddAtomic64": im.callback(C.c_int64, (C.c_int64, P), os_add_atomic64),
    "_OSCompareAndSwap64": im.callback(B, (Q, Q, P), os_cas64),
    "_memset": im.callback(P, (P, C.c_int, C.c_size_t), safe_memset),
    "_mach_absolute_time": im.callback(Q, (), get_uptime),
    "_snprintf": im.callback(C.c_int, (P, C.c_size_t, P), lambda *_: 0),
    "_panic": im.callback(None, (C.c_char_p,), lambda msg: (os.write(2,msg),os._exit(98))),
    "__ZN16IOSimpleReporter14incrementValueEyx": im.callback(None, (P, Q, C.c_int64), lambda *_: None),
})
put(im.mem, im.symbols["_graphicsTracePointEnable"], 0, "I")


source=(ROOT/'WhateverXe/kern_xe.cpp').read_text()
def part(a,b):
    start=source.index(a)
    return source[start:source.index(b,start)]
shim=(ROOT/'tests/tgl_render_queue_fixture.inc').read_text()
shim=shim.replace('// TAIL',part('TGLRecovery::EndReset tglReplayEndReset','// Only the native replay'))
shim=shim.replace('// TARGETS',part('TGLRenderQueue::Targets tglQueueTargets','uintptr_t tglHangWakeOriginal'))
shim=shim.replace('// POLICY',part('tglQueueTargets={};','patcher.clearError();'))
shim=shim.replace('// WRAPPER',part('void XE::wrapTGLCSBReset(', 'void XE::wrapTGLCSBProcess('))
mutations={
    'duplicate_stamp':('t.publish(p.context,tail);','t.publish(p.context,tail);t.emit(p.ring,field<uint32_t>(p.item,0x18),&tail);'),
    'duplicate_reference':('t.finish(p.context);','++field<int16_t>(p.context,0x62);t.finish(p.context);'),
    'double_release':('else if (!(flags&Skip))','else'),
    'ignore_other_bank':('field<void *>(st,other+8))','false)'),
    'lose_final_tail':('t.finish(p.context);','tglReplayEndReset(p.context);')
}
with tempfile.TemporaryDirectory() as tmp:
    folder=Path(tmp)
    h=(ROOT/'WhateverXe/kern_tgl_render_queue.hpp').read_text()
    if len(sys.argv)>2:
        old,new=mutations[sys.argv[2]]
        assert h.count(old)==1
        if sys.argv[2]=='lose_final_tail':
            shim=shim.replace('tglReplayUpdateTail,tglFinishRenderReplay','tglReplayUpdateTail,tglReplayEndReset')
        else:
            h=h.replace(old,new)
    (folder/'kern_tgl_render_queue.hpp').write_text(h)
    (folder/'shim.cpp').write_text(shim)
    dylib=folder/'test.dylib'
    subprocess.run(['clang++','-std=c++17','-O2','-shared','-fPIC','-I',str(ROOT/'WhateverXe'),
                    str(folder/'shim.cpp'),'-o',str(dylib)],check=True)
    lib=C.CDLL(str(dylib))
resolve_type=C.CFUNCTYPE(Q,C.c_char_p)
bad_symbol=set()
@resolve_type
def resolve(name):
    return 0 if name.decode() in bad_symbol else im.base+im.symbols.get(name.decode(),0)
lib.configure.argtypes=(P,Q,resolve_type,U)
lib.configure.restype=B
lib.run.argtypes=(P,)
lib.run.restype=B
def configure(omit=0, length=len(donor_bytes)):
    return bool(lib.configure(im.base,length,resolve,omit))

assert configure()
for missing in range(1,17):
    assert not configure(missing),missing
assert not configure(length=0xa02cf)
for offset in (0x7c8ec,0x4322e,0x43280,0x3a53a,0x3a65a):
    bad_symbol.update(k for k,v in im.symbols.items() if v==offset)
    assert not configure(),hex(offset)
    bad_symbol.clear()
for start,end in ((0x3a3af,0x3a4cf),(0x3a4db,0x3a52b),(0x4322e,0x4327c),(0x43280,0x432e7),
                  (0x3a53a,0x3a556),(0x3a695,0x3a6b8),(0x3ca44,0x3ca5f),(0x3d2c6,0x3d2d2),
                  (0x3ba2b,0x3ba3d),(0x3ba58,0x3ba9e),(0x38d28,0x38d37),(0x7c8ec,0x7c900),(0xa0290,0xa02d0)):
    for off in range(start,end):
        im.mem[off]^=1
        assert not configure(),hex(off)
        im.mem[off]^=1
# The existing endReset call and CSB12 index change before admission.
old_branch=im.mem[0x3a4d6:0x3a4db]
put(im.mem,0x3a3a5,11,'I')
im.mem[0x3a4d7:0x3a4db]=bytes(4)
assert configure()
im.mem[0x3a4d6:0x3a4db]=old_branch
print('PASS physical, host, symbol, feature, CSB12, endReset and relocated donor guards')

cb_begin = im.callback(None, (P,), lambda c: events.append(("beginReset", c)))
def register_tail(c, value):
    ptr=addr_get(addr_get(c,0x98),0x38)
    addr_put(ptr,0x101c,value,"I")
def end_reset(c):
    events.append(("endReset",c))
    register_tail(c,0)
def publish(c,t):
    events.append(("updateRingTail",c,t))
    register_tail(c,t)
cb_end = im.callback(None, (P,), end_reset)
cb_tail = im.callback(None, (P, U), publish)
cb_irq = im.callback(None, (P, U), lambda s, idx: events.append(("enableStampIRQ", idx)))
cb_submit = im.callback(None, (P, U), submit_exec_cb)
cb_emit = im.callback(None, (P, U, U), emit_cb)

im.override("__ZN17IGHardwareContext10beginResetEv", cb_begin)
im.override("__ZN17IGHardwareContext8endResetEv", cb_end)
im.override("__ZN17IGHardwareContext14updateRingTailEj", cb_tail)
im.override("__ZN12IGScheduler56notifyE10IGHwCsType", im.callback(None, (P, U), lambda *_: None))
im.override("__ZN12IGScheduler518notifyAsyncEnginesEi", im.callback(None, (P, U), lambda *_: None))
im.override("__ZN12IGScheduler515updateIdleStateE10IGHwCsTypej",
            im.callback(None, (P, U, U), lambda s, e, st: events.append(("updateIdleState", e, st))))
im.override("__ZN26IGHardwareCommandStreamer520enableStampInterruptEi", cb_irq)
im.override("__ZN26IGHardwareCommandStreamer514submitExecListEj", cb_submit)
im.override("__ZN18IGHwCsStatsTracker32updateWithContextUtilizationDataEP17IGHardwareContext",
            im.callback(None, (P, P), lambda *_: None))
im.override("__ZN20IGHardwareRingBuffer10writeDWordEj", im.callback(None, (P, U), write_dword))

fn_push = im.function("__ZN12IGScheduler54pushEP17IGHardwareContextjjbb", B, P, P, U, U, B, B)
fn_dequeue = im.function("__ZN26IGHardwareCommandStreamer515dequeueExecListEj", None, P, U)
fn_process_reset = im.function("__ZN26IGHardwareCommandStreamer515processGPUResetEv", None, P)
fn_idle_to_active = im.function("__ZN26IGHardwareCommandStreamer522csbProcessIdleToActiveEPK28SGfxContextStatusBufferEntry", None, P, P)
fn_active_to_idle = im.function("__ZN26IGHardwareCommandStreamer522csbProcessActiveToIdleEPK28SGfxContextStatusBufferEntry", None, P, P)
fn_preempted = im.function("__ZN26IGHardwareCommandStreamer519csbProcessPreemptedEPK28SGfxContextStatusBufferEntry", None, P, P)
fn_is_idle = im.function("__ZNK12IGScheduler513isContextIdleEPK17IGHardwareContext", B, P, P)

class Rig:
    def __init__(self, render=False, engine=2):
        self.render = render
        self.engine = engine
        self.owner = C.create_string_buffer(0x2000)
        self.scheduler = C.create_string_buffer(0xd00)
        self.streamer = C.create_string_buffer(0x1c80)
        self.svt = C.create_string_buffer(0x200)
        self.desc = C.create_string_buffer(0x80)
        self.mmio = C.create_string_buffer(0x1000)
        self.hwsp = C.create_string_buffer(0x200)
        self.stats = C.create_string_buffer(0x100)
        self.task = C.create_string_buffer(0x300)
        self.stamp_map = C.create_string_buffer(0x100)
        self.stamps = C.create_string_buffer(64 * 64)
        self.em = C.create_string_buffer(0x100)
        self.em_vt = C.create_string_buffer(0x200)
        self.owner_status = C.create_string_buffer(0x100)
        self.keep = []
        put(self.owner, 0x1190, (5 << 23), "I")
        put(self.owner, 0x1240, address(self.mmio))
        put(self.owner, 0x1250, address(self.scheduler))
        put(self.owner, 0x1300, 1 << engine)
        put(self.owner, 0x380, address(self.em))
        put(self.owner, 0x388, address(self.owner_status))
        put(self.owner, 0x150, address(self.task))
        put(self.task, 0x288, address(self.stamp_map))
        put(self.stamp_map, 0x38, address(self.stamps))
        put(self.em, 0, address(self.em_vt))
        put(self.em, 0x10, address(self.owner))
        put(self.em_vt, 0x190, im.callback(B, (P, P), lambda *_: True))
        put(self.scheduler, 0x10, address(self.owner))
        put(self.scheduler, 0xca0 + 8 * engine, address(self.streamer))
        if render:
            for g in range(4):
                put(self.scheduler, 0x5c8 + g * 0x180, 4 - g, "I")
                put(self.scheduler, 0x5cc + g * 0x180, 4 - g, "I")
        put(self.streamer, 0, address(self.svt))
        put(self.streamer, 0x10, address(self.owner))
        put(self.streamer, 0x20, address(self.scheduler))
        put(self.streamer, 0x28, address(self.desc))
        put(self.streamer, 0x68, address(self.hwsp))
        put(self.streamer, 0x70, address(self.stats))
        put(self.streamer, 0x1c18, address(self.em))
        put(self.streamer, 0x1c20, 1, "B")
        put(self.streamer, 0x1c3c, 1, "B")
        put(self.desc, 0, engine, "B")
        put(self.desc, 0x25, 0x200, "I")
        cls = "32IGHardwareRenderCommandStreamer5" if render else "26IGHardwareCommandStreamer5"
        put(self.svt, 0x118, im.ptr(f"__ZN{cls}14evalWorkQueuesEPjjPKb"))
        put(self.svt, 0x120, im.ptr("__ZN26IGHardwareCommandStreamer520prepareForQueuesEvalEv"))
        put(self.svt, 0x128, im.ptr("__ZNK26IGHardwareCommandStreamer519isPreemptionAllowedEv"))
        put(self.svt, 0x130, im.callback(None, (P,), lambda *_: None))
        put(self.svt, 0x140, im.callback(None, (P,), lambda *_: None))

    def make_context(self, idx, ctx_id, priority=0):
        qbuf = C.create_string_buffer(0x4080)
        ctx = C.create_string_buffer(0x200)
        cvt = C.create_string_buffer(0x100)
        ch = C.create_string_buffer(0x200)
        ring = C.create_string_buffer(0x200)
        rvt = C.create_string_buffer(0x200)
        mapped = C.create_string_buffer(0x100)
        cpu = C.create_string_buffer(4096)
        put(self.scheduler, 0xaa0 + 8 * idx, address(qbuf))
        put(self.streamer, 0x280 + 4 * idx, 1, "I")
        put(self.streamer, 0x240, get(self.streamer, 0x240, "Q") | (1 << idx), "Q")
        if self.render:
            pb = address(self.scheduler) + 0x480 + priority * 0x180
            addr_put(pb, 0, addr_get(pb, 0, "Q") | (1 << idx), "Q")
            addr_put(pb, 0x40 + 4 * idx, 1, "I")
        eq_cb = im.callback(B, (P, P), lambda a, b: a == b)
        put(cvt, 0x40, eq_cb)
        put(ctx, 0, address(cvt))
        put(ctx, 0xb8, address(ch))
        put(ctx, 0x6c, self.engine, "B")
        put(ctx, 0x78, priority, "B")
        put(ctx, 0x7c, ctx_id, "I")
        put(ch, 0x18, address(self.owner))
        image=C.create_string_buffer(8192)
        mapping=C.create_string_buffer(64)
        put(mapping,0x38,address(image))
        put(ctx,0x98,address(mapping))
        self.keep.extend([mapping,image])
        put(ch, 0x130, address(ring))
        put(ch, 0x20, idx, "I")
        put(ring, 0, address(rvt))
        put(ring, 0x10, address(self.owner))
        put(ring, 0x18, address(image))
        put(ring, 0x20, address(ctx))
        put(ring, 0x38, idx, "I")
        put(ring, 0x40, self.engine, "B")
        put(ring, 0x80, address(mapped))
        put(mapped, 0x38, address(cpu))
        put(ring, 0x8c, 4096, "I")
        put(ring, 0x90, 4095, "I")
        put(ring, 0x88, 4088, "I")
        put(rvt, 0x140, cb_emit)
        put(rvt, 0x148, im.ptr("__ZN24IGHardwareRingBufferMain13getStampSpaceEv"))
        put(rvt, 0x150, im.base + 0x8507c)
        self.keep.extend([qbuf, ctx, cvt, ch, ring, rvt, mapped, cpu, eq_cb])
        return dict(idx=idx, ctx_id=ctx_id, ctx=ctx, ch=ch, ring=ring, queue=qbuf)

    def push(self, c, stamp, first=True):
        put(c["ring"], 0x44, stamp, "I")
        assert fn_push(address(self.scheduler), address(c["ctx"]), 0, 0, first, False)

    def dequeue(self):
        fn_dequeue(address(self.streamer), 0)

    def i2a(self):
        fn_idle_to_active(address(self.streamer), address(C.create_string_buffer(8)))

    def a2i(self, ctx_id):
        e = C.create_string_buffer(8)
        put(e, 0, 0x10, "I")
        put(e, 4, ctx_id << 5, "I")
        fn_active_to_idle(address(self.streamer), address(e))

    def preempt_complete(self, ctx_id):
        e = C.create_string_buffer(8)
        put(e, 0, 0x10, "I")
        put(e, 4, ctx_id << 5, "I")
        fn_preempted(address(self.streamer), address(e))

    def counts(self, c):
        return dict(
            q60=C.c_int16.from_address(address(c["ctx"]) + 0x60).value,
            q62=C.c_int16.from_address(address(c["ctx"]) + 0x62).value,
            q64=C.c_int16.from_address(address(c["ctx"]) + 0x64).value,
            retired=get(c["queue"], 0x4000, "Q"),
            evaluated=get(c["queue"], 0x4040, "Q"),
            pushed=get(c["queue"], 0x4048, "Q"),
            idle=bool(fn_is_idle(address(self.scheduler), address(c["ctx"]))),
        )

def ready(before=1,after=2,start=0,index=10,engine=0):
    rig=Rig(engine==0,engine)
    c=rig.make_context(index,332)
    for off in (0x4000,0x4040,0x4048):
        put(c['queue'],off,start)
    for i in range(before): rig.push(c,0x85f2+i)
    rig.dequeue()
    rig.i2a()
    for i in range(after): rig.push(c,0x85f2+before+i)
    events.clear()
    stamp_log.clear()
    return rig,c

for patched in (False,True):
    r,c=ready()
    if patched: assert lib.run(address(r.streamer))
    else: fn_process_reset(address(r.streamer))
    print('patched',patched,'stamps',list(map(hex,stamp_log)),'state',r.counts(c))
    assert stamp_log==([0x85f2,0x85f3,0x85f4] if patched else [0x85f2,0x85f2,0x85f3,0x85f4])
    assert r.counts(c)['q62']==(1 if patched else 2)

cases=0
for prefix,pending in ((1,0),(1,2),(2,0),(3,1),(4,3)):
    for start in (0,1,509,510,511):
        for index in (0,1,10,23):
            r,c=ready(prefix,pending,start,index)
            initial=r.counts(c)
            assert initial['retired']==start and initial['evaluated']==(start+prefix)%512
            if index==1: put(r.streamer,0xc0,1<<index)
            for attempt in range(2):
                events.clear()
                stamp_log.clear()
                bank=get(r.streamer,0x50)
                assert lib.run(address(r.streamer))
                expected=list(range(0x85f2+prefix-1,0x85f2+prefix+pending))
                assert stamp_log==expected,(stamp_log,expected)
                assert r.counts(c)==initial, (r.counts(c),initial)
                assert get(r.streamer,0x1c04)==11 and get(r.hwsp,0xbc)==11
                assert events[-1]==('submitExecList',128,1-bank)
                assert [e[0] for e in events]==['beginReset','updateRingTail','endReset','updateRingTail']+([] if index==1 else ['enableStampIRQ'])+['submitExecList']
                assert events[1][2]==8 and events[3][2]==(1+pending)*8
                assert addr_get(get(c['ring'],0x18,'Q'),0x101c,'I')==(1+pending)*8
                r.i2a()
            r.a2i(332)
            if pending:
                r.dequeue()
                r.i2a()
                r.a2i(332)
            end=r.counts(c)
            assert end['retired']==end['evaluated']==end['pushed']==(start+prefix+pending)%512
            assert end['q60']==end['q62']==end['q64']==0 and end['idle'],end
            assert ('updateIdleState',0,8) in events
            cases+=1
print('PASS',cases,'double-reset lifecycles, wrap, coalesced stamps, repaired image, IRQ and native final retirement')

for start in (0,510,511):
    r,c=ready(after=0,start=start)
    r.push(c,0x85f3,first=False)
    r.push(c,0x85f4,first=False)
    for attempt in range(2):
        stamp_log.clear()
        assert lib.run(address(r.streamer))
        assert stamp_log==[0x85f2]
        assert all(get(c['queue'],((start+i)%512)*32+28)==9 for i in (1,2))
        assert r.counts(c)['q60']==0 and r.counts(c)['q62']==1
        r.i2a()
    r.a2i(332)
    r.dequeue()
    end=r.counts(c)
    assert end['q60']==end['q62']==end['q64']==0 and end['idle']
    assert end['evaluated']==end['pushed']
print('PASS one release per skipped non-stamp across two resets')

def snapshot(r,c):
    return [bytes(b) for b in (r.streamer,r.scheduler,r.owner,r.hwsp,r.mmio,c['queue'],c['ctx'],c['ch'],c['ring'])]
negative=[
 ('streamer',0x50,2,'I'),('streamer',0x1c3c,0,'B'),('streamer',0x40,0,'Q'),
 ('streamer',0x48,1,'Q'),('streamer',0x30,1,'Q'),('streamer',0x38,1,'Q'),
 ('streamer',0x1540,1,'Q'),('streamer',0x1550,1,'Q'),('desc',0,1,'B'),
 ('owner',0x1250,0,'Q'),('scheduler',0x10,1,'Q'),('scheduler',0xca0,0,'Q'),
 ('scheduler',0xaf0,0,'Q'),('ctx',0x6c,2,'B'),('ctx',0x62,0,'h'),('ctx',0x62,2,'h'),
 ('ctx',0x60,1,'h'),('ctx',0x64,1,'h'),('ch',0x18,0,'Q'),('ch',0x20,24,'I'),
 ('ring',0x40,1,'B'),('ring',0x10,0,'Q'),('ring',0x38,23,'I'),('ring',0x20,0,'Q'),
 ('queue',0x4000,512,'Q'),('queue',0x4000,1,'Q'),('queue',0x4040,0,'Q'),
 ('queue',0x4048,512,'Q'),('queue',0x10,2,'Q'),('queue',0x20,1,'Q'),
 ('queue',0x1c,1,'I'),('queue',0x3c,11,'I'),('queue',0x3c,0x13,'I')]
for target,off,value,fmt in negative:
    r,c=ready()
    put(c[target] if target in c else getattr(r,target),off,value,fmt)
    before=snapshot(r,c)
    assert not lib.run(address(r.streamer)),(target,off,value)
    assert not events and not stamp_log and before==snapshot(r,c)
print('PASS',len(negative),'declines delegated once without a partial reset')
if len(sys.argv)==2:
    for name in mutations:
        r=subprocess.run([sys.executable,'-B',__file__,str(DONOR),name],capture_output=True,text=True)
        assert r.returncode==1 and 'AssertionError' in r.stderr and 'assert h.count' not in r.stderr,(name,r.stderr)
        print('DETECTED',name)
