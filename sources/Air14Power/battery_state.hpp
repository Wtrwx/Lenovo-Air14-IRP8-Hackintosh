#pragma once

#include <stdint.h>

struct BatteryGauge {
    uint64_t ac;
    uint64_t present;
    uint64_t flags;
    uint64_t currentWord;
    uint64_t voltage;
    uint64_t relativePercent;
    uint64_t remainingEnergy;
    uint64_t fullEnergy;
};

inline uint64_t batteryFlow(const BatteryGauge &gauge) {
    // A critical-only Lenovo state on battery still supplies the system.
    return gauge.flags == 4 && gauge.ac == 0 ? 2 : gauge.flags & 3;
}

inline const char *chargingState(const BatteryGauge &gauge) {
    if (gauge.present == 0)
        return "absent";
    if (gauge.present != 1 || gauge.ac > 1 || gauge.flags > 7)
        return "unavailable";
    switch (batteryFlow(gauge)) {
        case 1: return gauge.ac ? "charging" : "transition";
        case 2: return gauge.ac ? "discharging-on-ac" : "discharging";
        case 3: return "transition";
    }
    if (!gauge.ac)
        return "idle-on-battery";
    const bool critical = (gauge.flags & 4) != 0;
    const bool capacityAtFull = gauge.fullEnergy > 0 && gauge.fullEnergy < UINT64_MAX &&
        gauge.remainingEnergy >= gauge.fullEnergy && gauge.remainingEnergy < UINT64_MAX;
    if (!critical && (gauge.relativePercent == 100 || capacityAtFull))
        return "full";
    return "charge-paused";
}

inline bool chargeCurrent(const BatteryGauge &gauge, int32_t &milliamps) {
    const auto direction = batteryFlow(gauge);
    if (gauge.present != 1 || gauge.ac > 1 || gauge.flags > 7 || gauge.currentWord > UINT16_MAX ||
        (direction != 2 && !(direction == 1 && gauge.ac)))
        return false;
    const auto word = static_cast<int32_t>(gauge.currentWord);
    const auto magnitude = word < 0x8000 ? word : 0x10000 - word;
    milliamps = direction == 2 ? -magnitude : magnitude;
    return true;
}

inline const char *chargePolicy(uint64_t flags) {
    switch (flags) {
        case 0: return "standard";
        case 0x20: return "conservation";
        case 0x04: return "rapid";
        case 0x24: return "conservation-and-rapid";
        default: return "unavailable";
    }
}
