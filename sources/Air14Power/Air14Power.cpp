#include <IOKit/acpi/IOACPIPlatformDevice.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOUserClient.h>
#include <kern/clock.h>
#include <kern/task.h>
#include <mach/kmod.h>
#include <mach/mach_time.h>

#include "battery_state.hpp"

class Air14Power : public IOService {
    OSDeclareDefaultStructors(Air14Power)

    IOACPIPlatformDevice *firmware {nullptr};
    IOLock *commandLock {nullptr};
    // Accessed under commandLock. Limit the EC traffic caused by ordinary
    // status readers, including repeated reads after a firmware error.
    static constexpr uint64_t StatusIntervalNanoseconds = 2ULL * 1000000000;
    uint64_t lastStatusTime {0};
    IOReturn lastStatus {kIOReturnNotReady};
    bool hasStatusAttempt {false};

    IOReturn evaluate(const char *method, unsigned value);
    IOReturn refresh(bool force);
    IOReturn readFirmwareState();

public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    void free() override;
    IOReturn setProperties(OSObject *properties) override;
};

OSDefineMetaClassAndStructors(Air14Power, IOService)

bool Air14Power::start(IOService *provider) {
    auto *device = OSDynamicCast(IOACPIPlatformDevice, provider);
    if (!device || !IOService::start(provider))
        return false;
    commandLock = IOLockAlloc();
    if (!commandLock)
        return false;
    firmware = device;
    registerService();
    return true;
}

void Air14Power::stop(IOService *provider) {
    IOLockLock(commandLock);
    firmware = nullptr;
    IOLockUnlock(commandLock);
    IOService::stop(provider);
}

void Air14Power::free() {
    if (commandLock)
        IOLockFree(commandLock);
    IOService::free();
}

IOReturn Air14Power::refresh(bool force) {
    uint64_t now;
    absolutetime_to_nanoseconds(mach_continuous_time(), &now);
    if (!force && hasStatusAttempt && now - lastStatusTime < StatusIntervalNanoseconds)
        return lastStatus;

    lastStatus = readFirmwareState();
    if (lastStatus != kIOReturnSuccess)
        removeProperty("FirmwareState");
    absolutetime_to_nanoseconds(mach_continuous_time(), &lastStatusTime);
    hasStatusAttempt = true;
    return lastStatus;
}

IOReturn Air14Power::readFirmwareState() {
    OSObject *result = nullptr;
    const auto status = firmware->evaluateObject("APRD", &result);
    auto *fields = OSDynamicCast(OSArray, result);
    if (status != kIOReturnSuccess || !fields || (fields->getCount() != 4 && fields->getCount() != 8)) {
        if (result)
            result->release();
        return status == kIOReturnSuccess ? kIOReturnError : status;
    }

    auto *snapshot = OSDictionary::withCapacity(26);
    if (!snapshot) {
        result->release();
        return kIOReturnNoMemory;
    }
    auto copyNumber = [snapshot](OSArray *array, unsigned index, const char *key,
                                 uint64_t maximum = UINT64_MAX - 1, uint64_t minimum = 0) -> uint64_t {
        const auto *number = OSDynamicCast(OSNumber, array->getObject(index));
        if (!number)
            return UINT64_MAX;
        const auto value = number->unsigned64BitValue();
        if (value < minimum || value > maximum)
            return UINT64_MAX;
        snapshot->setObject(key, number);
        return value;
    };
    auto setString = [snapshot](const char *key, const char *text) {
        if (auto *value = OSString::withCString(text)) {
            snapshot->setObject(key, value);
            value->release();
        }
    };
    auto setSigned = [snapshot](const char *key, int64_t number) {
        if (auto *value = OSNumber::withNumber(static_cast<uint64_t>(number), 64)) {
            snapshot->setObject(key, value);
            value->release();
        }
    };
    copyNumber(fields, 0, "DYTCQuery");
    copyNumber(fields, 1, "DYTCStatus");
    if (fields->getCount() == 8) {
        copyNumber(fields, 4, "DYTCCapabilities");
        copyNumber(fields, 5, "DPTFEnabled", 1);
        copyNumber(fields, 6, "DPTFCpuParticipant", 1);
        copyNumber(fields, 7, "DPTFNegotiated", 1);
    }
    const auto mode = copyNumber(fields, 2, "ChargeModeFlags", 0x24);
    setString("ChargePolicy", chargePolicy(mode));

    const char *state = "unavailable";
    auto *ec = OSDynamicCast(OSArray, fields->getObject(3));
    if (ec && ec->getCount() == 12) {
        BatteryGauge gauge {};
        gauge.ac = copyNumber(ec, 0, "ACConnected", 1);
        gauge.present = copyNumber(ec, 1, "BatteryPresent", 1);
        gauge.flags = copyNumber(ec, 2, "BatteryStateFlags", 7);
        gauge.currentWord = copyNumber(ec, 3, "BatteryCurrentWord", UINT16_MAX);
        gauge.voltage = copyNumber(ec, 4, "BatteryVoltageMillivolts", 25000, 1000);
        copyNumber(ec, 5, "BatteryTemperatureDecikelvin", 3731, 2231);
        gauge.relativePercent = copyNumber(ec, 6, "BatteryRelativePercent", 100);
        gauge.remainingEnergy = copyNumber(ec, 7, "RemainingMilliwattHours");
        gauge.fullEnergy = copyNumber(ec, 8, "FullMilliwattHours");
        copyNumber(ec, 9, "DesignMilliwattHours");
        copyNumber(ec, 10, "CycleCount", UINT16_MAX - 1);
        copyNumber(ec, 11, "ECPlatformMode", 7);
        state = chargingState(gauge);
        if (gauge.flags <= 7)
            snapshot->setObject("BatteryCritical", (gauge.flags & 4) ? kOSBooleanTrue : kOSBooleanFalse);
        if (gauge.relativePercent <= 100)
            snapshot->setObject("BatteryLow", gauge.relativePercent <= 10 ? kOSBooleanTrue : kOSBooleanFalse);
        int32_t current;
        if (chargeCurrent(gauge, current)) {
            setSigned("BatteryCurrentMilliamps", current);
            if (gauge.voltage != UINT64_MAX)
                setSigned("BatteryPowerMilliwatts", current * static_cast<int64_t>(gauge.voltage) / 1000);
        }
    }
    setString("ChargingState", state);
    uint64_t sampled;
    absolutetime_to_nanoseconds(mach_continuous_time(), &sampled);
    setSigned("SampleContinuousNanoseconds", static_cast<int64_t>(sampled));
    result->release();
    const auto stored = setProperty("FirmwareState", snapshot);
    snapshot->release();
    return stored ? kIOReturnSuccess : kIOReturnNoMemory;
}

