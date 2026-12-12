#include <mach/kmod.h>

extern "C" kern_return_t Air14Power_start(kmod_info_t *, void *);
extern "C" kern_return_t Air14Power_stop(kmod_info_t *, void *);

extern "C" {
KMOD_EXPLICIT_DECL(org.wtrwx.Air14Power, "0.2.1", Air14Power_start, Air14Power_stop)
__private_extern__ kmod_start_func_t *_realmain = Air14Power_start;
__private_extern__ kmod_stop_func_t *_antimain = Air14Power_stop;
__private_extern__ int _kext_apple_cc = __APPLE_CC__;
}
