// install_queue.h - EXPERIMENTAL (phase D2): the Install Queue window.
//
// Runs driver/software installers (.exe / .msi) one at a time, in order. The user goes
// through each setup and clicks Next when it's done; xSpec32 shows each installer's result,
// keeps a log, and offers a restart at the end if any installer asked for one.

#ifndef INSTALL_QUEUE_H
#define INSTALL_QUEUE_H

#include <windows.h>
#include <string>
#include <vector>

// Opens the Install Queue window (or brings it to the front). The queue's contents are
// kept while xSpec32 runs, even if the window is closed.
void InstallQueue_Show(HWND owner);

// The window while it's open, else NULL (the message loop needs it for Tab key handling).
HWND InstallQueue_Window();

// Adds a driver item (a device + an .inf or folder) and shows the queue window.
// Returns false (after telling the user) if the queue is running.
bool InstallQueue_AddDriver(HWND owner, const std::wstring& device, const std::vector<std::wstring>& hardwareIds,
                            const std::vector<std::wstring>& compatibleIds, const std::wstring& infOrFolder);

#endif
