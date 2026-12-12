#!/usr/bin/env python3
"""Prepare an isolated Air14 power-test EFI from an existing OpenCore EFI."""

import argparse
from hashlib import sha256
from pathlib import Path
import plistlib
import shutil
import subprocess
from tempfile import TemporaryDirectory


DSDT_SHA256 = "059534ebfa6328ebc6264b219308316ed7760c6f0713c9e1d340df34b92a8e13"
BATTERY_METHOD = bytes.fromhex("5f42535408085f545f300008504b4731121604")
THERMAL_TRIAL = "SMCProcessor-Air14OnDemand.kext"
PLATFORM_BUNDLES = {"Air14Power.kext", "A14PFV2.kext", "A14R62.kext"}
PLATFORM_TABLES = {"SSDT-AIR-PWR.aml", "A14PFV2.aml"}
BATTERY_TABLES = {"SSDT-AIR-BAT.aml", "A14BATV3.aml", "A14BATV4.aml"}
DARWIN_MIN = "25.0.0"
DARWIN_MAX = "25.99.99"


def validate_dsdt(dsdt):
    if dsdt is None:
        raise ValueError("A DSDT dump from the target BIOS is required for the ACPI changes")
    aml = dsdt.read_bytes()
    if (sha256(aml).hexdigest() != DSDT_SHA256 or aml.count(BATTERY_METHOD) != 1
            or any(name in aml for name in (b"XBST", b"ABGS", b"ABPK", b"ABSB", b"CBIS", b"CBSS", b"A4PW"))):
        raise ValueError("This ACPI payload matches only the analyzed Air14 IRP8 DSDT")
    return len(aml)


def add_acpi(config, oc, payload, table, comment):
    entries = config["ACPI"]["Add"]
    destination = oc / "ACPI" / table
    if destination.exists() or any(entry["Path"] == table for entry in entries):
        raise ValueError(f"ACPI payload is already present: {table}")
    shutil.copyfile(payload / table, destination)
    entries.append({"Comment": comment, "Enabled": True, "Path": table})


def is_air14_ssdt(path, table_id):
    header = path.read_bytes()[:36]
    return (len(header) == 36 and header[:4] == b"SSDT"
            and header[10:16].rstrip(b" \x00") == b"AIR14"
            and header[16:24].rstrip(b" \x00") == table_id)


def add_thermal(config, oc, payload):
    entries = config["Kernel"]["Add"]
    enabled = [entry for entry in entries if entry["Enabled"]]
    sensors = [entry for entry in enabled if entry["BundlePath"].startswith("SMCProcessor")]
    if len(sensors) != 1:
        raise ValueError("The baseline should have one enabled SMCProcessor")
    old = sensors[0]
    if old["BundlePath"] == THERMAL_TRIAL:
        raise ValueError("The temperature candidate is already enabled")
    active_paths = [entry["BundlePath"] for entry in enabled[:enabled.index(old)]]
    if "VirtualSMC.kext" not in active_paths or "Lilu.kext" not in active_paths:
        raise ValueError("SMCProcessor must follow the active Lilu and VirtualSMC drivers")
    if any(entry["BundlePath"] == THERMAL_TRIAL for entry in entries):
        raise ValueError("The temperature candidate bundle path is already configured")
    shutil.copytree(payload / "SMCProcessor-RaptorP.kext", oc / "Kexts" / THERMAL_TRIAL)
    candidate = dict(old, BundlePath=THERMAL_TRIAL, Comment="Air14 on-demand CPU DTS",
                     MinKernel=DARWIN_MIN, MaxKernel=DARWIN_MAX)
    old["Enabled"] = False
    entries.insert(entries.index(old) + 1, candidate)


def add_platform(config, oc, payload):
    table = "SSDT-AIR-PWR.aml"
    bundle = "Air14Power.kext"
    entries = config["Kernel"]["Add"]
    bundle_paths = [entry for entry in entries if entry["BundlePath"] in PLATFORM_BUNDLES]
    table_paths = [entry for entry in config["ACPI"]["Add"] if entry["Path"] in PLATFORM_TABLES]
    if bundle_paths or table_paths:
        active_bundles = [entry["BundlePath"] for entry in bundle_paths if entry["Enabled"]]
        active_tables = [entry["Path"] for entry in table_paths if entry["Enabled"]]
        if len(active_bundles) != 1 or len(active_tables) != 1:
            raise ValueError("The previously installed Air14 platform driver and ACPI table must be one enabled pair")
        installed_bundle = oc / "Kexts" / active_bundles[0]
        installed_info = plistlib.loads((installed_bundle / "Contents/Info.plist").read_bytes())
        installed_table = oc / "ACPI" / active_tables[0]
        if (installed_info["CFBundleIdentifier"] != "org.wtrwx.Air14Power"
                or not is_air14_ssdt(installed_table, b"AIRPWR")):
            raise ValueError("The existing platform entries do not match the Air14 payload")
        shutil.rmtree(installed_bundle)
        shutil.copytree(payload / bundle, installed_bundle)
        shutil.copyfile(payload / table, installed_table)
        return

    add_acpi(config, oc, payload, table, "Air14 Lenovo platform profiles and battery conservation")
    shutil.copytree(payload / bundle, oc / "Kexts" / bundle)
    entries.append({
        "Arch": "x86_64", "BundlePath": bundle, "Comment": "Air14 firmware power requests",
        "Enabled": True, "ExecutablePath": "Contents/MacOS/Air14Power", "MaxKernel": DARWIN_MAX,
        "MinKernel": DARWIN_MIN, "PlistPath": "Contents/Info.plist",
    })


