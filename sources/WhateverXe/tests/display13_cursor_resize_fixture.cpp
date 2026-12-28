#include "kern_display13_fb_memory.hpp"
#include "kern_display13_dbuf.hpp"
#include "kern_display13_wm.hpp"
#include <cassert>
#include "kern_xelp_os.hpp"
const char *version="Darwin Kernel Version 25.6.0: test/RELEASE_X86_64";
static unsigned mode;
#include <map>
#include <string>
#include <vector>
#include <cstdio>
using IOLock=int;
static unsigned locks;
void IOLockLock(int*){assert(!locks);++locks;}
void IOLockUnlock(int*){assert(locks);--locks;}
static void *writerAccess;
struct OSObject {unsigned size;OSObject *getMetaClass(){return this;}unsigned getClassSize(){return this==writerAccess?0x68:size;}};
using IOService=OSObject;
struct Map {
 std::map<uint32_t,uint32_t> r;
 std::vector<uint32_t> mmio;
 uintptr_t getVirtualAddress(){return (uintptr_t)mmio.data();}
 unsigned getLength(){return 0x1000000;}
};
using IOMemoryMap=Map;
using mach_vm_address_t=uintptr_t;
using IORecursiveLock=int;
void IORecursiveLockLock(int *lock){assert(!*lock);++*lock;}
void IORecursiveLockUnlock(int *lock){assert(*lock);--*lock;}
bool adlnWriterMappingBound(){return true;}
struct Display13FBDBUFIO {
 Map *map;
 uint32_t read(uint32_t reg){return map->mmio.empty()?map->r.at(reg):map->mmio.at(reg/4);}
 bool readable(uint32_t reg){return reg<map->getLength();}
 void delayUs(unsigned){}
 void write(uint32_t reg,uint32_t value){
  // Model DBUF slice power acknowledgements.
  map->mmio.at(reg/4)=(value&~(1U<<30))|((value>>1)&(1U<<30));
 }
};
static unsigned selectedPipe;
namespace TGLFBBinding {
 enum class Status {Unavailable,Complete};
 struct Object {void *p;unsigned size;};
 struct Objects {Object controller,fb,path,plane,port;unsigned owner;bool logical;};
 struct Result {Status status;unsigned framebuffer,pipe,ddi,plane;};
 Result inspect(const Objects&,void*,unsigned){return {Status::Complete,selectedPipe,selectedPipe,selectedPipe,0};}
}
struct Pipe {IOService *memoryFramebuffer{};uint64_t watermarkClockHz{};Display13WM::Plan wm[2];
 struct {TGLFBBinding::Result binding;}powerPath;
 Display13WM::Latch wmLatch;bool destroyingPath{};
 bool wmProgramming{},wmCommitting{},wm0Only[2]{};unsigned wmPending{};
 uint32_t wmSurface[2]{};Display13WM::Program wmProgram[2];
};
struct Power {
 Display13Transcoder::Bindings transcoders;uint64_t wmGeometryScratch[64]{};
 void *access{};struct {uint64_t nativeHz(){return mode>=10?1305600000:800000000;}} clock;
 int *lock{};IOService *controller{};Map *map{};
 bool engineEnabled{},clockFaulted{},memoryFaulted{},watermarkFaulted{};
 struct {struct {bool faulted{};}state;}bridge;
 Display13DBUF::State dbuf;Display13WM::Latency latency;Pipe pipe[3];
}display13FBPower;
struct IORegistryEntry {
 std::map<std::string,std::vector<uint8_t>> records;
 static IORegistryEntry *getRegistryRoot(){static IORegistryEntry root;return &root;}
 void setProperty(const char *name,const void *p,unsigned size){records[name]=std::vector<uint8_t>((const uint8_t*)p,(const uint8_t*)p+size);}
 void *getProperty(const char *name){return records.count(name)?this:nullptr;}
};
unsigned display13FBExpectedOwner(void*){return 0;}
bool dsiLogicalSurface(void*){return true;}
void adlnFault(bool &f,unsigned,unsigned=0){f=true;}
struct XE {
 struct Profile {uint32_t identity=0xa7a08086;unsigned revision=4;bool fake=false;bool overridden()const{return fake;}}xeProfile;
 bool display13HDMIRetirementRetryReady{},display13NativeEmptyHDMIPutReady{};
 bool display13FBWatermarkHooksReady=true;void *adlnPlatform{};unsigned adlnOutputWiring=0;
 uintptr_t adlnAdjustPixelClock{},adlnWMWrite32{},adlnWMPrepareTrigger{},adlnWMArmUpdate{};
 bool dsiFirstWakeLatch{};
 uintptr_t orgDisplay13WMArmUpdate{};
 static void wrapDisplay13WMArmUpdate(IOService*);
 static void display13WMArmUpdate(IOService*);
 static bool adlnWMUpdateAssociated(IOService*,unsigned,OSObject*);
 static Display13WM::Latch adlnVerifyWMLatch(IOService*,uint64_t,uint64_t);
 static void adlnWMEnable(OSObject*,bool,bool);
 static bool dsiSharedWriterStopped(void*,unsigned){return false;}
 static void adlnWMSetup(OSObject*,OSObject*,bool);
}state,*callbackXE=&state;
static bool expectCursor=true;
uint64_t adjust(void*,void*,void*,bool cursor,void*){
 assert(cursor==expectCursor);
 return mode>=10?695310000:135255000;
}
template<class T>void put(void *p,unsigned off,T v){memcpy((uint8_t*)p+off,&v,sizeof(v));}

