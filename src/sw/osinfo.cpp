#include "osinfo.h"
#include "util.h"

namespace sw {

const wchar_t* const kOsIds[kOsCount] = { L"xp", L"vista", L"7", L"8", L"8.1", L"10", L"11" };
const wchar_t* const kOsNames[kOsCount] = { L"XP", L"Vista", L"7", L"8", L"8.1", L"10", L"11" };

typedef LONG (WINAPI *RtlGetVersionFn)(OSVERSIONINFOEXW*);

static void GetRealVersion(DWORD& major, DWORD& minor, DWORD& build)
{
    OSVERSIONINFOEXW vi;
    ZeroMemory(&vi, sizeof vi);
    vi.dwOSVersionInfoSize = sizeof vi;
    // GetVersionEx lies on Windows 8.1+, RtlGetVersion does not (and exists on XP).
    RtlGetVersionFn fn = (RtlGetVersionFn)(void*)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
    if (!fn || fn(&vi) != 0) {
        ZeroMemory(&vi, sizeof vi);
        vi.dwOSVersionInfoSize = sizeof(OSVERSIONINFOW);
        GetVersionExW((OSVERSIONINFOW*)&vi);
    }
    major = vi.dwMajorVersion;
    minor = vi.dwMinorVersion;
    build = vi.dwBuildNumber;
}

std::wstring DetectOsId()
{
    DWORD major, minor, build;
    GetRealVersion(major, minor, build);
    if (major < 6) return L"xp";  // 5.1 = XP, 5.2 = XP x64 / Server 2003
    if (major == 6) {
        if (minor == 0) return L"vista";
        if (minor == 1) return L"7";
        if (minor == 2) return L"8";
        return L"8.1";
    }
    if (major == 10 && build < 22000) return L"10";
    return L"11";
}

std::wstring DetectArch()
{
    SYSTEM_INFO si;
    ZeroMemory(&si, sizeof si);
    GetNativeSystemInfo(&si);
    switch (si.wProcessorArchitecture) {
    case PROCESSOR_ARCHITECTURE_AMD64:
    case PROCESSOR_ARCHITECTURE_IA64:
    case 12: /* PROCESSOR_ARCHITECTURE_ARM64: runs x64 programs on Windows 11 */
        return L"x64";
    default:
        return L"x86";
    }
}

bool IsVistaOrLater()
{
    DWORD major, minor, build;
    GetRealVersion(major, minor, build);
    return major >= 6;
}

int OsIndex(const std::wstring& id)
{
    for (int i = 0; i < kOsCount; ++i)
        if (id == kOsIds[i]) return i;
    return -1;
}

std::wstring OsDisplayName(const std::wstring& id)
{
    int i = OsIndex(id);
    return i >= 0 ? std::wstring(L"Windows ") + kOsNames[i] : id;
}

std::wstring ArchDisplayName(const std::wstring& arch)
{
    if (arch == L"x86") return L"32-bit";
    if (arch == L"x64") return L"64-bit";
    return arch;
}

std::wstring OsListSummary(const std::vector<std::wstring>& os)
{
    if (os.empty()) return L"All";
    std::vector<std::wstring> parts;
    for (int i = 0; i < kOsCount; ++i)
        for (size_t j = 0; j < os.size(); ++j)
            if (os[j] == kOsIds[i]) { parts.push_back(kOsNames[i]); break; }
    for (size_t j = 0; j < os.size(); ++j)
        if (OsIndex(os[j]) < 0) parts.push_back(os[j]);
    return JoinStrings(parts, L", ");
}

std::wstring ArchListSummary(const std::vector<std::wstring>& arch)
{
    bool x86 = false, x64 = false;
    for (size_t i = 0; i < arch.size(); ++i) {
        if (arch[i] == L"x86") x86 = true;
        else if (arch[i] == L"x64") x64 = true;
    }
    if (arch.empty() || (x86 && x64)) return L"Any";
    if (x86) return L"32-bit";
    if (x64) return L"64-bit";
    return JoinStrings(arch, L", ");
}

std::wstring NormalizeOsId(const std::wstring& in)
{
    std::wstring s = ToLower(Trim(in));
    if (s.compare(0, 8, L"windows ") == 0) s = s.substr(8);
    else if (s.compare(0, 7, L"windows") == 0) s = s.substr(7);
    else if (s.compare(0, 3, L"win") == 0) s = s.substr(3);
    s = Trim(s);
    if (s == L"all" || s == L"any" || s == L"*") return L"all";
    if (s == L"81") return L"8.1";
    return s;
}

std::wstring NormalizeArch(const std::wstring& in)
{
    std::wstring s = ToLower(Trim(in));
    if (s == L"x86" || s == L"32" || s == L"32-bit" || s == L"32bit" || s == L"i386" || s == L"i686" || s == L"win32")
        return L"x86";
    if (s == L"x64" || s == L"64" || s == L"64-bit" || s == L"64bit" || s == L"amd64" || s == L"x86_64" || s == L"win64")
        return L"x64";
    if (s == L"all" || s == L"any" || s == L"*") return L"all";
    return s;
}

} // namespace sw