def battery_patch(table_length):
    return {
        "Base": "", "BaseSkip": 0, "Comment": "Air14 BAT0 _BST to XBST for Darwin battery gauge",
        "Count": 1, "Enabled": True, "Find": BATTERY_METHOD, "Limit": 0, "Mask": b"",
        "OemTableId": b"CB-01   ", "Replace": b"XBST" + BATTERY_METHOD[4:], "ReplaceMask": b"",
        "Skip": 0, "TableLength": table_length, "TableSignature": b"DSDT",
    }


def add_battery(config, oc, payload, table_length):
    enabled = {entry["BundlePath"] for entry in config["Kernel"]["Add"] if entry["Enabled"]}
    if not {"ECEnabler.kext", "VirtualSMC.kext", "SMCBatteryManager.kext"}.issubset(enabled):
        raise ValueError("Enable ECEnabler, VirtualSMC and SMCBatteryManager before staging the battery gauge")
    table = "SSDT-AIR-BAT.aml"
    battery_entries = [entry for entry in config["ACPI"]["Add"] if entry["Path"] in BATTERY_TABLES]
    patch = battery_patch(table_length)
    patches = config["ACPI"]["Patch"]
    matches = sum(all(entry.get(key) == value for key, value in patch.items() if key != "Comment")
                  for entry in patches)
    if battery_entries:
        active_tables = [entry["Path"] for entry in battery_entries if entry["Enabled"]]
        if len(active_tables) != 1 or matches != 1:
            raise ValueError("The existing battery table requires one enabled table and its Air14 battery patch")
        installed_table = oc / "ACPI" / active_tables[0]
        if not is_air14_ssdt(installed_table, b"AIRBAT"):
            raise ValueError("The existing battery table requires the matching enabled Air14 battery patch")
        shutil.copyfile(payload / table, installed_table)
        return
    if matches:
        raise ValueError("The Air14 battery patch is already configured without its table")
    add_acpi(config, oc, payload, table, "Air14 battery gauge and VirtualSMC supplement")
    patches.append(patch)


def validate_assets(config, oc):
    for entry in config["Kernel"]["Add"]:
        if not entry["Enabled"]:
            continue
        bundle = oc / "Kexts" / entry["BundlePath"]
        for field in ("PlistPath", "ExecutablePath"):
            if entry[field] and not (bundle / entry[field]).is_file():
                raise ValueError(f"Missing enabled EFI asset: {bundle / entry[field]}")
    for entry in config["ACPI"]["Add"]:
        if entry["Enabled"] and not (oc / "ACPI" / entry["Path"]).is_file():
            raise ValueError(f"Missing enabled ACPI table: {entry['Path']}")


def prepare(source, destination, payload, validator, features, dsdt=None):
    source, destination = source.resolve(), destination.resolve()
    if destination.exists() or destination.is_relative_to(source):
        raise ValueError("Choose a new destination outside the existing EFI")
    table_length = validate_dsdt(dsdt) if features & {"platform", "battery"} else None

    with TemporaryDirectory(prefix=".air14-power-", dir=destination.parent) as folder:
        staged = Path(folder) / "EFI"
        staged.mkdir()
        for subdirectory in ("BOOT", "OC"):
            shutil.copytree(source / subdirectory, staged / subdirectory)
        oc = staged / "OC"
        plist_path = oc / "config.plist"
        config = plistlib.loads(plist_path.read_bytes())

        if "thermal" in features:
            add_thermal(config, oc, payload)
        if "platform" in features:
            add_platform(config, oc, payload)
        if "battery" in features:
            add_battery(config, oc, payload, table_length)

        config["Misc"]["Boot"]["LauncherOption"] = "Disabled"
        config["Misc"]["Security"]["AllowSetDefault"] = False
        validate_assets(config, oc)
        plist_path.write_bytes(plistlib.dumps(config, sort_keys=False))
        subprocess.run([str(validator.resolve()), str(plist_path)], check=True)
        staged.rename(destination)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source_efi", type=Path)
    parser.add_argument("destination_efi", type=Path)
    parser.add_argument("--payload", required=True, type=Path)
    parser.add_argument("--ocvalidate", required=True, type=Path)
    parser.add_argument("--dsdt", type=Path)
    parser.add_argument("--feature", action="append", required=True, choices=("thermal", "platform", "battery"))
    args = parser.parse_args()
    try:
        prepare(args.source_efi, args.destination_efi, args.payload, args.ocvalidate, set(args.feature), args.dsdt)
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        parser.exit(1, f"{exc}\n")
    print(f"Test EFI prepared at {args.destination_efi}")


if __name__ == "__main__":
    main()
