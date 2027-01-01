// gui_about.h - "About" view: Windows logo + basic system summary, like winver /
// "View basic information about your computer".

#ifndef GUI_ABOUT_H
#define GUI_ABOUT_H

#include <windows.h>

struct ScanResult;

bool AboutPanel_Register();
HWND AboutPanel_Create(HWND parent);
void AboutPanel_SetScan(HWND panel, const ScanResult& r);   // fills in the hardware rows

#endif
