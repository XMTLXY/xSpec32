// driver_install_core.h - the part of driver installation that runs in the elevated
// "job" process: either xSpec32.exe itself (32-bit Windows) or xSpec32Drv64.exe (64-bit
// Windows). Kept free of the rest of the app so the 64-bit helper can be built from it.
//
// Job command lines (exit code = result, see below):
//   --install-inf "<hardware id>" "<inf path>" [--force]
//   --pnputil "<inf path>"
//   --rescan
//   --winsat                 (Experience Index: runs "winsat formal")
//   --run-batch <params>     (Install Queue: elevated batch file; runs the native cmd.exe with
//                             the rest of the command line, returns cmd's exit code)
//
// Exit codes: 0 = done, 3010 = done but a restart is needed, anything else = a Win32 /
// SetupAPI error code (e.g. 0xE000020B ERROR_NO_SUCH_DEVINST, 1223 cancelled).
// --rescan returns a CONFIGRET instead (0 = CR_SUCCESS).

#ifndef DRIVER_INSTALL_CORE_H
#define DRIVER_INSTALL_CORE_H

#include <windows.h>
#include <string>

// UpdateDriverForPlugAndPlayDevicesW (newdev.dll, loaded at runtime).
DWORD InstallInfForHardwareId(const wchar_t* hardwareId, const wchar_t* infPath, bool force);

// pnputil from the real System32 (via Sysnative when we're a 32-bit process on 64-bit
// Windows). Uses "/add-driver ... /install" on Windows 10+, "-i -a" before that.
DWORD InstallInfWithPnputil(const wchar_t* infPath);

// "Scan for hardware changes" (re-enumerates from the root device). Returns a CONFIGRET;
// CR_ACCESS_DENIED (0x33) without admin rights on Vista+.
DWORD RescanDevices();

// Full path of winsat.exe in the real System32 (via Sysnative from a 32-bit process on
// 64-bit Windows), or "" if this Windows doesn't have it (XP, some Server/N editions).
std::wstring WinsatPath();

// Runs "winsat formal" hidden and returns winsat's exit code (0 = assessment completed).
// Needs admin rights; laptops must be on mains power.
DWORD RunWinsatFormal();

// The 64-bit cmd.exe on 64-bit Windows (via Sysnative from a 32-bit process), else System32's.
std::wstring NativeCmdPath();

// --run-batch: runs NativeCmdPath() with `params` in a new console window, returns its exit code.
DWORD RunBatchJob(const wchar_t* params);

// If this process was started as a job, runs it and returns true with *exitCode set.
bool RunDriverJobFromCommandLine(int* exitCode);

#endif