IOReturn Air14Power::evaluate(const char *method, unsigned value) {
    hasStatusAttempt = false;
    removeProperty("FirmwareState");
    removeProperty("LastFirmwareReply");
    OSObject *arguments[] {OSNumber::withNumber(value, 32)};
    if (!arguments[0])
        return kIOReturnNoMemory;
    UInt64 response = 0;
    const auto status = firmware->evaluateInteger(method, &response, arguments, 1);
    arguments[0]->release();
    if (status != kIOReturnSuccess)
        return status;
    setProperty("LastFirmwareReply", response, 64);
    if (response == 1)
        return kIOReturnUnsupported;
    if (response == 3)
        return kIOReturnNotReady;
    return response == 0 ? kIOReturnSuccess : kIOReturnIOError;
}

IOReturn Air14Power::setProperties(OSObject *properties) {
    const auto *dictionary = OSDynamicCast(OSDictionary, properties);
    if (!dictionary || dictionary->getCount() != 1)
        return kIOReturnBadArgument;
    const auto *action = OSDynamicCast(OSString, dictionary->getObject("Action"));
    if (!action)
        return kIOReturnBadArgument;

    struct Action {
        const char *name;
        const char *method;
        unsigned argument;
    };
    static const Action actions[] {
        {"status", nullptr, 0},
        {"balanced", "APRF", 0},
        {"quiet", "APRF", 1},
        {"performance", "APRF", 2},
        {"charge-standard", "ACMD", 0},
        {"charge-conservation", "ACMD", 1},
        {"charge-rapid", "ACMD", 2},
    };
    for (const auto &entry : actions) {
        if (!action->isEqualTo(entry.name))
            continue;
        const auto administrator = IOUserClient::clientHasPrivilege(current_task(),
            kIOClientPrivilegeAdministrator) == kIOReturnSuccess;
        if (entry.method && !administrator)
            return kIOReturnNotPrivileged;

        IOLockLock(commandLock);
        IOReturn status = kIOReturnOffline;
        if (firmware)
            status = entry.method ? evaluate(entry.method, entry.argument) : refresh(administrator);
        IOLockUnlock(commandLock);
        return status;
    }
    return kIOReturnBadArgument;
}

// This device and its firmware methods are injected for the entire boot.
extern "C" kern_return_t Air14Power_start(kmod_info_t *, void *) { return KERN_SUCCESS; }
extern "C" kern_return_t Air14Power_stop(kmod_info_t *, void *) { return KERN_FAILURE; }
