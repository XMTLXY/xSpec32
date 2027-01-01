// os_version.h - the real Windows version (RtlGetVersion) and bitness.

#ifndef OS_VERSION_H
#define OS_VERSION_H

#include <windows.h>
#include <string>

struct OsVersion {
    bool valid;
    DWORD major;
    DWORD minor;
    DWORD build;
    std::wstring servicePack;   // e.g. "Service Pack 3", or "" if none
    BYTE productType;           // VER_NT_WORKSTATION, VER_NT_SERVER or VER_NT_DOMAIN_CONTROLLER
};

// Uses ntdll!RtlGetVersion (loaded at runtime), which, unlike GetVersionEx,
// isn't capped at 6.2 on Windows 8.1+. Falls back to GetVersionExW.
OsVersion GetRealOsVersion();

// True if this is 64-bit Windows (we're a 32-bit process running under WOW64).
bool Is64BitWindows();

#endif
