// driver_install_core.cpp - the part of driver installation that runs in the elevated job
// process (xSpec32.exe on 32-bit Windows, xSpec32Drv64.exe on 64-bit Windows).
// Only kernel32/advapi32/shell32 functions that exist on XP, plus newdev.dll at runtime.

#include <windows.h>
#include <shellapi.h>
#include <cfgmgr32.h>
#include <wchar.h>
#include <string>
#include "driver_install_core.h"

#ifndef INSTALLFLAG_FORCE
#define INSTALLFLAG_FORCE 0x00000001
#endif
#ifndef ERROR_SUCCESS_REBOOT_REQUIRED
#define ERROR_SUCCESS_REBOOT_REQUIRED 3010
#endif

namespace {

typedef BOOL (WINAPI *UpdateDriverFn)(HWND, LPCWSTR, LPCWSTR, DWORD, PBOOL);
typedef BOOL (WINAPI *IsWow64ProcessFn)(HANDLE, PBOOL);
typedef BOOL (WINAPI *RtlGetVersionFn)(OSVERSIONINFOW*);

std::wstring SystemDir()
{
    wchar_t buf[MAX_PATH];
    UINT n = GetSystemDirectoryW(buf, MAX_PATH);
    return (n > 0 && n < MAX_PATH) ? std::wstring(buf, n) : std::wstring(L"C:\\Windows\\System32");
}

bool IsWow64()
{
    BOOL wow = FALSE;
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    IsWow64ProcessFn fn = k32 ? (IsWow64ProcessFn)(void*)GetProcAddress(k32, "IsWow64Process") : NULL;
    return fn && fn(GetCurrentProcess(), &wow) && wow;
}

DWORD WindowsMajorVersion()
{
    OSVERSIONINFOW vi;
    ZeroMemory(&vi, sizeof(vi));
    vi.dwOSVersionInfoSize = sizeof(vi);
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    RtlGetVersionFn fn = nt ? (RtlGetVersionFn)(void*)GetProcAddress(nt, "RtlGetVersion") : NULL;
    if (fn && fn(&vi) == 0) return vi.dwMajorVersion;
    return GetVersionExW(&vi) ? vi.dwMajorVersion : 5;
}

} // namespace

DWORD InstallInfForHardwareId(const wchar_t* hardwareId, const wchar_t* infPath, bool force)
{
    // Full path, so a newdev.dll sitting next to the exe on a USB stick is never loaded.
    HMODULE newdev = LoadLibraryW((SystemDir() + L"\\newdev.dll").c_str());
    if (!newdev) return GetLastError() ? GetLastError() : ERROR_MOD_NOT_FOUND;
    UpdateDriverFn update = (UpdateDriverFn)(void*)GetProcAddress(newdev, "UpdateDriverForPlugAndPlayDevicesW");
    if (!update) {
        FreeLibrary(newdev);
        return ERROR_PROC_NOT_FOUND;
    }
    BOOL reboot = FALSE;
    BOOL ok = update(NULL, hardwareId, infPath, force ? INSTALLFLAG_FORCE : 0, &reboot);
    DWORD err = ok ? 0 : GetLastError();
    FreeLibrary(newdev);
    if (!ok) return err ? err : ERROR_GEN_FAILURE;
    return reboot ? ERROR_SUCCESS_REBOOT_REQUIRED : 0;
}

