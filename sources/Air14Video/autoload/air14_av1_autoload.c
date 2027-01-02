#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <unistd.h>

extern bool air14_avp_register_videotoolbox_decoder(uint64_t requested_id);

static volatile int g_registered = 0;
static volatile int g_hooked = 0;

static bool is_disabled(void) {
    const char *env1 = getenv("AIR14_AV1_DISABLE");
    if (env1 && env1[0] == '1' && env1[1] == '\0') return true;
    const char *env2 = getenv("AIR14_CODEC_DISABLE");
    if (env2 && env2[0] == '1' && env2[1] == '\0') return true;
    if (access("/Library/GPUBundles/Air14AV1.disabled", F_OK) == 0) return true;
    if (access("/Library/GPUBundles/Air14Codec.disabled", F_OK) == 0) return true;

    char bootargs[1024];
    memset(bootargs, 0, sizeof(bootargs));
    size_t len = sizeof(bootargs) - 1;
    if (sysctlbyname("kern.bootargs", bootargs, &len, NULL, 0) == 0) {
        if (strstr(bootargs, "-air14av1off") != NULL) return true;
        if (strstr(bootargs, "-air14codecoff") != NULL) return true;
    }
    return false;
}

static void try_register(void) {
    if (__sync_val_compare_and_swap(&g_registered, 0, 1) != 0) return;
    if (!dlsym(RTLD_DEFAULT, "VTRegisterVideoDecoderWithInfo")) {
        __sync_lock_test_and_set(&g_registered, 0);
        return;
    }
    if (!air14_avp_register_videotoolbox_decoder(0)) {
        __sync_lock_test_and_set(&g_registered, 0);
    }
}

static void on_image_added(const struct mach_header *mh, intptr_t slide) {
    (void)mh;
    (void)slide;
    if (!g_registered) try_register();
}

__attribute__((constructor))
static void air14_av1_auto_init(void) {
    if (is_disabled()) return;
    try_register();
    if (!g_registered && __sync_val_compare_and_swap(&g_hooked, 0, 1) == 0) {
        _dyld_register_func_for_add_image(on_image_added);
    }
}