struct Display13FBClockIO{Map* m;};
unsigned display13ClockVariant(){return 0;}
namespace Display13Clock{auto read(Display13FBClockIO&,unsigned){return display13FBPower.clock;}}
unsigned long long elapsed=0;
void clock_get_uptime(uint64_t* t){*t=elapsed;}
void absolutetime_to_nanoseconds(uint64_t t,uint64_t* ns){*ns=t*1000;}
void IOSleep(unsigned ms){
 elapsed+=ms*1000;
 auto &r=display13FBPower.map->mmio;
 assert(locks);
 r[0x71040/4]++;
 if(mode!=2)r[0x70040/4]++;
}
bool display13FBAssociations(void*,unsigned,void*,unsigned,unsigned){return true;}
auto adlnInspectPathBinding(void*,void*,void*,unsigned){return TGLFBBinding::inspect({},nullptr,0);}
void adlnPublishMemory(const char*,unsigned,void*,unsigned,bool=false){}
bool display13TraceEnabled=false;
namespace Display13Color{unsigned observationRegister(unsigned,unsigned r){return r;}}
#define arrsize(a) (sizeof(a)/sizeof(a[0]))
bool dsiModeTarget(IOService*){return false;}
bool dsiPendingTarget(IOService*){return false;}
struct {OSObject *pipe;}dsiPendingBacking;
bool adlnObserveScanoutPixels(unsigned,uint64_t*){return false;}
void native(IOService* fb){
 auto &c=display13FBPower;
 assert(!locks);
 auto path=Display13FBMemory::singlePath<void*>(fb);
 assert(Display13FBMemory::field<uint32_t>(path,0x35f0)==(mode==11?0:2));
 put(path,0x35f0,0U);
 if(mode==3)c.map->mmio[0x700AC/4]=0;
 if(mode==4)c.map->mmio[0x70140/4]^=1U;
}
#define FunctionCast(a,b) reinterpret_cast<decltype(&a)>(b)

