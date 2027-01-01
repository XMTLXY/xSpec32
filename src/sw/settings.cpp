#include "settings.h"
#include "util.h"

namespace sw {

static std::wstring IniPath() { return PathJoin(GetExeDir(), L"xSpec32.ini"); }

static std::wstring ReadStr(const std::wstring& ini, const wchar_t* key)
{
    wchar_t buf[2048];
    GetPrivateProfileStringW(L"Software", key, L"", buf, 2048, ini.c_str());
    return buf;
}

static int ReadInt(const std::wstring& ini, const wchar_t* key, int def)
{
    return (int)GetPrivateProfileIntW(L"Software", key, def, ini.c_str());
}

static void WriteStr(const std::wstring& ini, const wchar_t* key, const std::wstring& v)
{
    WritePrivateProfileStringW(L"Software", key, v.c_str(), ini.c_str());
}

void Settings::Load()
{
    std::wstring ini = IniPath();
    downloadFolder = ReadStr(ini, L"DownloadFolder");
    insecure = ReadInt(ini, L"AllowInvalidCertificates", 0) != 0;
    onlyCompatible = ReadInt(ini, L"OnlyCompatible", 0) != 0;
    askVersion = ReadInt(ini, L"AskVersion", 1) != 0;
    viewMode = ReadInt(ini, L"ViewMode", 0) == 1 ? 1 : 0;
    target = ReadInt(ini, L"Target", 0);
}

// Best effort: on a read-only drive the settings just aren't remembered.
void Settings::Save() const
{
    std::wstring ini = IniPath();
    WriteStr(ini, L"DownloadFolder", downloadFolder);
    WriteStr(ini, L"AllowInvalidCertificates", insecure ? L"1" : L"0");
    WriteStr(ini, L"OnlyCompatible", onlyCompatible ? L"1" : L"0");
    WriteStr(ini, L"AskVersion", askVersion ? L"1" : L"0");
    WriteStr(ini, L"ViewMode", viewMode == 1 ? L"1" : L"0");
    WriteStr(ini, L"Target", I64ToWStr(target));
}

} // namespace sw
