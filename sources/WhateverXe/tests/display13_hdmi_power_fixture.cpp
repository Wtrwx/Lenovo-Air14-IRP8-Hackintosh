#include "kern_display13_power_bridge.hpp"
#include "kern_display13_output_wiring.hpp"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <vector>

using namespace Display13Power;
struct Registers {
    std::map<uint32_t,uint32_t> values{{Driver,0xFC0F},{DDI,3},{AUX,0},{Fuses,UINT32_MAX-1}};
    unsigned writes{};
};
struct Display13FBPowerIO {
    Registers *registers;
    bool readable(uint32_t reg){return registers->values.count(reg)!=0;}
    uint32_t read(uint32_t reg){return registers->values.at(reg);}
    void write(uint32_t reg,uint32_t value){
        assert(reg==DDI);
        ++registers->writes;
        registers->values[reg]=(value&~21U)|((value&42U)>>1);
    }
    void delayUs(unsigned){}
};
using IOLock=int;
using IOWorkLoop=int;
struct IOService {};
void IOLockLock(IOLock *lock){assert(lock && !*lock);++*lock;}
void IOLockUnlock(IOLock *lock){assert(*lock==1);--*lock;}
bool IOSimpleLockLockDisableInterrupt(void*){assert(false);return false;}
void IOSimpleLockUnlockEnableInterrupt(void*,bool){assert(false);}
void *current_thread(){return nullptr;}

namespace Display13FBMemory {
template<class T> T field(const void *object,unsigned offset) {
    T value;memcpy(&value,static_cast<const uint8_t *>(object)+offset,sizeof(value));return value;
}
}
namespace TGLFBBinding {
struct PublishedPath {};
struct Map {bool valid;unsigned known,mask[7];};
template<class... T> Map powerPipes(T...){assert(false);return {};}
}
struct Display13FBIRQIO {uintptr_t base;};
namespace Display13FBIRQ {
enum class Status {Unavailable,Complete};
struct PowerReleaseScope {
    bool held{};unsigned parked{};struct {unsigned reg,value,pipe;}stop{};
};
template<class... T> unsigned affectedPipes(unsigned released,T...){assert(!released);return 0;}
template<class... T> Status beginPowerRelease(T...){assert(false);return Status::Unavailable;}
template<class... T> Status endPowerRelease(T...){assert(false);return Status::Unavailable;}
template<class... T> bool quiescentPipes(T...){assert(false);return false;}
}
static struct IRQContext {
    bool quiescing{};void *lock{};uintptr_t base{},softwareThread{};
    unsigned blockedPipes{},handlers{},softwareHandlers{};
    struct {unsigned display{},total{};}scopes;
    struct {bool faulted{};}state;
} display13FBIRQ;
bool adlnIRQOwner(IOService*){return false;}
void adlnIRQCache(IOService*,Display13FBIRQIO&){assert(false);}
struct Display13FBDBUFIO {Registers *registers;};
namespace Display13DBUF {
enum class Status {Complete};
template<class T> Status captureCredits(Display13FBDBUFIO&,T&){assert(false);return Status::Complete;}
}
namespace Display13FBTopology {bool multiOutputWiring(const Display13OutputWiring &w){return w.selected()==3;}}
namespace Display13WM {template<class T> unsigned busyPipes(const T&,bool){return 0;}}
static uint32_t status{};
static unsigned receipts{},powerFaults{};
struct IORegistryEntry {
    static IORegistryEntry *getRegistryRoot(){static IORegistryEntry root;return &root;}
    void setProperty(const char *name,const void *data,size_t size) {
        if(strcmp(name,"WEXDisplay13HDMIEmptyDDIPut")==0) {
            auto value=static_cast<const uint64_t *>(data);
            assert(size==3*sizeof(uint64_t) && value[0]==1 && value[2]==1);
            ++receipts;
        }
    }
};
struct PowerContext {
    NativeBridge bridge;
    void *power{},*controller{};
    IOLock *lock{};IOWorkLoop *workLoop{};Registers *map{};
    bool memoryFaulted{},clockFaulted{},watermarkFaulted{},engineEnabled{};
    uint64_t powerContext[24]{};
    struct {bool begun{},faulted{},updating{};}dbuf;
    struct {TGLFBBinding::PublishedPath powerPath;IOService *memoryFramebuffer{};}pipe[3];
};
static PowerContext *sample;
#define display13FBPower (*sample)
static bool display13TraceEnabled=false;
void adlnFault(bool &flag,unsigned){flag=true;++powerFaults;}
void display13FBPowerRecord(uint64_t (&record)[32],unsigned op,unsigned domain,const Result &result){
    record[1]=1;record[2]=op;record[3]=domain;
    record[4]=status=static_cast<uint32_t>(result.status);
}
void adlnPublishPowerRecord(const char*,uint64_t (&)[32]){}

