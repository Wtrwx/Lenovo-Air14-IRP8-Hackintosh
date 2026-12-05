#!/usr/bin/env python3
"""CPU-execute the exact RCS completion emitter; verify native notification ABI."""
from pathlib import Path
import hashlib, re, subprocess, sys, tempfile
repo = Path(__file__).resolve().parents[1]
source = (repo/'WhateverXe/kern_xe.cpp').read_text()
data = Path(sys.argv[1]).read_bytes()
assert hashlib.sha256(data).hexdigest() in {
 '890735a93a19d3ddda24ff31bda3075dbd145fb7b26c11769f33c4564a8027ac',
 'bd1a21f5e622aadabdab6441f6b5c38ed73fa3053c783fdf0fb7e4b309f273d0',
 '6c8ab6cce50b9529679ee4fdf5b1c37d091677d945076f41cb4b7f8196c51449'}
def arrays(name):
    body = re.search(r'const uint8_t '+name+r'\[\]\[10\] \{(.*?)\};', source, re.S).group(1)
    return [bytes(int(x.strip(), 0) for x in row.split(',')) for row in re.findall(r'\{([^}]+)\}', body)]
old, new = arrays('completionCacheFind'), arrays('completionCacheReplace')
for at, a, b in zip([0x84ea4, 0x84f95], old, new):
    assert data[at:at+10] == a
    expected = bytearray(a); expected[3] |= 2; expected[6] = (expected[6] & ~8) | 4; expected[9] |= 0x20
    assert b == expected
