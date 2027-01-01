// driver_install.h - EXPERIMENTAL: install a driver for one device (Drivers tab, phase D1).
//
// The install itself always runs in a separate job process (see driver_install_core.h):
// xSpec32.exe on 32-bit Windows, xSpec32Drv64.exe on 64-bit Windows (a 32-bit process can't
// install drivers there: ERROR_IN_WOW64), or an elevated xSpec32.exe running pnputil when the
// 64-bit helper is missing on Vista+. "runas" is used only if we aren't already elevated.

#ifndef DRIVER_INSTALL_H
#define DRIVER_INSTALL_H

#include <windows.h>
#include <string>
#include <vector>
#include "drivers.h"

bool IsProcessElevated();

// If the .inf lists one of `ids` (most specific first), returns true and the index of the
// best (lowest-index) match.
bool InfMatchesIds(const std::wstring& infPath, const std::vector<std::wstring>& ids, size_t* bestIndex);

// All *.inf files under `folder` (subfolders included, within sensible limits).
void FindInfFiles(const std::wstring& folder, std::vector<std::wstring>* out);

// The best driver for a device among an .inf file or every .inf in a folder (and its
// subfolders), ranked like Windows does: only INFs whose [Manufacturer] section supports
// this Windows (32/64-bit and version), then the most specific matching ID, then the newest
// DriverVer date.
struct InfChoice {
    std::wstring inf;          // chosen .inf ("" if none)
    std::wstring matchedId;    // the device ID it matched
    size_t matchedIndex;       // that ID's position in the list passed in
    size_t checked;            // .inf files looked at
    size_t matching;           // ...that list one of the IDs
    size_t wrongPlatform;      // ...but aren't for this Windows
    InfChoice() : matchedIndex(0), checked(0), matching(0), wrongPlatform(0) {}
};
bool ChooseInf(const std::wstring& fileOrFolder, const std::vector<std::wstring>& ids, InfChoice* out);
std::wstring InfChoiceProblem(const InfChoice& c);   // why ChooseInf found nothing

// "Which device is this driver for?": every (INF, device) pair where an .inf in the file/folder
// lists one of a present device's IDs.
struct InfDeviceMatch {
    size_t device;            // index into the devices passed in
    std::wstring inf;
    std::wstring matchedId;
    bool hardwareMatch;       // a hardware ID (exact device), not just a generic compatible ID
    bool forThisWindows;      // the INF supports this Windows (32/64-bit, version)
    std::wstring infVersion;  // "version (YYYY-MM-DD)" from DriverVer, may be ""
    InfDeviceMatch() : device(0), hardwareMatch(false), forThisWindows(false) {}
};
void MatchInfsToDevices(const std::wstring& fileOrFolder, const std::vector<DriverDevice>& devices,
                        std::vector<InfDeviceMatch>* out, size_t* infsChecked);

// What a finished job was; WM_APP_DRIVER_JOB_DONE's lParam.
enum DriverJobKind { JOB_INSTALL = 0, JOB_INSTALL_PNPUTIL = 1, JOB_RESCAN = 2, JOB_WINSAT = 3 };

// Starts an install job. When it ends, posts WM_APP_DRIVER_JOB_DONE to `notify` with
// wParam = exit code and lParam = DriverJobKind | (tag << 8). Returns false (and *err) if
// it couldn't start, including when the user declines the admin prompt.
bool StartDriverInstall(HWND notify, const std::wstring& hardwareId, const std::wstring& infPath,
                        bool force, std::wstring* err, unsigned tag = 0);

// Same, for "Scan for hardware changes" when it needs admin rights.
bool StartRescanJob(HWND notify, std::wstring* err);

// Same, for the Experience Index: an elevated xSpec32 runs "winsat formal" (JOB_WINSAT).
bool StartWinsatJob(HWND notify, std::wstring* err);

std::wstring DriverJobResultText(DWORD code, DriverJobKind kind);

void ShowDeviceProperties(HWND owner, const std::wstring& instanceId);

// Defined in driver_install_core.h; used directly when we already have the rights.
DWORD RescanDevices();

#endif
