// os_version.cpp - the real Windows version (RtlGetVersion) and bitness.

#include "os_version.h"

typedef LONG (WINAPI *RtlGetVersionFn)(OSVERSIONINFOW*);
typedef BOOL (WINAPI *IsWow64ProcessFn)(HANDLE, PBOOL);

OsVersion GetRealOsVersion()
{
    OsVersion v;
    v.valid = false;
    v.major = v.minor = v.build = 0;
    v.productType = VER_NT_WORKSTATION;

    // The EX struct also gives wProductType (workstation vs server).
    OSVERSIONINFOEXW vi;
    ZeroMemory(&vi, sizeof(vi));
    vi.dwOSVersionInfoSize = sizeof(vi);

    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    RtlGetVersionFn rtlGetVersion =
        ntdll ? (RtlGetVersionFn)(void*)GetProcAddress(ntdll, "RtlGetVersion") : NULL;
    if (rtlGetVersion && rtlGetVersion((OSVERSIONINFOW*)&vi) == 0) {
        v.valid = true;
    } else {
        ZeroMemory(&vi, sizeof(vi));
        vi.dwOSVersionInfoSize = sizeof(vi);
        v.valid = GetVersionExW((OSVERSIONINFOW*)&vi) != FALSE;
    }

    if (v.valid) {
        v.major = vi.dwMajorVersion;
        v.minor = vi.dwMinorVersion;
        v.build = vi.dwBuildNumber & 0xFFFF;
        v.servicePack = vi.szCSDVersion;
        if (vi.wProductType) v.productType = vi.wProductType;
    }
    return v;
}

bool Is64BitWindows()
{
    static int cached = -1;
    if (cached < 0) {
        BOOL wow64 = FALSE;
        HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
        IsWow64ProcessFn isWow64 = k32 ? (IsWow64ProcessFn)(void*)GetProcAddress(k32, "IsWow64Process") : NULL;
        if (!isWow64 || !isWow64(GetCurrentProcess(), &wow64)) wow64 = FALSE;
        cached = wow64 ? 1 : 0;
    }
    return cached == 1;
}
