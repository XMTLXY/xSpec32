// drivers.h - enumerates the PC's devices and their drivers (SetupAPI), like Device Manager.

#ifndef DRIVERS_H
#define DRIVERS_H

#include <windows.h>
#include <string>
#include <vector>

struct DriverDevice {
    std::wstring name;            // friendly name / description
    std::wstring className;       // e.g. "Display adapters"
    GUID classGuid;               // GUID_NULL-free: devices without a class use "Other devices"
    std::wstring manufacturer;
    std::wstring instanceId;      // e.g. PCI\VEN_10DE&DEV_1B06&...\4&...
    std::wstring location;
    std::wstring service;
    std::vector<std::wstring> hardwareIds;   // most specific first
    std::vector<std::wstring> compatibleIds; // less specific fallbacks, most specific first

    bool hasDriver;               // a driver key exists
    std::wstring driverProvider, driverVersion, driverDate, infPath;

    bool hasProblem;              // DN_HAS_PROBLEM
    bool disabled;                // problem code 22
    ULONG problem;                // CM_PROB_* code when hasProblem

    DriverDevice() : hasDriver(false), hasProblem(false), disabled(false), problem(0) { classGuid = GUID(); }
};

// Present devices that Device Manager would show (hidden/legacy ones are skipped).
std::vector<DriverDevice> EnumerateDevices();

// "Working properly", "Drivers not installed (code 28)", ...
std::wstring DeviceStatusText(const DriverDevice& d);

// No driver, or a driver problem (and not just disabled).
bool DeviceNeedsDriver(const DriverDevice& d);

// "NVIDIA 31.0.15.3623 (2023-06-30)", "None (needs a driver)", ...
std::wstring CurrentDriverText(const DriverDevice& d);

#endif