policy = source[source.index('const bool tahoeTrialScope='):source.index('const bool contextCacheRequested=')]
installer = source[source.index('bool completionCacheOK=!completionCacheRequested;'):source.index('const char *cpsRestore=')]
assert 'recoveryOK && completionCacheAdmitted && contextCacheOK' in source
first = arrays('flushReplace')[0]
code = r'''
#include "kern_xelp_os.hpp"
#include "kern_xelp_platform.hpp"
#include <sys/mman.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include <fstream>
#include <vector>
using mach_vm_address_t=uintptr_t;
static uint64_t scratch,guard=0xfeed12345678ULL;
static unsigned mode;
static std::vector<uint32_t> output,lengths;
extern "C" uint32_t gtt(void*) {return mode;}
extern "C" uint64_t address(void*) {return scratch;}
extern "C" void writebuf(void*,uint32_t*p,unsigned n) {assert(n<64);lengths.push_back(n);output.insert(output.end(),p,p+n);}
void jump(uint8_t*p,void*f){p[0]=0x48;p[1]=0xb8;memcpy(p+2,&f,8);p[10]=0xff;p[11]=0xe0;}
template<class T> void put(uint8_t*p,unsigned off,T v){memcpy(p+off,&v,sizeof(v));}
template<class T,size_t N> constexpr size_t arrsize(T (&)[N]){return N;}

struct KernelPatcher {
 enum class Error { NoError, Failed };
 struct LookupPatch { unsigned kext;const uint8_t *find,*replace;size_t bytes,count; };
 unsigned writes{},failure{};
 bool symbol{true};
 Error error{Error::NoError};
 template<class T>T solveSymbol(size_t index,const char *name,uintptr_t address,size_t) {
  assert(index==5 && strstr(name,"IGHardwareRingBufferMain18commitStampCommand"));
  return symbol ? address+0x84dc8 : 0;
 }
 void clearError(){error=Error::NoError;}
 Error getError()const{return error;}
 void applyLookupPatch(const LookupPatch *p,uint8_t *site,size_t span){
  assert(p->kext==9 && p->count==1 && span==p->bytes+1 && !memcmp(p->find,site,p->bytes));
  ++writes;
  if(failure){error=Error::Failed;if(failure==2)site[3]=p->replace[3];return;}
  memcpy(site,p->replace,p->bytes);
 }
};
struct IORegistryEntry {
 bool requested{},ready{};
 static IORegistryEntry *getRegistryRoot(){static IORegistryEntry state;return &state;}
 void setProperty(const char *name,bool value){
  if(!strcmp(name,"TGLCompletionConstAlternativeRequested"))requested=value;
  else {assert(!strcmp(name,"TGLCompletionConstAlternativeReady"));ready=value;}
 }
};
struct Options {
 bool flag{true},firmwareOff{true},mobile{true},tahoe{true},host{true},flush{true};
 uint32_t device{0xa7a08086},revision{4},effective{},disabledTrials{31};
};
static bool configured(uint8_t *memory,size_t size,KernelPatcher &patcher,const Options &options) {
 constexpr unsigned index=5,currentGraphics=9;
 const uintptr_t address=reinterpret_cast<uintptr_t>(memory);
 const bool adlnDetected=options.mobile,hostOK=options.host,flushOK=options.flush;
 const char *version=options.tahoe ? "Darwin Kernel Version 25.6.0: test/RELEASE_X86_64" :
                                   "Darwin Kernel Version 24.6.0: test/RELEASE_X86_64";
 const auto xeProfile=XELP::identify(options.device,options.revision,
     options.effective?options.effective:options.device);
 const auto tglTahoeDisabledTrials=options.disabledTrials;
 const auto checkKernelArgument=[&](const char *flag){
  if(!strcmp(flag,"-disablegfxfirmware"))return options.firmwareOff;
  assert(!strcmp(flag,"-wex-air14-rcs-stamp"));return options.flag;
 };
 // PRODUCTION
 return completionCacheAdmitted;
}
int main(int argc,char**argv){
 assert(argc==2);std::ifstream f(argv[1],std::ios::binary);
 std::vector<char>d((std::istreambuf_iterator<char>(f)),{});
 auto mem=(uint8_t*)mmap(nullptr,d.size(),7,MAP_ANON|MAP_PRIVATE,-1,0);assert(mem!=MAP_FAILED);memcpy(mem,d.data(),d.size());
 jump(mem+0x42364,(void*)gtt);jump(mem+0x8224,(void*)address);jump(mem+0x41e7a,(void*)writebuf);put(mem,0xc8200,&guard);
 uint8_t self[0x100]={},owner[0x1200]={},context[0x100]={},task[0x100]={};
 put(self,0x10,owner);put(self,0x20,context);put(context,0x58,task);put(self,0x28,uint64_t(0x123456780040ULL));
 const uint8_t first[]={FIRST},old[][10]={OLD},fixed[][10]={FIXED};
 memcpy(mem+0x84e5d,first,10);
 auto reset=[&](){memcpy(mem+0x84ea4,old[0],10);memcpy(mem+0x84f95,old[1],10);};
 auto &receipt=*IORegistryEntry::getRegistryRoot();
 for(unsigned scenario=0;scenario<16;++scenario) {
  reset();KernelPatcher patcher;Options options;auto size=d.size();
  switch(scenario){
   case 1: options.flag=false;break;
   case 2: options.device=0xa7a18086;break;
   case 3: options.revision=3;break;
   case 4: options.effective=0x9a498086;break;
   case 5: options.tahoe=false;break;
   case 6: options.firmwareOff=false;break;
   case 7: options.mobile=false;break;
   case 8: options.flush=false;break;
   case 9: options.host=false;break;
   case 10: size=0x84ea4;break;
   case 11: patcher.symbol=false;break;
   case 12: mem[0x84ea6]^=1;break;
   case 13: patcher.failure=1;break;
   case 14: patcher.failure=2;break;
   case 15: mem[0x84f97]^=1;break;
  }
  uint8_t notification[10];memcpy(notification,mem+0x84f95,10);
  assert(configured(mem,size,patcher,options)==(scenario!=14));
  const bool applied=scenario==0||scenario==15;
  assert(receipt.requested==(scenario==0||scenario>=8));
  assert(receipt.ready==applied);
  assert(patcher.writes==unsigned(applied||scenario==13||scenario==14));
  assert(!memcmp(mem+0x84f95,notification,sizeof(notification)));
  if(applied)assert(!memcmp(mem+0x84ea4,fixed[0],10));
  else if(scenario!=12 && scenario!=14)assert(!memcmp(mem+0x84ea4,old[0],10));
 }
 unsigned cases=0,packets=0;
 for(auto s:{0x40000010ULL,0x123400001010ULL,0x123456789abfULL,0xfffffffffffcULL})
 for(mode=0;mode<2;++mode)for(unsigned path=0;path<2;++path)for(unsigned notify=0;notify<2;++notify)
 for(uint32_t index:{0u,17u,63u})for(uint32_t stamp:{0u,0x1234abcdu,0xffffffffu}){
  scratch=s;owner[0x1190]=path?0x40:0;put(self,0x38,index);
  auto emit=[&](){
   output.clear();lengths.clear();((void(*)(void*,uint32_t,bool))(mem+0x84dc8))(self,stamp,notify);
  };
  reset();emit();const auto a=output,al=lengths;
  assert(a.size()==(path&&notify?22:12));
  assert(al[0]==6 && al[1]==6 && a[0]==0x7a000204 && (a[1]&(1u<<20)));
  assert(a[2]==(uint32_t(s)&~3u) && a[3]==uint32_t(s>>32));
  assert(a[8]==uint32_t(0x123456780040ULL+index*64) && a[9]==0x1234 && a[10]==stamp);
  for(const bool air14:{false,true}){
   reset();KernelPatcher patcher;Options options;
   if(!air14){
    options.mobile=false;options.flag=false;options.device=0x9a498086;options.revision=1;
    options.disabledTrials=30;
   }
   assert(configured(mem,d.size(),patcher,options) && receipt.requested && receipt.ready);
   emit();assert(lengths==al && output.size()==a.size());
   auto expected=a;
   for(unsigned off:{6u,16u})if(off<a.size() && (off==6 || !air14)){
    assert(a[off]==0x7a000004 && (a[off+1]&8));
    expected[off]|=1u<<9;expected[off+1]=(a[off+1]&~8u)|4u|(1u<<29);++packets;
   }
   assert(output==expected);
  }
  ++cases;
 }
 printf("%u actual donor cases / %u PCs PASS: all output lengths, GTT mode, addresses, stamps, notify and optional semaphore writes preserved\n",cases,packets);
 munmap(mem,d.size());
}
'''
fmt = lambda value: ','.join(str(v) for v in value)
code = code.replace('// PRODUCTION', policy + installer)
code = code.replace('FIRST',fmt(first)).replace('OLD',','.join('{'+fmt(v)+'}' for v in old)).replace('FIXED',','.join('{'+fmt(v)+'}' for v in new))
with tempfile.TemporaryDirectory(prefix='tgl-completion-cache-') as tmp:
    p=Path(tmp);(p/'test.cpp').write_text(code)
    subprocess.run(['clang++','-arch','x86_64','-std=c++14','-O2','-I'+str(repo/'WhateverXe'),str(p/'test.cpp'),'-o',str(p/'test')],check=True)
    subprocess.run([str(p/'test'),str(Path(sys.argv[1]).resolve())],check=True)
print('Exact donor guards and scoped admission PASS; GPU behavior remains unproven')
