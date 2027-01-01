// gui_scan.h - "Scan This PC" view: current machine's specs, category, nickname, Save.

#ifndef GUI_SCAN_H
#define GUI_SCAN_H

#include <windows.h>

bool ScanPanel_Register();
HWND ScanPanel_Create(HWND parent);
void ScanPanel_RefreshCategories(HWND panel);   // folders may have changed in the browse view

#endif
