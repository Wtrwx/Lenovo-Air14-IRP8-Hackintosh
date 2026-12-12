// Check or temporarily select the Air14 internal panel's 60 Hz mode.
#include <CoreGraphics/CoreGraphics.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static bool same_size(CGDisplayModeRef a, CGDisplayModeRef b) {
    return CGDisplayModeGetWidth(a) == CGDisplayModeGetWidth(b) &&
           CGDisplayModeGetHeight(a) == CGDisplayModeGetHeight(b) &&
           CGDisplayModeGetPixelWidth(a) == CGDisplayModeGetPixelWidth(b) &&
           CGDisplayModeGetPixelHeight(a) == CGDisplayModeGetPixelHeight(b);
}

static CGDisplayModeRef copy_60_hz_mode(CGDirectDisplayID display, CGDisplayModeRef current) {
    const void *key = kCGDisplayShowDuplicateLowResolutionModes;
    const void *value = kCFBooleanTrue;
    CFDictionaryRef options = CFDictionaryCreate(NULL, &key, &value, 1,
                                                &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    if (!options)
        return NULL;
    CFArrayRef modes = CGDisplayCopyAllDisplayModes(display, options);
    CFRelease(options);
    if (!modes)
        return NULL;
    CGDisplayModeRef selected = NULL;
    for (CFIndex index = 0; index < CFArrayGetCount(modes); ++index) {
        CGDisplayModeRef mode = (CGDisplayModeRef)CFArrayGetValueAtIndex(modes, index);
        if (same_size(mode, current) && CGDisplayModeIsUsableForDesktopGUI(mode) &&
            fabs(CGDisplayModeGetRefreshRate(mode) - 60.0) < 0.05) {
            selected = (CGDisplayModeRef)CFRetain(mode);
            break;
        }
    }
    CFRelease(modes);
    return selected;
}

static CGError set_temporary_mode(CGDirectDisplayID display, CGDisplayModeRef mode) {
    CGDisplayConfigRef configuration;
    CGError error = CGBeginDisplayConfiguration(&configuration);
    if (error != kCGErrorSuccess)
        return error;
    error = CGConfigureDisplayWithDisplayMode(configuration, display, mode, NULL);
    if (error != kCGErrorSuccess) {
        CGCancelDisplayConfiguration(configuration);
        return error;
    }
    return CGCompleteDisplayConfiguration(configuration, kCGConfigureForAppOnly);
}

static void print_external_modes(void) {
    CGDirectDisplayID displays[16];
    uint32_t count = 0;
    bool first = true;
    printf(",\"externalDisplays\":[");
    if (CGGetOnlineDisplayList(16, displays, &count) == kCGErrorSuccess) {
        for (uint32_t i = 0; i < count; ++i) {
            if (CGDisplayIsBuiltin(displays[i]))
                continue;
            CGDisplayModeRef mode = CGDisplayCopyDisplayMode(displays[i]);
            if (!mode)
                continue;
            printf("%s{\"id\":%u,\"desktopWidth\":%zu,\"desktopHeight\":%zu,"
                   "\"pixelWidth\":%zu,\"pixelHeight\":%zu,\"hz\":%.2f,\"asleep\":%s}",
                   first ? "" : ",", displays[i], CGDisplayModeGetWidth(mode), CGDisplayModeGetHeight(mode),
                   CGDisplayModeGetPixelWidth(mode), CGDisplayModeGetPixelHeight(mode),
                   CGDisplayModeGetRefreshRate(mode), CGDisplayIsAsleep(displays[i]) ? "true" : "false");
            first = false;
            CFRelease(mode);
        }
    }
    printf("]}");
}

int main(int argc, char **argv) {
    long seconds = 0;
    if (argc == 2) {
        char *end;
        seconds = strtol(argv[1], &end, 10);
        if (end == argv[1] || *end || seconds < 1 || seconds > 300)
            seconds = -1;
    }
    if (argc > 2 || seconds < 0) {
        fprintf(stderr, "Usage: %s [seconds to hold 60 Hz, 1-300]\n", argv[0]);
        return 2;
    }

    CGDirectDisplayID displays[16];
    uint32_t count;
    if (CGGetOnlineDisplayList(16, displays, &count) != kCGErrorSuccess) {
        fputs("Unable to query online displays.\n", stderr);
        return 1;
    }
    CGDirectDisplayID display = kCGNullDirectDisplay;
    for (uint32_t i = 0; i < count; ++i) {
        if (CGDisplayIsBuiltin(displays[i]) && !CGDisplayIsAsleep(displays[i]) && !CGDisplayIsInMirrorSet(displays[i]) &&
            CGDisplayVendorNumber(displays[i]) == 0x0e6f && CGDisplayModelNumber(displays[i]) == 0x1416) {
            display = displays[i];
            break;
        }
    }
    if (display == kCGNullDirectDisplay) {
        fputs("The supported Air14 internal display is unavailable.\n", stderr);
        return 1;
    }
    CGDisplayModeRef current = CGDisplayCopyDisplayMode(display);
    CGDisplayModeRef selected = current ? copy_60_hz_mode(display, current) : NULL;
    if (!selected) {
        if (current)
            CFRelease(current);
        fputs("A 60 Hz mode matching the current desktop and backing dimensions is unavailable.\n", stderr);
        return 1;
    }
    const bool needs_change = fabs(CGDisplayModeGetRefreshRate(current) - 60.0) >= 0.05;
    CGError error = kCGErrorSuccess;
    if (seconds && needs_change)
        error = set_temporary_mode(display, selected);
    if (error != kCGErrorSuccess) {
        fprintf(stderr, "Temporary panel mode request failed (%d).\n", error);
    } else {
        CGDisplayModeRef active = CGDisplayCopyDisplayMode(display);
        if (!active || !same_size(current, active) || (seconds && fabs(CGDisplayModeGetRefreshRate(active) - 60.0) >= 0.05)) {
            fputs("The panel did not report the expected mode.\n", stderr);
            error = kCGErrorFailure;
        } else {
            printf("{\"desktopWidth\":%zu,\"desktopHeight\":%zu,\"pixelWidth\":%zu,\"pixelHeight\":%zu,"
                   "\"originalHz\":%.2f,\"activeHz\":%.2f,\"availableHz\":60,\"holdSeconds\":%ld",
                   CGDisplayModeGetWidth(active), CGDisplayModeGetHeight(active), CGDisplayModeGetPixelWidth(active),
                   CGDisplayModeGetPixelHeight(active), CGDisplayModeGetRefreshRate(current),
                   CGDisplayModeGetRefreshRate(active), seconds);
            print_external_modes();
            putchar('\n');
            fflush(stdout);
            if (seconds)
                sleep((unsigned)seconds);
        }
        if (active)
            CFRelease(active);
    }
    CFRelease(selected);
    CFRelease(current);
    return error == kCGErrorSuccess ? 0 : 1;
}
