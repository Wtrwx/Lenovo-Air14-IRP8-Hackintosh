#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int printStatus(io_service_t service) {
    CFTypeRef state = IORegistryEntryCreateCFProperty(service, CFSTR("FirmwareState"), kCFAllocatorDefault, 0);
    if (!state) {
        fputs("Firmware status was unavailable.\n", stderr);
        return 1;
    }
    CFDataRef xml = CFPropertyListCreateData(kCFAllocatorDefault, state, kCFPropertyListXMLFormat_v1_0, 0, NULL);
    CFRelease(state);
    if (!xml)
        return 1;
    size_t length = (size_t)CFDataGetLength(xml);
    int result = fwrite(CFDataGetBytePtr(xml), 1, length, stdout) == length ? 0 : 1;
    CFRelease(xml);
    return result;
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fputs("Usage: air14-power status\n"
              "       sudo air14-power balanced|quiet|performance|charge-standard|charge-conservation|charge-rapid\n", stderr);
        return 2;
    }
    if (geteuid() != 0 && strcmp(argv[1], "status") != 0) {
        fputs("Firmware requests require an administrator.\n", stderr);
        return 2;
    }
    io_service_t service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("Air14Power"));
    if (!service) {
        fputs("The Air14Power EFI driver is unavailable on this boot.\n", stderr);
        return 1;
    }

    CFStringRef action = CFStringCreateWithCString(kCFAllocatorDefault, argv[1], kCFStringEncodingASCII);
    IOReturn result = kIOReturnBadArgument;
    if (action) {
        const void *key = CFSTR("Action");
        const void *value = action;
        CFDictionaryRef request = CFDictionaryCreate(kCFAllocatorDefault, &key, &value, 1,
                                                     &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        if (request) {
            result = IORegistryEntrySetCFProperties(service, request);
            CFRelease(request);
        }
        CFRelease(action);
    }

    int exitStatus = 0;
    if (result == kIOReturnNotPrivileged && strcmp(argv[1], "status") == 0) {
        fputs("The loaded driver requires administrator access for status on this boot.\n", stderr);
        exitStatus = 1;
    } else if (result == kIOReturnNotReady) {
        fputs("The original charge mode could not be confirmed. Run status to read the firmware state.\n", stderr);
        exitStatus = 1;
    } else if (result != kIOReturnSuccess) {
        fprintf(stderr, "Firmware request was not confirmed (0x%08x).\n", (unsigned)result);
        CFTypeRef reply = result == kIOReturnIOError ?
            IORegistryEntryCreateCFProperty(service, CFSTR("LastFirmwareReply"), kCFAllocatorDefault, 0) : NULL;
        if (reply) {
            int64_t raw;
            if (CFGetTypeID(reply) == CFNumberGetTypeID() &&
                CFNumberGetValue(reply, kCFNumberSInt64Type, &raw)) {
                if (raw >= 0x100 && raw <= 0x1FF) {
                    fprintf(stderr, "Lenovo DYTC declined the request (0x%02x).\n", (unsigned)(raw & 0xFF));
                } else if (raw >= 0x201 && raw <= 0x2FF) {
                    fprintf(stderr, "EC mailbox still holds command 0x%02x.\n", (unsigned)(raw & 0xFF));
                }
            }
            CFRelease(reply);
        }
        exitStatus = 1;
    } else if (strcmp(argv[1], "status") == 0) {
        exitStatus = printStatus(service);
    } else {
        puts("Firmware readback confirmed the requested setting.");
    }
    IOObjectRelease(service);
    return exitStatus;
}
