// gui_drivers.h - "Drivers" view: Device Manager-style tree of devices and their drivers.

#ifndef GUI_DRIVERS_H
#define GUI_DRIVERS_H

#include <windows.h>

bool DriversPanel_Register();
HWND DriversPanel_Create(HWND parent);
void DriversPanel_OnShow(HWND panel);   // loads the device list the first time the tab is opened

#endif
