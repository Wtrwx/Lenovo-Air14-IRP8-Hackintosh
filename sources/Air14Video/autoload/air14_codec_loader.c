#include <dlfcn.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <unistd.h>

static volatile int g_loaded = 0;
static volatile int g_hooked = 0;

static const char *const kSkippedProcs[] = {
    "WindowServer",
    "loginwindow",
    "launchd",
    "amfid",
    "syspolicyd",
    "kernelmanagerd",
    "mds",
    "mds_stores",
    "MTLCompilerService",
    "SCNMtlCompilerService",
    "talagent",
    "coreservicesd",
    "notifyd",
    "securityd",
    "trustd",
    "Finder",
    "Dock",
    "SystemUIServer",
    "ControlCenter",
    "NotificationCenter",
    "iconservicesagent",
    "iconservicesd",
    "mediaanalysisd",
    "Spotlight",
};

static bool has_bootarg(const char *arg) {
    char bootargs[1024];
    memset(bootargs, 0, sizeof(bootargs));
    size_t len = sizeof(bootargs) - 1;
    if (sysctlbyname("kern.bootargs", bootargs, &len, NULL, 0) != 0) return false;
    return strstr(bootargs, arg) != NULL;
}

static bool env_is_one(const char *name) {
    const char *v = getenv(name);
    return v && v[0] == '1' && v[1] == '\0';
}

static bool is_globally_disabled(void) {
    if (env_is_one("AIR14_CODEC_DISABLE")) return true;
    if (access("/Library/GPUBundles/Air14Codec.disabled", F_OK) == 0) return true;
    if (has_bootarg("-air14codecoff")) return true;

    const char *prog = getprogname();
    if (prog) {
        size_t count = sizeof(kSkippedProcs) / sizeof(kSkippedProcs[0]);
        for (size_t i = 0; i < count; i++) {
            if (strcmp(prog, kSkippedProcs[i]) == 0) return true;
        }
    }
    return false;
}

static bool av1_disabled(void) {
    return env_is_one("AIR14_AV1_DISABLE") ||
           access("/Library/GPUBundles/Air14AV1.disabled", F_OK) == 0 ||
           has_bootarg("-air14av1off");
}

static bool vpx_disabled(void) {
    return env_is_one("XEVPX_DISABLE") ||
           access("/Library/GPUBundles/XeVPx.disabled", F_OK) == 0 ||
           has_bootarg("-xevpxoff");
}

static void air14_codec_loader_init(void);

static void load_sibling(const char *dir, int dir_len, const char *rel) {
    char path[PATH_MAX];
    int n = snprintf(path, sizeof(path), "%.*s/%s", dir_len, dir, rel);
    if (n > 0 && (size_t)n < sizeof(path)) {
        (void)dlopen(path, RTLD_LAZY | RTLD_LOCAL);
    }
}

static void try_load_bundles(void) {
    if (__sync_val_compare_and_swap(&g_loaded, 0, 1) != 0) return;

    if (!dlsym(RTLD_DEFAULT, "VTRegisterVideoDecoderWithInfo")) {
        __sync_lock_test_and_set(&g_loaded, 0);
        return;
    }

    Dl_info info;
    if (dladdr((const void *)&air14_codec_loader_init, &info) != 0 && info.dli_fname) {
        const char *slash = strrchr(info.dli_fname, '/');
        if (slash) {
            int dir_len = (int)(slash - info.dli_fname);
            if (!av1_disabled()) {
                load_sibling(info.dli_fname, dir_len, "../../../Air14AV1.bundle/Contents/MacOS/Air14AV1");
            }
            if (!vpx_disabled()) {
                load_sibling(info.dli_fname, dir_len, "../../../XeVPx.bundle/Contents/MacOS/XeVPx");
            }
        }
    }
}

static void on_image_added(const struct mach_header *mh, intptr_t slide) {
    (void)slide;
    if (g_loaded) return;
    Dl_info info;
    if (mh && dladdr((const void *)mh, &info) != 0 && info.dli_fname) {
        if (strstr(info.dli_fname, "VideoToolbox") != NULL) {
            try_load_bundles();
        }
    }
}

__attribute__((constructor))
static void air14_codec_loader_init(void) {
    if (is_globally_disabled()) return;
    try_load_bundles();
    if (!g_loaded && __sync_val_compare_and_swap(&g_hooked, 0, 1) == 0) {
        _dyld_register_func_for_add_image(on_image_added);
    }
}
