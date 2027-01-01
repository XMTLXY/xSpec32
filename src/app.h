// app.h - shared constants and the device data model.

#ifndef APP_H
#define APP_H

#include <windows.h>
#include <string>
#include <vector>

#include "version.h"

#define XSPEC32_WIDEN2(s) L##s
#define XSPEC32_WIDEN(s)  XSPEC32_WIDEN2(s)

#define APP_NAME    L"xSpec32"
#define APP_VERSION XSPEC32_WIDEN(XSPEC32_VERSION_STR)

// Custom window messages.
#define WM_APP_START_SCAN   (WM_APP + 1)
#define WM_APP_SCAN_DONE    (WM_APP + 2)   // lParam = ScanResult* (receiver takes ownership)
#define WM_APP_REBUILD_TREE (WM_APP + 3)
#define WM_APP_SCAN_RESULT  (WM_APP + 4)   // to the main window; lParam = const ScanResult* (not owned)
#define WM_APP_HIDE_MENU    (WM_APP + 5)   // hide the menu bar once its menu loop has ended
#define WM_APP_DRIVER_JOB_DONE (WM_APP + 6) // wParam = job exit code, lParam = DriverJobKind
#define WM_APP_QUEUE_ITEM_DONE (WM_APP + 7) // wParam = run id, lParam = installer exit code
#define WM_APP_EDIT_SOFTWARE   (WM_APP + 8) // to the main window; lParam = DeviceRef* (receiver deletes it)
#define WM_APP_REFILL_NOTES    (WM_APP + 9) // Saved Devices: refill the notes tree after a rename

// One instance of a hardware component (a CPU, a RAM stick, a disk, ...):
// an ordered list of field name -> value.
struct SpecItem {
    std::vector<std::wstring> keys;
    std::vector<std::wstring> values;

    // Blank values are stored as "Unknown".
    void Add(const std::wstring& key, const std::wstring& value);
};

struct SpecSection {
    std::wstring name;
    std::vector<SpecItem> items;
};

struct DeviceInfo {
    std::wstring scanDate;
    std::wstring appVersion;
    std::wstring category;
    std::wstring nickname;
    std::wstring hostname;
    // Hardware ID (v1.1.0+, "" in older files): tells this PC apart from other PCs, even of the
    // same model, across reinstalls and renames. See IsRealHardwareId() in storage.h.
    std::wstring systemUuid;    // Win32_ComputerSystemProduct.UUID (SMBIOS system UUID)
    std::wstring biosSerial;    // Win32_BIOS.SerialNumber (a Dell's Service Tag)
    std::wstring boardSerial;   // Win32_BaseBoard.SerialNumber
    // This Windows install (v1.1.0+): tells apart the installs of a dual-boot PC, which share
    // the hardware ID. HKLM\SOFTWARE\Microsoft\Cryptography\MachineGuid.
    std::wstring installId;
    // The name Saved Devices shows for a PC saved more than once (e.g. dual-boot installs);
    // "" = the model name. The same in every install's file once the user renames the entry.
    std::wstring machineName;
    std::vector<SpecSection> sections;
    std::wstring software;   // the device's software list: raw JSON object text, "" if none
};

// A saved device: <app root>\Device List\<folder>\<name>.json
struct DeviceRef {
    std::wstring folder, name;
};

#endif
