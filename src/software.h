// software.h - the Software tab (code in src\sw\) as seen
// by the rest of the program.
//
// Every saved device can hold a software list: the "software" object in its .json file
// (DeviceInfo::software). The Software tab edits the list of one device at a time: this PC's
// saved device (found automatically after the scan) or any other saved device.

#ifndef SOFTWARE_H
#define SOFTWARE_H

#include <windows.h>
#include <string>
#include <vector>
#include "app.h"

struct ScanResult;

// One program of a software list, for display outside the Software tab.
struct SoftwareLine {
    std::wstring category, name, version;
};

// Reads a device's software JSON: programs in category order, then by name.
// Returns false if the text isn't a software list.
bool Software_List(const std::wstring& json, std::vector<SoftwareLine>* out);

bool SoftwarePanel_Register();
HWND SoftwarePanel_Create(HWND parent);
void SoftwarePanel_OnShow();                        // the tab became visible
HACCEL SoftwarePanel_Accel();                       // its keyboard shortcuts (only while it shows)
HWND SoftwarePanel_Window();

// This PC's scan finished: picks this PC's saved device if no device is loaded yet.
void SoftwarePanel_SetScan(const ScanResult& scan);

// Opens a saved device's software list (asks to save unsaved changes first).
void SoftwarePanel_OpenDevice(const std::wstring& folder, const std::wstring& name);

// Saved Devices / Scan This PC changed files on disk: keeps the tab pointing at the right file.
void SoftwarePanel_DeviceMoved(const std::wstring& fromFolder, const std::wstring& fromName,
                               const std::wstring& toFolder, const std::wstring& toName);
void SoftwarePanel_FolderRenamed(const std::wstring& from, const std::wstring& to);
void SoftwarePanel_DevicesChanged();                // anything else: re-checks the device list

// Scan This PC is saving this PC. If the Software tab holds an unsaved list for this PC
// (no saved device yet), returns it so it's saved into the new device, and links the tab to it.
std::wstring SoftwarePanel_ListForNewDevice(const std::wstring& folder, const std::wstring& name);

// On exit: asks about unsaved changes and running downloads. false = don't close.
bool SoftwarePanel_CanClose(HWND owner);
void SoftwarePanel_Shutdown();

#endif
