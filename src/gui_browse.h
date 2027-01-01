// gui_browse.h - "Saved Devices" view: Device List tree, spec viewer, folder/device management.

#ifndef GUI_BROWSE_H
#define GUI_BROWSE_H

#include <windows.h>

bool BrowsePanel_Register();
HWND BrowsePanel_Create(HWND parent);
void BrowsePanel_Refresh(HWND panel);   // re-reads the disk, keeping the selection
// This PC's scan: its saved device is marked "(This PC)" (and selected after the first scan),
// and Update Specs... uses it.
struct ScanResult;
void BrowsePanel_SetScan(HWND panel, const ScanResult& r);

// The trees' in-place rename box (devices/folders or notes/note folders), or NULL. The message loop must not run
// IsDialogMessage on it, or Enter/Escape never reach it.
HWND BrowsePanel_LabelEdit();

#endif
