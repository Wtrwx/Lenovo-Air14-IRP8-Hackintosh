#!/usr/bin/env python3
"""Exercise the EDID-to-SCDC handoff after the donor's base-only wake read."""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
source = (root / 'WhateverXe/kern_xe.cpp').read_text()
cache = re.search(r'struct Display13HDMICache \{.*?static Display13HDMICache display13HDMICache\[7\];',
                  source, re.S)[0]
names = ['readDisplay13HDMICaps', 'prepareDisplay13HDMISCDC',
         'wrapDisplay13HDMIOnline', 'wrapAlderLakeNPortDDC']
functions = []
for name in names:
    match = re.search(r'(?:bool|uint32_t) XE::' + name + r'\([^;{]*\{.*?\n\}', source, re.S)
    if match or name != 'readDisplay13HDMICaps':
        functions.append(match[0])

code = r'''
#include "kern_display13_fb_memory.hpp"
#include "kern_display13_hdmi_caps.hpp"
#include "kern_display13_hdmi_scdc.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

struct OSObject {
    alignas(8) uint8_t bytes[0x4B90] {};
    OSObject *getMetaClass() { return this; }
    unsigned getClassSize() { return sizeof(bytes); }
};
using IOService=OSObject;
using Display13FBMemory::field;
template<class T> void put(OSObject &object,unsigned offset,T value) {
    memcpy(object.bytes+offset,&value,sizeof(value));
}
struct IORegistryEntry {
    static IORegistryEntry *getRegistryRoot() { static IORegistryEntry root; return &root; }
    void setProperty(const char *,const void *,size_t) {}
};
struct IODetailedTimingInformationV2 {
    uint64_t pixelClock=583610000;
    uint16_t pixelEncoding=1,bitsPerColorComponent=2;
};
bool locked=false,*tglAUXLock=&locked;
void IOSimpleLockLock(bool *lock) { assert(!*lock); *lock=true; }
void IOSimpleLockUnlock(bool *lock) { assert(*lock); *lock=false; }
#define FunctionCast(f,p) reinterpret_cast<decltype(&f)>(p)
namespace Display13FBTopology {
    bool selected(unsigned,uint32_t *cfg,unsigned) { return cfg && cfg[0]==1; }
}
void cachePanelDepth(OSObject *,uint32_t,uint8_t *,uint32_t) {}
OSObject controller,fb,path,port;
struct XE {
    unsigned adlnPlatform=0,adlnOutputWiring=0;
    OSObject *adlnTopologyController=&controller;
    uintptr_t orgAlderLakeNPortDDC=0,orgDisplay13HDMIOnline=0,display13HDMII2CRequest=1;
    bool display13FBOutputHooksReady=true;
    bool display13HDMIPort(OSObject *p) { return p==&port; }
    static bool display13HDMISCDCOwned(void *c,void *f,void *p) {
        assert(!locked); return c==&controller && f==&fb && p==&path;
    }
    static bool display13HDMISCDCTransfer(void *,void *,void *,bool,uint8_t,uint8_t &);
    static bool readDisplay13HDMICaps(OSObject *,uint32_t,Display13HDMI::Caps &,uint64_t &);
    static bool prepareDisplay13HDMISCDC(void *,void *,void *,const void *);
    static uint32_t wrapDisplay13HDMIOnline(IOService *,OSObject *,uint8_t *,uint8_t *);
    static uint32_t wrapAlderLakeNPortDDC(OSObject *,uint32_t,uint8_t *,bool);
} xe,*callbackXE=&xe;

CACHE
FUNCTIONS

uint8_t base[128] {0,255,255,255,255,255,255,0};
uint8_t legacy[128] {2,3,12,0,0x67,3,12,0,0,0,0,68};
uint8_t forum[128] {2,3,12,0,0x67,0xd8,0x5d,0xc4,1,120,0x80,0};
uint8_t sink[256] {};
std::vector<unsigned> reads;
unsigned transfers=0,failBlock=0;
bool replaceSink=false;
void seal(uint8_t (&block)[128]) {
    block[127]=0;unsigned sum=0;
    for(auto byte:block)sum+=byte;
    block[127]=uint8_t(-sum);
}
void readBase() {
    uint8_t bytes[128];
    assert(!XE::wrapAlderLakeNPortDDC(&port,1,bytes,true));
}
uint32_t nativeDDC(OSObject *p,uint32_t block,uint8_t *data,bool) {
    assert(!locked && p==&port && block>=1 && block<=3);
    reads.push_back(block);
    if(block==failBlock)return 1;
    memcpy(data,block==1 ? base : block==2 ? legacy : forum,128);
    if(block==3 && replaceSink) {
        replaceSink=false;
        base[20]^=1;seal(base);
        forum[10]=0;seal(forum);
        readBase();
    }
    return 0;
}
uint32_t nativeOnline(IOService *,OSObject *,uint8_t *online,uint8_t *) {
    readBase();
    uint8_t bytes[128];
    assert(!XE::wrapAlderLakeNPortDDC(&port,2,bytes,false));
    *online=1;return 0;
}
bool XE::display13HDMISCDCTransfer(void *c,void *f,void *p,bool read,uint8_t reg,uint8_t &value) {
    assert(display13HDMISCDCOwned(c,f,p));
    ++transfers;
    if(read)value=sink[reg];
    else sink[reg]=value;
    return true;
}

int main() {
    uint32_t cfg[] {1,2,2,0};
    put(port,0x548,&cfg[0]);put(path,0x3648,&port);put(fb,0x1D0,&controller);
    put(fb,0x4368,uint64_t(300000000));
    xe.orgAlderLakeNPortDDC=reinterpret_cast<uintptr_t>(&nativeDDC);
    xe.orgDisplay13HDMIOnline=reinterpret_cast<uintptr_t>(&nativeOnline);
    base[126]=2;seal(base);seal(legacy);seal(forum);sink[1]=1;
    uint8_t online=0,changed=0;
    assert(!XE::wrapDisplay13HDMIOnline(&fb,&path,&online,&changed) && online);
    assert((reads==std::vector<unsigned>{1,2,3}));
    assert(field<uint64_t>(&fb,0x4368)==600000000);

    // The fixed donor's prepareToEnterWake reads block 1 at 0x25f7d before
    // the modeset at 0x2655b. It need not run getOnlineInfo again.
    IODetailedTimingInformationV2 timing;
    const auto lightUp=[&] { return XE::prepareDisplay13HDMISCDC(&controller,&fb,&path,&timing); };
    constexpr uint32_t control=0x90001800;
    put(path,0x12C,control);
    reads.clear();readBase();
    assert(lightUp());
    assert((reads==std::vector<unsigned>{1,2,3}));
    assert(sink[0x20]==3 && field<uint32_t>(&path,0x12C)==(control|0x11));
    reads.clear();assert(lightUp() && reads.empty());

    // A failed extension read cannot reuse pre-sleep capabilities. A later
    // confirmed base and extensions can retry the same modeset.
    readBase();failBlock=3;transfers=0;
    put(path,0x12C,control);
    assert(!lightUp() && !transfers && field<uint32_t>(&path,0x12C)==control);
    failBlock=0;readBase();assert(lightUp());

    // A new base while the old Forum read is in flight must discard it.
    readBase();replaceSink=true;transfers=0;put(path,0x12C,control);
    assert(!lightUp() && !transfers);
    assert(!lightUp() && !transfers);
    // The replacement's native nonscrambled mode is still admitted.
    timing.pixelClock=148500000;
    assert(lightUp() && !transfers && field<uint32_t>(&path,0x12C)==control);
    puts("PASS base-only HDMI wake restores advertised SCDC before modeset; cached, failed and replaced sink paths retained.");
}
'''

with tempfile.TemporaryDirectory(prefix='wex-hdmi-wake-') as directory:
    test = Path(directory) / 'test.cpp'
    test.write_text(code.replace('\nCACHE\n', '\n' + cache + '\n')
                    .replace('\nFUNCTIONS\n', '\n' + '\n'.join(functions) + '\n'))
    exe = test.with_suffix('')
    subprocess.run(['clang++', '-std=c++17', '-O1', '-g', '-fsanitize=address,undefined',
                    '-I', str(root / 'WhateverXe'), str(test), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
