#pragma once
#include "common.h"

namespace sw {

const int kOsCount = 7;
extern const wchar_t* const kOsIds[kOsCount];    // "xp", "vista", "7", "8", "8.1", "10", "11"
extern const wchar_t* const kOsNames[kOsCount];  // "XP", "Vista", "7", ...

std::wstring DetectOsId();
std::wstring DetectArch();  // "x86" or "x64"
bool IsVistaOrLater();
int OsIndex(const std::wstring& id);
std::wstring OsDisplayName(const std::wstring& id);      // "Windows 7"
std::wstring ArchDisplayName(const std::wstring& arch);  // "64-bit"
std::wstring OsListSummary(const std::vector<std::wstring>& os);
std::wstring ArchListSummary(const std::vector<std::wstring>& arch);
std::wstring NormalizeOsId(const std::wstring& s);
std::wstring NormalizeArch(const std::wstring& s);

} // namespace sw
