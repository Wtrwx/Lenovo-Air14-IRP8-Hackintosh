#!/usr/bin/env python3
"""Run production display lifecycle entry points with modeled native objects."""
from pathlib import Path
from production_source import read_source
import re,subprocess,tempfile
root=Path(__file__).resolve().parents[1]
s=read_source(root/'WhateverXe/kern_xe.cpp')
functions='\n'.join(re.search(r'(?:static bool|uint32_t|void) (?:XE::)?'+name+r'\([^;{]*\{.*?\n\}',s,re.S)[0]
 for name in ['dsiCachePath','dsiLifecycleTarget','wrapDisplay13TCSetMode','wrapAlderLakeNDisableDisplay'])
cursor_io=s[s.index('struct Display13FBIRQIO {'):s.index('static bool adlnIRQOwner(')]
code=r'''
#include "kern_display13_fb_memory.hpp"
#include "kern_display13_cursor.hpp"
#include "kern_display13_tc_lightup.hpp"
#include <cassert>
#include <cstdio>
#include <vector>
struct OSObject {alignas(8) uint8_t bytes[0x4B90]{};unsigned size=sizeof(bytes);
 OSObject *getMetaClass(){return this;}unsigned getClassSize(){return size;}};
using IOService=OSObject;using IOLock=int;using IORecursiveLock=int;
bool hostStopOK=false,fixedHDMIPath=false,identityMatches=false;
unsigned depth=0,fbDepth=0,bindingCalls=0,retiringCalls=0,modeCalls=0,stopCalls=0,notifications=0,modeResult=0,hostStops=0;
uint32_t *frameCounter=nullptr;
void IOLockLock(IOLock*){assert(!depth);++depth;}void IOLockUnlock(IOLock*){assert(depth==1);--depth;}
void IORecursiveLockLock(IORecursiveLock*){assert(!depth && !fbDepth);++fbDepth;}
void IORecursiveLockUnlock(IORecursiveLock*){assert(!depth && fbDepth==1);--fbDepth;}
void adlnFault(bool &v,unsigned){assert(depth==1);v=true;}
void IOSleep(unsigned ms){assert(ms==1 && depth && fbDepth && frameCounter);++*frameCounter;}
struct IOMemoryMap {uintptr_t base;uintptr_t getVirtualAddress(){return base;}};
CURSOR_IO
struct {IOLock *lock=nullptr;IOService *controller=nullptr;IOMemoryMap *map=nullptr;bool memoryFaulted=false,clockFaulted=false;
 struct {struct {bool faulted=false;}state;}bridge;struct {unsigned updating=0;}dbuf;
 struct {IOService *memoryFramebuffer=nullptr;bool wmProgramming=false,wmCommitting=false;}pipe[3];
 Display13Transcoder::Bindings transcoders;}display13FBPower;
namespace TGLFBBinding {enum class Status{Unavailable,Complete};enum class RetirementPhase {Stopped,Disabling};
struct Readout{Status status{};unsigned pipe=0;};}
TGLFBBinding::Readout adlnInspectPathBinding(IOService*,OSObject*,void*,unsigned){++bindingCalls;return {};}
TGLFBBinding::Readout adlnInspectRetiringPathBinding(IOService*,OSObject*,void*,unsigned,TGLFBBinding::RetirementPhase phase) {
 assert(fbDepth && depth && phase==TGLFBBinding::RetirementPhase::Disabling);++retiringCalls;
 return {identityMatches ? TGLFBBinding::Status::Complete : TGLFBBinding::Status::Unavailable,1};
}
bool adlnWriterMappingBound(){return display13FBPower.map && display13FBPower.map->base;}
void adlnPublishMemory(const char*,unsigned,void*,size_t,bool=false){}
IOService *panel=nullptr;bool dsiModeTarget(IOService *fb){return fb && fb==panel;}
constexpr uint32_t kIOReturnNotReady=0xe00002d8;
#define FunctionCast(f,p) reinterpret_cast<decltype(&f)>(p)
uint32_t nativeMode(void*,void*,const void*){++modeCalls;return modeResult;}
void nativeStop(IOService*,IOService*,OSObject*,uint8_t){assert(!depth && !fbDepth);++stopCalls;}
void notify(void*,void*,uint32_t value){assert(value==1);++notifications;}
struct XE {
 struct Wiring{unsigned dsi=0;operator unsigned()const{return dsi;}}adlnOutputWiring;void *adlnPlatform=nullptr;
 uintptr_t orgDisplay13TCSetMode=reinterpret_cast<uintptr_t>(nativeMode),display13TCNotify=reinterpret_cast<uintptr_t>(notify);
 uintptr_t orgAlderLakeNDisableDisplay=reinterpret_cast<uintptr_t>(nativeStop);
 bool display13HDMIRetirementRetryReady=false;
 static bool canDeferDisplay13HDMIRetirement(IOService*,OSObject*,unsigned pipe){assert(depth&&fbDepth);return fixedHDMIPath&&pipe==1;}
 bool quiesceDSIPath(IOService*,IOService*,OSObject*){++hostStops;return hostStopOK;}
 static uint32_t wrapDisplay13TCSetMode(void*,void*,const void*);
 static void wrapAlderLakeNDisableDisplay(IOService*,IOService*,OSObject*,uint8_t);
}xe,*callbackXE=&xe;
FUNCTIONS
template<class T>void put(void *p,unsigned o,T v){memcpy(static_cast<uint8_t*>(p)+o,&v,sizeof(v));}
int main(){
 IOService controller,fb;OSObject path,other,port;IOLock lock;
 auto &c=display13FBPower;c.lock=&lock;c.controller=&controller;
 put(&fb,0x4A00,1U);put(&fb,0x4A08,&path);put(&path,0x3648,&port);
 const auto reject=[&](IOService *f,OSObject *p){
  const auto m=modeCalls,n=notifications,d=stopCalls,b=bindingCalls,h=hostStops;
  assert(XE::wrapDisplay13TCSetMode(&controller,f,nullptr)==kIOReturnNotReady);
  assert(modeCalls==m && notifications==n);
  c.memoryFaulted=false;XE::wrapAlderLakeNDisableDisplay(&controller,f,p,0);
  assert(c.memoryFaulted && stopCalls==d && bindingCalls==b && hostStops==h+1 && !depth);
 };
 xe.adlnOutputWiring.dsi=1;reject(&fb,&path); // actual pipe A / port A
 hostStopOK=true;c.memoryFaulted=false;XE::wrapAlderLakeNDisableDisplay(&controller,&fb,&path,0);
 assert(!c.memoryFaulted && stopCalls==0);hostStopOK=false;
 put(&path,0x3640,1U);put(&port,0x120,3U);
 panel=&fb;reject(&fb,&path);panel=nullptr; // retained identity survives corrupted path
 put(&path,0x3640,3U);reject(&fb,&path);
 put(&path,0x3640,1U);put(&port,0x120,0U);reject(&fb,&path);
 put(&port,0x120,3U);port.size=0x100;reject(&fb,&path);port.size=sizeof(port.bytes);
 put(&path,0x3648,static_cast<OSObject*>(nullptr));reject(&fb,&path);put(&path,0x3648,&port);
 path.size=0x100;reject(&fb,&path);path.size=sizeof(path.bytes);
 put(&fb,0x4A00,0U);reject(&fb,nullptr);put(&fb,0x4A00,2U);reject(&fb,&path);
 put(&fb,0x4A00,1U);fb.size=0x100;reject(&fb,&path);fb.size=sizeof(fb.bytes);reject(nullptr,nullptr);
 // An otherwise external FB with a mismatched supplied stop path is ambiguous.
 c.memoryFaulted=false;const auto stops=stopCalls;
 XE::wrapAlderLakeNDisableDisplay(&controller,&fb,&other,1);assert(c.memoryFaulted && stops==stopCalls);
 // Qualified external path keeps native mode return/notification behavior.
 c.memoryFaulted=false;auto m=modeCalls,n=notifications,d=stopCalls;
 assert(!XE::wrapDisplay13TCSetMode(&controller,&fb,nullptr));assert(modeCalls==m+1 && notifications==n);
 modeResult=7;assert(XE::wrapDisplay13TCSetMode(&controller,&fb,nullptr)==7);assert(notifications==n+1);
 XE::wrapAlderLakeNDisableDisplay(&controller,&fb,&path,0);assert(stopCalls==d+1 && !c.memoryFaulted);
 // With DSI disabled no additional native-object interpretation is introduced.
 xe.adlnOutputWiring.dsi=0;panel=&fb;modeResult=0;
 assert(!XE::wrapDisplay13TCSetMode(nullptr,nullptr,nullptr));
 XE::wrapAlderLakeNDisableDisplay(nullptr,nullptr,nullptr,0);assert(stopCalls==d+2 && !c.memoryFaulted);

 // Native gives the framebuffer a logical surface before disabling the
 // path. A strict-binding refusal may still stop its exact published cursor.
 IORecursiveLock fbLock;std::vector<uint32_t> registers(0x72300/4);
 IOMemoryMap map{reinterpret_cast<uintptr_t>(registers.data())};
 c.map=&map;c.pipe[1].memoryFramebuffer=&fb;
 registers[0x45404/4]=0xFC0F;registers[0x71008/4]=0xC0000000;
 registers[0x70080/4]=registers[0x71080/4]=0x10000027;
 frameCounter=&registers[0x71040/4];
 put(&fb,0x4220,&fbLock);put(&fb,0x4340,uintptr_t(0x4567000));put(&path,0x3644,2U);
 put(&path,0x170,0x10000027U);put(&fb,0x4270,uint8_t(1));
 xe.display13HDMIRetirementRetryReady=true;
 XE::wrapAlderLakeNDisableDisplay(&controller,&fb,&path,0);
 assert(!retiringCalls && registers[0x71080/4]==0x10000027 && stopCalls==d+3);
 fixedHDMIPath=true;
 XE::wrapAlderLakeNDisableDisplay(&controller,&fb,&path,0);
 assert(retiringCalls==1 && registers[0x71080/4]==0x10000027 && stopCalls==d+4);
 identityMatches=true;
 XE::wrapAlderLakeNDisableDisplay(&controller,&fb,&path,0);
 assert(retiringCalls==2 && !registers[0x71080/4] && registers[0x70080/4]==0x10000027 && *frameCounter==1 && stopCalls==d+5);
 assert(!Display13FBMemory::field<uint32_t>(&path,0x170) && !Display13FBMemory::field<uint8_t>(&fb,0x4270));
 puts("PASS DSI dispatch and native HDMI cursor stop before donor disable");
}
'''.replace('FUNCTIONS',functions).replace('CURSOR_IO',cursor_io)
with tempfile.TemporaryDirectory(prefix='dsi-lifecycle-') as directory:
 p=Path(directory);(p/'test.cpp').write_text(code)
 subprocess.run(['clang++','-std=c++17','-O1','-fsanitize=address,undefined','-I'+str(root/'WhateverXe'),str(p/'test.cpp'),'-o',str(p/'test')],check=True)
 subprocess.run([str(p/'test')],check=True)
