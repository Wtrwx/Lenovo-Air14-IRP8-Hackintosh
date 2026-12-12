#include "../battery_state.hpp"

#include <cassert>
#include <cstring>

int main() {
    BatteryGauge gauge {1, 1, 0, 0, 17000, 80, 41600, 52000};
    const auto stateIs = [&](const char *value) {
        return std::strcmp(chargingState(gauge), value) == 0;
    };
    assert(stateIs("charge-paused"));
    gauge.relativePercent = 100;
    assert(stateIs("full"));
    gauge.flags = 4;
    assert(stateIs("charge-paused"));
    gauge.remainingEnergy = gauge.fullEnergy;
    assert(stateIs("charge-paused"));
    gauge.flags = 1;
    gauge.currentWord = 125;
    assert(stateIs("charging"));
    int32_t current;
    assert(chargeCurrent(gauge, current) && current == 125);
    gauge.ac = 0;
    assert(stateIs("transition") && !chargeCurrent(gauge, current));
    gauge.flags = 6;
    gauge.currentWord = 0xF900;
    assert(stateIs("discharging"));
    assert(chargeCurrent(gauge, current) && current == -0x700);
    gauge.currentWord = 0x700;
    assert(chargeCurrent(gauge, current) && current == -0x700);
    gauge.flags = 4;
    assert(stateIs("discharging") && chargeCurrent(gauge, current) && current == -0x700);
    gauge.flags = 2;
    gauge.ac = 1;
    assert(stateIs("discharging-on-ac"));
    gauge.flags = 3;
    assert(stateIs("transition") && !chargeCurrent(gauge, current));
    gauge.ac = 0;
    gauge.flags = 0;
    assert(stateIs("idle-on-battery"));
    gauge.present = 0;
    assert(stateIs("absent"));
    gauge.present = UINT64_MAX;
    assert(stateIs("unavailable"));

    assert(std::strcmp(chargePolicy(0), "standard") == 0);
    assert(std::strcmp(chargePolicy(0x20), "conservation") == 0);
    assert(std::strcmp(chargePolicy(4), "rapid") == 0);
    assert(std::strcmp(chargePolicy(0x24), "conservation-and-rapid") == 0);
    assert(std::strcmp(chargePolicy(UINT64_MAX), "unavailable") == 0);
}
