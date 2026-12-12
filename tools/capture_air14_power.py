#!/usr/bin/env python3
"""Record read-only battery and XCPM measurements as JSON lines."""

import argparse
from datetime import datetime
import json
import plistlib
import re
import subprocess
import time


BATTERY_FIELDS = (
    "Voltage", "Temperature", "CycleCount", "DesignCapacity", "AppleRawMaxCapacity",
    "AppleRawCurrentCapacity", "ExternalConnected", "IsCharging", "FullyCharged",
    "TimeRemaining",
)
FIRMWARE_FIELDS = (
    "ACConnected", "BatteryPresent", "ChargePolicy", "ChargingState", "BatteryStateFlags",
    "BatteryCritical", "BatteryLow", "BatteryRelativePercent", "BatteryCurrentMilliamps",
    "BatteryVoltageMillivolts", "BatteryPowerMilliwatts", "BatteryTemperatureDecikelvin",
    "RemainingMilliwattHours", "FullMilliwattHours", "DesignMilliwattHours", "CycleCount",
    "ECPlatformMode", "SampleContinuousNanoseconds",
)


def read(*command):
    return subprocess.check_output(command, stderr=subprocess.PIPE, timeout=5)


def signed_current(value):
    if type(value) is not int:
        return None
    for bits in (32, 64):
        if (1 << (bits - 1)) <= value < (1 << bits):
            return value - (1 << bits)
    return value


def read_battery():
    command = ("/usr/sbin/ioreg", "-r", "-c", "AppleSmartBattery", "-d", "1")
    try:
        entries = plistlib.loads(read(*command, "-a"))
        batteries = [entry for entry in entries if entry.get("BatteryInstalled") is True]
    except (subprocess.CalledProcessError, plistlib.InvalidFileException):
        # The textual query also works in environments that deny XML export.
        registry = read(*command, "-l").decode(errors="replace")
        rows = re.split(r"(?m)^\+-o ", registry)
        batteries = []
        for row in rows:
            scalars = re.findall(r'^\s+"([A-Za-z0-9]+)" = (Yes|No|-?\d+)\s*$', row, re.MULTILINE)
            entry = {key: (value == "Yes" if value in ("Yes", "No") else int(value)) for key, value in scalars}
            if entry.get("BatteryInstalled") is not True:
                continue
            pack = re.search(r'"BatteryData" = \{([^\r\n]*)', row)
            if pack:
                soc = re.search(r'"StateOfCharge"=(\d+)', pack[1])
                updated = re.search(r'"UpdateTime"=(\d+)', pack[1])
                entry["BatteryData"] = {
                    "StateOfCharge": int(soc[1]) if soc else None,
                    "LifetimeData": {"UpdateTime": int(updated[1]) if updated else None},
                }
            batteries.append(entry)
    if len(batteries) != 1:
        raise ValueError("Expected one installed AppleSmartBattery")
    return batteries[0]


def battery_sample():
    battery = read_battery()
    result = {key: battery[key] for key in BATTERY_FIELDS if key in battery}
    result["Amperage"] = signed_current(battery.get("Amperage"))
    current = result["InstantAmperage"] = signed_current(battery.get("InstantAmperage"))
    present_voltage = result.get("Voltage")
    if (current is not None and -20000 <= current <= 20000
            and type(present_voltage) is int and 0 < present_voltage <= 25000):
        pack_power = round(current * present_voltage / 1_000_000, 3)
        result["PackPowerEstimateW"] = pack_power
        if current < 0 and result.get("ExternalConnected") is False and result.get("IsCharging") is False:
            result["DischargeW"] = -pack_power
    pack = battery.get("BatteryData", {})
    result["BatteryDataUpdateTime"] = pack.get("LifetimeData", {}).get("UpdateTime")
    result["BatteryDataStateOfCharge"] = pack.get("StateOfCharge")
    full = battery.get("AppleRawMaxCapacity")
    remaining = battery.get("AppleRawCurrentCapacity")
    if type(full) is int and full > 0 and type(remaining) is int:
        result["RawCapacityPercent"] = round(remaining * 100 / full, 2)
    return result


def firmware_battery(controller):
    state = plistlib.loads(read(str(controller), "status"))
    if not isinstance(state, dict):
        raise ValueError("The Air14 firmware tool did not return a property list dictionary")
    return {key: state[key] for key in FIRMWARE_FIELDS if key in state}


def system_sample(controller=None):
    result = battery_sample()
    try:
        pmset = read("/usr/bin/pmset", "-g", "batt").decode()
    except subprocess.SubprocessError:
        pmset = ""
    source = re.search(r"Now drawing from '([^']+)'", pmset)
    percent = re.search(r"(\d+)%;", pmset)
    result["PMSetPowerSource"] = source[1] if source else None
    result["DisplayedPercent"] = int(percent[1]) if percent else None
    connected = result.get("ExternalConnected")
    registry_source = None if type(connected) is not bool else ("AC Power" if connected else "Battery Power")
    result["RegistryPowerSource"] = registry_source
    try:
        result["XCPMLowPowerMode"] = int(read("/usr/sbin/sysctl", "-n", "machdep.xcpm.lpm_enabled"))
    except (subprocess.SubprocessError, ValueError):
        result["XCPMLowPowerMode"] = None
    if controller is not None:
        try:
            snapshot = result["FirmwareBattery"] = firmware_battery(controller)
            ec_source = snapshot.get("ACConnected")
            if type(ec_source) is int and ec_source in (0, 1):
                result["FirmwarePowerSource"] = "AC Power" if ec_source else "Battery Power"
            milliwatts = snapshot.get("BatteryPowerMilliwatts")
            if (result.get("FirmwarePowerSource") == "Battery Power" and snapshot.get("ChargingState") == "discharging"
                    and type(milliwatts) is int and milliwatts < 0):
                result["FirmwareDischargeW"] = -milliwatts / 1000
        except (OSError, subprocess.SubprocessError, ValueError, plistlib.InvalidFileException) as exc:
            result["FirmwareBatteryError"] = str(exc)
    sources = (result.get("FirmwarePowerSource"), registry_source, result["PMSetPowerSource"])
    result["PowerSource"] = next((source for source in sources if source is not None), None)
    result["PowerSourceMismatch"] = len({source for source in sources if source is not None}) > 1
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--seconds", type=int, default=60)
    parser.add_argument("--interval", type=float, default=2)
    parser.add_argument("--controller", help="Also query the EC using this air14-power executable and the loaded driver's status permissions.")
    args = parser.parse_args()
    if not (1 <= args.seconds <= 3600 and 1 <= args.interval <= 3600):
        parser.error("Choose a duration and interval between 1 and 3600 seconds.")

    started = time.monotonic()
    deadline = started + args.seconds
    while True:
        sample = {
            "time": datetime.now().astimezone().isoformat(timespec="seconds"),
            "elapsed_s": round(time.monotonic() - started, 3),
        }
        try:
            sample.update(system_sample(args.controller))
        except (OSError, subprocess.SubprocessError, ValueError) as exc:
            sample["error"] = str(exc)
        print(json.dumps(sample), flush=True)
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            return
        time.sleep(min(remaining, args.interval))


if __name__ == "__main__":
    main()
