// wmi_collect.h - gathers this machine's specs (WMI first, registry/API fallbacks).

#ifndef WMI_COLLECT_H
#define WMI_COLLECT_H

#include "app.h"

// Windows Experience Index (Win32_WinSAT). Only Vista/7/8 show it; the About tab reads this.
struct WeiScores {
    bool found;               // a Win32_WinSAT instance exists
    int state;                // WinSATAssessmentState: 1 valid, 2 out of date, 3 not rated
    std::wstring cpu, memory, graphics, gaming, disk, base;   // "7.4", or "" if missing/0

    WeiScores() : found(false), state(0) {}
};

struct ScanResult {
    DeviceInfo info;                // hostname, scanDate, appVersion and sections filled in
    std::vector<int> chassisTypes;  // SMBIOS chassis type codes
    bool hasBattery;
    bool wmiOk;                     // false if WMI couldn't be reached at all
    unsigned long long installedRam; // sum of the memory sticks, 0 if unknown
    unsigned long long usableRam;    // what Windows can use, 0 if unknown
    WeiScores wei;

    ScanResult() : hasBattery(false), wmiOk(false), installedRam(0), usableRam(0) {}
};

// COM must already be initialised on the calling thread.
void CollectDeviceSpecs(ScanResult* out);

std::wstring ChassisTypeName(int type);

#endif