// PRODUCTION_SETUP
alignas(16) static uint8_t ctl[0x1c20],fb[0x4b90],path[0x3730],plane[0x1c8];
static int mutex;
void setup(Map &map,unsigned pipe,uint32_t oldControl,uint32_t width){
 memset(ctl,0,sizeof(ctl));memset(fb,0,sizeof(fb));memset(path,0,sizeof(path));memset(plane,0,sizeof(plane));
 ((OSObject*)ctl)->size=sizeof(ctl);((OSObject*)fb)->size=sizeof(fb);
 ((OSObject*)path)->size=sizeof(path);((OSObject*)plane)->size=sizeof(plane);
 selectedPipe=pipe;display13FBPower={};auto &c=display13FBPower;
 c.lock=&mutex;c.controller=(IOService*)ctl;c.map=&map;c.engineEnabled=true;c.dbuf.begun=true;
 c.pipe[pipe].memoryFramebuffer=(IOService*)fb;
 c.dbuf.pipe[pipe].cursor=pipe?Display13DBUF::Range{2048,2088}:Display13DBUF::Range{0,40};
 c.latency=Display13WM::decodeLatency(0x63503300,0x00909090,30);
 assert(c.latency.status==Display13WM::Status::Complete);
 put(plane,0x68,(IOService*)fb);put(plane,0x100,0x94001000U);
 put(fb,0x4278,width);put(path,0x13A,uint16_t(1125));
 map.r={{0x45404,0xFC0F},{0x45004,8},{0x70080+0x1000*pipe,oldControl}};
 state.adlnAdjustPixelClock=(uintptr_t)adjust;IORegistryEntry::getRegistryRoot()->records.clear();
}
static unsigned writes;
static void writer(void*,uint64_t reg,uint32_t v){
 const auto local=reg-4096*selectedPipe;
 assert(locks && ((local>=0x70140 && local<=0x70168) || (local>=0x70240 && local<=0x70268)));
 display13FBPower.map->mmio[reg/4]=v;++writes;
}
static void trigger(void *p,uint32_t reg,uint32_t value,uint32_t tag){
 const auto local=reg-4096*selectedPipe;
 assert(!locks && p==path && (local==0x70084 || local==0x7019C));
 const auto i=Display13FBMemory::field<uint32_t>(path,0x35f0);
 assert(i<2);
 put(p,0x32f0+12*i,reg);put(p,0x32f4+12*i,value);put(p,0x32f8+12*i,tag);put(p,0x35f0,i+1);
}
static void bindWriter(Map &map,int &guard){
  alignas(16) static uint8_t access[0x68]={},vt[0x138]={};
  display13FBPower.access=writerAccess=access;
  // The donor uses a vtable pointer at offset zero. The fixture models
  // getMetaClass independently of those bytes.
  put(access,0,(void*)vt);put(access,0x50,map.getVirtualAddress());put(access,0x60,map.getLength());
  put(vt,0x130,(uintptr_t)writer);
  state.adlnWMWrite32=(uintptr_t)writer;state.adlnWMPrepareTrigger=(uintptr_t)trigger;
  state.orgDisplay13WMArmUpdate=(uintptr_t)native;
  put(fb,0x4220,&guard);put(plane,0x70,(void*)path);
}
// c004fc1a updateCursorParams maps framebuffer widths 64/128/256 to
// 0x27/0x22/0x23. hwSetCursorState enables WM before reacquiring the
// framebuffer mutex for CURCNTR. Another display update can flush first.
static void resizeDuringFlip(){
 using W=Display13WM::Status;
 using D=Display13DBUF::Status;
 for(unsigned trial=0;trial<16;++trial){
  mode=10;
  Map map; setup(map,0,0x10000022,128);
  auto &c=display13FBPower;auto &a=c.pipe[0];auto &s=c.dbuf;auto &r=map.mmio;
  state.xeProfile={};state.display13HDMIRetirementRetryReady=true;
  state.display13NativeEmptyHDMIPutReady=true;
  r.resize(0x1000000/4);
  for(auto pair:map.r)r[pair.first/4]=pair.second;
  r[0x70008/4]=0xc0000000;r[0x70180/4]=0x94001000;r[0x70190/4]=0x7070b3f;
  r[0x7019c/4]=r[0x701ac/4]=0x48400000;
  r[0x70084/4]=r[0x700ac/4]=0x3c40000;
  r[0x60000/4]=0xbdf0b3f;r[0x6000c/4]=0x7710707;
  r[0x45270/4]=35;r[0x4438c/4]=0x1c000700;
  r[0x7027c/4]=0x03ff0028;r[0x7017c/4]=0x270000;
  r[0x45008/4]=r[0x44fe8/4]=0xc0000000;
  s={};Display13FBDBUFIO io{&map};
  assert(Display13DBUF::begin(io,s,0)==D::Complete);
  assert(Display13DBUF::preparePrimary(io,s,40,1023,0)==D::Complete);
  assert(Display13DBUF::finishPrimary(io,s,0)==D::Complete);
  int guard=0;bindWriter(map,guard);
  put(plane,0x100,0x94001000U);put(plane,0x10c,0x03ff0028U);put(plane,0x11c,r[0x70190/4]);
  alignas(16) uint8_t scaler[0x58]={};put(scaler,0,0x58U);put(path,0x32c0,(void*)scaler);
  put(path,0x13a,uint16_t(3039));put(path,0x170,0x22U);put(fb,0x4270,uint8_t(1));
  put(fb,0x4a00,1U);put(fb,0x4a08,(void*)path);
  put(ctl,0xdc0,0x3c00000U);put(fb,0x1f4,0x3c00000U);put(fb,0x1f8,0x3c40000U);put(fb,0x4ad0,1U);
  expectCursor=false;XE::adlnWMEnable((OSObject*)plane,false,false);
  expectCursor=true;XE::adlnWMEnable((OSObject*)plane,false,true);
  assert(!c.watermarkFaulted && a.wmPending==3);
  XE::display13WMArmUpdate((IOService*)fb);
  assert(!a.wmPending && !c.watermarkFaulted && a.wmLatch.status==W::Complete && a.watermarkClockHz==1305600000);
  // A new, smaller cursor has been planned. Its previous register and
  // surface are still live as a concurrent flip acquires the FB mutex.
  put(fb,0x4278,64U);put(path,0x170,0x27U);put(fb,0x4ad0,0U);
  XE::adlnWMEnable((OSObject*)plane,false,true);
  assert(!c.watermarkFaulted && a.wmPending==2 && a.wm[1].width==64 && !a.watermarkClockHz);
  trigger(path,0x7019c,0x49900000,0x13);
  r[0x7019c/4]=0x49900000;
  if(trial==2)state.xeProfile.revision=3;
  if(trial==3)state.xeProfile.fake=true;
  if(trial==4)state.display13HDMIRetirementRetryReady=false;
  if(trial==5)put(fb,0x4278,256U);
  if(trial==6)put(path,0x170,0x23U);
  if(trial==7)put(fb,0x4270,uint8_t(0));
  if(trial==8)r[0x70180/4]=0x94000000; // tiling mismatch
  if(trial==9)r[0x70080/4]=0x10000024; // unknown cursor encoding
  if(trial==10)r[0x70080/4]=UINT32_MAX;
  if(trial==11)state.xeProfile.identity=0x46a68086;
  if(trial==12)state.display13NativeEmptyHDMIPutReady=false;
  if(trial==13)r[0x70008/4]=0x80000000;
  if(trial==14)put(path,0x32f0,0x71084U); // other bank
  const auto before=r;const auto consumers=s.consumers,held=s.unretired,owned=s.owned;
  XE::display13WMArmUpdate((IOService*)fb);
  assert(!locks && !guard && a.wmPending==2 && !a.watermarkClockHz && !a.wmCommitting);
  assert(r==before && s.consumers==consumers && s.unretired==held && s.owned==owned);
  fprintf(stderr,"trial=%u fault=%u status=%u check=%u\n",trial,unsigned(c.watermarkFaulted),unsigned(a.wmLatch.status),unsigned(a.wmLatch.check));
  // An inactive timing generator has no frame to prove. Existing
  // adlnVerifyWMLatch returns Unavailable before the controls test.
  if(trial==13){
   assert(!c.watermarkFaulted && a.wmLatch.status==W::Unavailable && a.wmLatch.check==Display13WM::LatchCheck::None);
   continue;
  }
  if(trial>=2 && trial<=14){assert(c.watermarkFaulted);continue;}
  assert(!c.watermarkFaulted && a.wmLatch.status==W::Unavailable);
  assert(!Display13WM::clockConsumersReady(c.pipe,1,1305600000));
  // The donor writes the control and selected cursor buffer after the
  // first flush releases the mutex. The next native arm must still prove
  // the new live surfaces and a fresh frame, with no additional WM writes.
  mode=11;
  if(trial!=1)r[0x70080/4]=0x10000027;
  r[0x701ac/4]=0x49900000;r[0x70084/4]=r[0x700ac/4]=0x3c00000;
  if(trial==15)r[0x70140/4]^=1U;
  const auto writeCount=writes;
  XE::display13WMArmUpdate((IOService*)fb);
  assert(!guard && !locks && writes==writeCount);
  if(trial==1||trial==15){
   assert(c.watermarkFaulted && a.wmPending==2 && !a.watermarkClockHz);
   assert(a.wmLatch.status==(trial==1?W::Conflict:W::Readback));
  }else{
   assert(!c.watermarkFaulted && !a.wmPending && a.wmLatch.status==W::Complete && !s.faulted);
   assert(a.wmLatch.frameAfter!=a.wmLatch.frameBefore && a.watermarkClockHz==1305600000);
   assert(Display13WM::clockConsumersReady(c.pipe,1,1305600000));
   assert(Display13DBUF::bindOffPipe(io,s,1)==D::Complete);
   assert(Display13DBUF::preparePrimary(io,s,2088,2700,1)==D::Complete);
   r[0x7127c/4]=0x28c0028;
   assert(Display13DBUF::finishPrimary(io,s,1)==D::Complete && !s.faulted);
  }
 }
 mode=0;
 puts("Air14 eDP cursor transition, real WM flush and subsequent peer DBUF admission passed");
}