DWORD InstallInfWithPnputil(const wchar_t* infPath)
{
    wchar_t win[MAX_PATH];
    UINT n = GetSystemWindowsDirectoryW(win, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return ERROR_PATH_NOT_FOUND;
    // A 32-bit process on 64-bit Windows only reaches the real System32 through "Sysnative".
    std::wstring exe = std::wstring(win) + (IsWow64() ? L"\\Sysnative\\pnputil.exe" : L"\\System32\\pnputil.exe");
    std::wstring cmd = L"\"" + exe + L"\" ";
    if (WindowsMajorVersion() >= 10) cmd += L"/add-driver \"" + std::wstring(infPath) + L"\" /install";
    else cmd += L"-i -a \"" + std::wstring(infPath) + L"\"";

    STARTUPINFOW si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi;
    std::wstring mutableCmd = cmd;
    if (!CreateProcessW(exe.c_str(), &mutableCmd[0], NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
        return GetLastError() ? GetLastError() : ERROR_GEN_FAILURE;
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = ERROR_GEN_FAILURE;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code;
}

std::wstring NativeCmdPath()
{
    wchar_t win[MAX_PATH];
    UINT n = GetSystemWindowsDirectoryW(win, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return SystemDir() + L"\\cmd.exe";
    // A 32-bit process on 64-bit Windows would get the 32-bit cmd.exe from SysWOW64, where
    // 64-bit-only tools like pnputil.exe don't exist. "Sysnative" reaches the real System32
    // (Vista+; XP x64 only with hotfix KB942589, otherwise we fall back to System32).
    if (IsWow64()) {
        std::wstring native = std::wstring(win) + L"\\Sysnative\\cmd.exe";
        if (GetFileAttributesW(native.c_str()) != INVALID_FILE_ATTRIBUTES) return native;
    }
    return std::wstring(win) + L"\\System32\\cmd.exe";
}

// --run-batch <cmd.exe parameters>: the rest of our command line, passed on unchanged.
DWORD RunBatchJob(const wchar_t* params)
{
    std::wstring exe = NativeCmdPath();
    std::wstring cmd = L"\"" + exe + L"\" " + params;
    STARTUPINFOW si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi;
    // Its own console window, so the batch file's output can be followed.
    if (!CreateProcessW(exe.c_str(), &cmd[0], NULL, NULL, FALSE, CREATE_NEW_CONSOLE, NULL, NULL, &si, &pi))
        return GetLastError() ? GetLastError() : ERROR_GEN_FAILURE;
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = ERROR_GEN_FAILURE;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code;
}

DWORD RescanDevices()
{
    DEVINST root = 0;
    CONFIGRET cr = CM_Locate_DevNodeW(&root, NULL, CM_LOCATE_DEVNODE_NORMAL);
    if (cr == CR_SUCCESS) cr = CM_Reenumerate_DevNode(root, CM_REENUMERATE_SYNCHRONOUS);
    return cr;
}

std::wstring WinsatPath()
{
    wchar_t win[MAX_PATH];
    UINT n = GetSystemWindowsDirectoryW(win, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return std::wstring();
    std::wstring exe = std::wstring(win) + (IsWow64() ? L"\\Sysnative\\winsat.exe" : L"\\System32\\winsat.exe");
    return GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES ? std::wstring() : exe;
}

DWORD RunWinsatFormal()
{
    std::wstring exe = WinsatPath();
    if (exe.empty()) return ERROR_FILE_NOT_FOUND;
    std::wstring cmd = L"\"" + exe + L"\" formal";
    STARTUPINFOW si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe.c_str(), &cmd[0], NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
        return GetLastError() ? GetLastError() : ERROR_GEN_FAILURE;
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = ERROR_GEN_FAILURE;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code;
}

bool RunDriverJobFromCommandLine(int* exitCode)
{
    // --run-batch takes the rest of the raw command line as cmd.exe's parameters (re-quoting
    // through argv would break the batch file's own quotes).
    const wchar_t* raw = GetCommandLineW();
    const wchar_t* flag = wcsstr(raw, L" --run-batch ");
    if (flag) {
        *exitCode = (int)RunBatchJob(flag + 13);
        return true;
    }
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return false;
    bool handled = false;
    if (argc >= 4 && lstrcmpiW(argv[1], L"--install-inf") == 0) {
        bool force = argc >= 5 && lstrcmpiW(argv[4], L"--force") == 0;
        *exitCode = (int)InstallInfForHardwareId(argv[2], argv[3], force);
        handled = true;
    } else if (argc >= 3 && lstrcmpiW(argv[1], L"--pnputil") == 0) {
        *exitCode = (int)InstallInfWithPnputil(argv[2]);
        handled = true;
    } else if (argc >= 2 && lstrcmpiW(argv[1], L"--rescan") == 0) {
        *exitCode = (int)RescanDevices();
        handled = true;
    } else if (argc >= 2 && lstrcmpiW(argv[1], L"--winsat") == 0) {
        *exitCode = (int)RunWinsatFormal();
        handled = true;
    }
    LocalFree(argv);
    return handled;
}
