// xspec32drv64.cpp - xSpec32Drv64.exe: the 64-bit driver-install helper (EXPERIMENTAL).
//
// A 32-bit process can't install drivers on 64-bit Windows (ERROR_IN_WOW64), so on 64-bit
// Windows xSpec32.exe launches this, elevated, from the same folder. It takes the same job
// command lines as xSpec32.exe (see src\driver_install_core.h) and returns the result as its
// exit code. Built x86_64 by build.bat when MINGW64_BIN is set.

#include <windows.h>
#include "../src/driver_install_core.h"

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int)
{
    int exitCode = 0;
    if (RunDriverJobFromCommandLine(&exitCode)) return exitCode;
    MessageBoxW(NULL, L"xSpec32Drv64.exe is a helper for xSpec32 and isn't meant to be run on its own.",
                L"xSpec32", MB_ICONINFORMATION);
    return ERROR_INVALID_PARAMETER;
}
