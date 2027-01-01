// battery.h - laptop battery details and health, read from the battery driver
// (IOCTL_BATTERY_QUERY_*). Works on XP through 11 without admin rights.

#ifndef BATTERY_H
#define BATTERY_H

#include <windows.h>
#include <string>
#include <vector>

struct BatteryInfo {
    std::wstring name;            // e.g. "DELL 1C75X31"
    std::wstring manufacturer;
    std::wstring chemistry;       // e.g. "Li-ion"
    std::wstring serial;
    std::wstring manufactureDate; // "YYYY-MM-DD" or ""
    bool relative;                // capacities are relative units, not mWh
    DWORD designCapacity;         // mWh (0 = unknown)
    DWORD fullChargeCapacity;     // mWh (0 = unknown)
    DWORD cycleCount;             // 0 = not reported
    bool haveStatus;
    DWORD powerState;             // BATTERY_POWER_ON_LINE / DISCHARGING / CHARGING / CRITICAL flags
    DWORD currentCapacity;        // mWh, or 0xFFFFFFFF if unknown

    BatteryInfo() : relative(false), designCapacity(0), fullChargeCapacity(0), cycleCount(0),
                    haveStatus(false), powerState(0), currentCapacity(0xFFFFFFFF) {}
};

// System batteries only (a UPS reporting itself as a battery is skipped).
std::vector<BatteryInfo> ReadBatteries();

// Health in percent (full charge / design), or -1 if it can't be measured sensibly.
int BatteryHealthPercent(const BatteryInfo& b);

// "Good" (80%+), "Fair" (60-79%), "Poor" (40-59%), "Replace" (under 40%).
std::wstring BatteryHealthRating(int percent);

#endif
