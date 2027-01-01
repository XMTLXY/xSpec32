// Common includes. _WIN32_WINNT / WINVER are set to 0x0501 (Windows XP) on the
// compiler command line so no Vista+ API can be used by accident.
#pragma once
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <commctrl.h>
#include <string>
#include <vector>
#include "sw_resource.h"
