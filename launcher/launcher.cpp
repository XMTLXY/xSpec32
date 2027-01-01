// launcher.cpp - the top-level xSpec32.exe in the portable folder ("the shortcut").
//
//   xSpec32\xSpec32.exe        <- this launcher
//   xSpec32\App\xSpec32.exe    <- the real program
//
// A Windows .lnk shortcut stores an absolute path, which breaks when the USB stick gets
// another drive letter; this finds App\xSpec32.exe next to itself instead and starts it.

#include <windows.h>
#include <string>

static std::wstring ExeDir()
{
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(NULL, buf, MAX_PATH * 2);
    if (n == 0 || n >= MAX_PATH * 2) return L".";
    std::wstring p(buf, n);
    size_t pos = p.find_last_of(L"\\/");
    return pos == std::wstring::npos ? std::wstring(L".") : p.substr(0, pos);
}

// Our own command line minus the program name, so arguments are passed on unchanged.
static const wchar_t* ArgsAfterProgramName()
{
    const wchar_t* p = GetCommandLineW();
    if (*p == L'"') {
        ++p;
        while (*p && *p != L'"') ++p;
        if (*p) ++p;
    } else {
        while (*p && *p != L' ' && *p != L'\t') ++p;
    }
    while (*p == L' ' || *p == L'\t') ++p;
    return p;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int)
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);

    std::wstring appDir = ExeDir() + L"\\App";
    std::wstring target = appDir + L"\\xSpec32.exe";
    if (GetFileAttributesW(target.c_str()) == INVALID_FILE_ATTRIBUTES) {
        MessageBoxW(NULL,
                    (L"xSpec32's program files are missing:\n\n" + target +
                     L"\n\nKeep the \"App\" folder next to this xSpec32.exe (download xSpec32 again if it's gone).").c_str(),
                    L"xSpec32", MB_ICONERROR);
        return 1;
    }

    std::wstring cmd = L"\"" + target + L"\"";
    const wchar_t* args = ArgsAfterProgramName();
    if (*args) cmd += std::wstring(L" ") + args;

    STARTUPINFOW si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    GetStartupInfoW(&si);   // pass on how we were asked to show (normal, minimised, ...)
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(target.c_str(), &cmd[0], NULL, NULL, FALSE, 0, NULL, appDir.c_str(), &si, &pi)) {
        DWORD err = GetLastError();
        wchar_t code[16];
        wsprintfW(code, L"%lu", err);
        MessageBoxW(NULL, (L"xSpec32 couldn't be started (error " + std::wstring(code) + L").\n\n" + target).c_str(),
                    L"xSpec32", MB_ICONERROR);
        return 1;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}