struct XE {
    Display13OutputWiring adlnOutputWiring;
    bool display13NativeEmptyHDMIPutReady=true;
    uintptr_t adlnWorkLoopInGate{},adlnWorkLoopOnThread{},adlnWorkLoopTryClose{},adlnWorkLoopOpen{};
    static XE *callbackXE;
    static bool adlnPowerReference(void*,uint32_t,uint32_t);
    static void wrapAlderLakeNPowerPutDDI(void*,uint32_t);
    static void wrapAlderLakeNEngineEnable(void*){assert(false);}
    static void wrapAlderLakeNEngineDisable(void*){assert(false);}
};
XE *XE::callbackXE;
// PRODUCTION_WRAPPERS

template<class T> void put(void *object,unsigned offset,T value) {
    memcpy(static_cast<uint8_t *>(object)+offset,&value,sizeof(value));
}
struct Fixture {
    Registers mmio;PowerContext power;XE xe;
    alignas(8) uint8_t native[0x80]{},controller[0x1c20]{};
    IOLock lock{};
    Display13FBPowerIO io{&mmio};
    Fixture(){
        sample=&power;XE::callbackXE=&xe;
        status=UINT32_MAX;receipts=powerFaults=0;
        power.map=&mmio;power.lock=&lock;power.controller=controller;power.power=native;
        xe.adlnOutputWiring.valid=true;xe.adlnOutputWiring.panel=1;
        xe.adlnOutputWiring.hdmi=2;xe.adlnOutputWiring.ddc[1]=2;
        put(controller,0xc8,static_cast<void *>(native));
        put(controller,0xc40,static_cast<void *>(&mmio));
        assert(power.bridge.begin(io,0,3).status==Status::Complete);
        assert(power.bridge.adoptBootPath(1,0,0).status==Status::Complete);
        assert(publishObject(power.bridge,native,sizeof(native),controller,sizeof(controller)));
    }
    void retireHDMI(){
        assert(power.bridge.getDDI(io,1).status==Status::Complete);
        assert(power.bridge.putDDI(io,1).status==Status::Complete);
        assert(publishObject(power.bridge,native,sizeof(native),controller,sizeof(controller)));
    }
    void putHDMI(){XE::wrapAlderLakeNPowerPutDDI(native,1);assert(lock==0);}
};

int main(int argc,char **argv) {
    if(argc==2) {
        std::ifstream file(argv[1],std::ios::binary);
        std::vector<uint8_t> image((std::istreambuf_iterator<char>(file)),{});
        assert(nativeEmptyDDIPutKnown(image.data(),image.size()));
        assert(!nativeEmptyDDIPutKnown(image.data(),0x5aabc));
        for(unsigned offset:{0x5aaa0U,0x5aaa6U,0x5aabaU+2,0x5aae3U}) {
            image[offset]^=1;
            assert(!nativeEmptyDDIPutKnown(image.data(),image.size()));
            image[offset]^=1;
        }
    }
    {
        Fixture f;
        // After genuine hardware release, repeat the donor's void DDI put
        // and prove that ownership, the panel and new HDMI acquisition work.
        for(unsigned cycle=0;cycle<5;++cycle) {
            f.retireHDMI();
            const auto before=f.mmio.values;const auto writes=f.mmio.writes;
            f.putHDMI();f.putHDMI();
            assert(status==unsigned(Status::Complete) && !powerFaults);
            assert(receipts==(cycle+1)*2 && !f.power.bridge.state.faulted);
            assert(f.mmio.values==before && f.mmio.writes==writes);
            assert(f.power.bridge.nativeDDIRefs(0)==1 && f.power.bridge.ddiHeld(f.io,0));
            assert(!f.power.bridge.nativeDDIRefs(1));
        }
        assert(f.power.bridge.getDDI(f.io,1).status==Status::Complete);
        assert(f.power.bridge.getDDI(f.io,1).status==Status::Complete);
        assert(publishObject(f.power.bridge,f.native,sizeof(f.native),f.controller,sizeof(f.controller)));
        const auto writes=f.mmio.writes;
        f.putHDMI();
        assert(status==unsigned(Status::Complete) && f.power.bridge.nativeDDIRefs(1)==1);
        assert(Display13FBMemory::field<uint32_t>(f.native,0x34)==1 && f.mmio.writes==writes && receipts==10);
    }
    for(unsigned mismatch=0;mismatch<6;++mismatch) {
        Fixture f;
        if(mismatch==0)f.xe.display13NativeEmptyHDMIPutReady=false;
        if(mismatch==1)put(f.native,0x34,1U);
        if(mismatch==2)f.power.bridge.ddiLease[1].owner=&f.power.bridge.state;
        if(mismatch==3)f.power.bridge.ddiLease[1].domains=ddiDomain(1);
        if(mismatch==4)f.power.bridge.state.refs[static_cast<unsigned>(Domain::DDIB)]=1;
        if(mismatch==5)f.power.bridge.state.owned=ddiDomain(1);
        auto before=f.mmio.writes;
        f.putHDMI();
        assert(status==unsigned(Status::Unbalanced) && f.power.bridge.state.faulted);
        assert(powerFaults==1 && !receipts && f.mmio.writes==before);
    }
    puts("PASS Display13 power: empty HDMI DDI put preserves the panel and permits re-acquisition; inconsistent ownership still faults");
}
