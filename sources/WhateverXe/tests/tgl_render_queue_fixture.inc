#include <cassert>
#include <cstdint>
#include <cstring>
#include "kern_tgl_render_queue.hpp"
#include "kern_tgl_csb.hpp"
#include "kern_xelp_os.hpp"
#include "kern_xelp_platform.hpp"

using mach_vm_address_t=uintptr_t;
using TGLRecovery::field;
#define SYSLOG(...) ((void)0)
struct KernelPatcher {
    uintptr_t (*resolve)(const char *);
    template<typename T> T solveSymbol(size_t i,const char *s,uintptr_t,size_t) {
        assert(i==5);
        return resolve(s);
    }
    void clearError() {}
};
// TAIL
// TARGETS

struct IORegistryEntry {
    static IORegistryEntry *getRegistryRoot() { static IORegistryEntry e; return &e; }
    void setProperty(const char *s,bool b) {
        assert(!strcmp(s,"TGLRenderQueueReplayReady"));
        assert(b==tglQueueTargets.valid());
    }
};

extern "C" bool configure(uintptr_t address,size_t size,uintptr_t (*resolve)(const char *),int omit) {
    KernelPatcher patcher{resolve};
    constexpr unsigned index=5;
    const bool tglAcceleratorReady=omit!=1,hostOK=omit!=2,recoveryRequested=omit!=3,recoveryOK=omit!=4;
    const bool renderTimeoutReady=omit!=5,replayTailReady=omit!=6,air14StampCacheRequested=omit!=7;
    const bool completionCacheOK=omit!=8,adlnDetected=omit!=9;
    const uint32_t device=omit==10 ? 0x9A498086 : 0xA7A08086;
    const auto xeProfile=XELP::identify(device,omit==11 ? 3:4,omit==12 ? 0x9A498086:device);
    const char *version=omit==13 ? "Darwin Kernel Version 24.6.0: fixture/RELEASE_X86_64" :
                                    "Darwin Kernel Version 25.7.0: fixture/RELEASE_X86_64";
    const auto checkKernelArgument=[&](const char *s) {
        assert(!strcmp(s,"-wex-air14-rcs-queue"));
        return omit!=14;
    };
    tglReplayEndReset=omit==15 ? nullptr:reinterpret_cast<TGLRecovery::EndReset>(resolve("__ZN17IGHardwareContext8endResetEv"));
    tglReplayUpdateTail=omit==16 ? nullptr:reinterpret_cast<TGLRecovery::UpdateTail>(resolve("__ZN17IGHardwareContext14updateRingTailEj"));
    // POLICY
    return queueReady;
}

struct TGLCSBIO {
    uint8_t *streamer,*bar;
    unsigned pointerReg;
    TGLCSBIO(void *s,int):streamer(static_cast<uint8_t *>(s)),bar(field<uint8_t *>(field<void *>(s,0x10),0x1240)) {
        memcpy(&pointerReg,static_cast<uint8_t *>(field<void *>(s,0x28))+0x25,4);
        assert(pointerReg==0x200);
    }
    void writeTail(uint32_t n) {field<uint32_t>(field<void *>(streamer,0x68),0xBC)=n;}
};
static unsigned inits,delegations;
static void tglCSBInitialize(void *) {++inits;}
static void fallback(void *) {++delegations;}
struct XE {
    static void wrapTGLCSBReset(void *);
    void (*orgTGLCSBReset)(void *)=fallback;
} obj,*callbackXE=&obj;
#define FunctionCast(f,p) (p)
// WRAPPER
extern "C" bool run(void *s) {
    inits=delegations=0;
    XE::wrapTGLCSBReset(s);
    assert(inits==1 && delegations<=1);
    return !delegations;
}