int main(){
 resizeDuringFlip();

 const unsigned widths[]={64,128,256},controls[]={0x10000027,0x10000022,0x10000023};
 for(unsigned p=0;p<3;++p)for(unsigned old=0;old<3;++old)for(unsigned next=0;next<3;++next){
  Map map;setup(map,p,controls[old],widths[next]);auto before=map.r;
  XE::adlnWMSetup((OSObject*)plane,(OSObject*)path,true);
  auto &c=display13FBPower;const auto &plan=c.pipe[p].wm[1];
  assert(!c.watermarkFaulted && plan.status==Display13WM::Status::Complete && plan.width==widths[next]);
  assert(map.r==before); // Preparation does not change CURCNTR to make the check pass.
  const auto expected=Display13WM::plan(widths[next],1126,135255000,40,c.latency,true,false,widths[next]);
  assert(plan.normal[0].encoded()==expected.normal[0].encoded());
  // After application the old size must still fail the strict match.
  assert(Display13WM::cursorMatches(controls[old],plan.width)==(old==next));
  assert(Display13WM::cursorMatches(controls[next],plan.width));
 }
 for(unsigned invalid:{0U,32U,512U}){
  Map map;setup(map,0,0x10000027,invalid);XE::adlnWMSetup((OSObject*)plane,(OSObject*)path,true);
  assert(display13FBPower.watermarkFaulted);
 }
 Map map;setup(map,0,0x10000027,256);display13FBPower.dbuf.pipe[0].cursor={0,0};
 XE::adlnWMSetup((OSObject*)plane,(OSObject*)path,true);assert(display13FBPower.watermarkFaulted);
 assert(!locks);
 puts("production cursor WM: 27 size transitions, post-apply mismatch and invalid input checks passed");
}
