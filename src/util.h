// util.h - small string, formatting, file and registry helpers.

#ifndef UTIL_H
#define UTIL_H

#include <windows.h>
#include <string>
#include <vector>

std::wstring Trim(const std::wstring& s);
std::wstring OrUnknown(const std::wstring& s);            // trimmed, or "Unknown" if blank
std::wstring Pick(const std::wstring& a, const std::wstring& b); // first non-blank (trimmed)
bool StartsWithNoCase(const std::wstring& s, const wchar_t* prefix);
bool EqualNoCase(const std::wstring& a, const std::wstring& b);
std::vector<std::wstring> SplitList(const std::wstring& s, wchar_t sep); // trimmed, blanks dropped

std::wstring UIntToStr(unsigned long long v);
bool ParseUInt(const std::wstring& s, unsigned long long* out);

std::wstring FormatBytesBinary(unsigned long long bytes);  // RAM/VRAM: "512 MB", "7.9 GB"
std::wstring FormatBytesDecimal(unsigned long long bytes); // disks:    "500.1 GB", "2 TB"

std::string  WideToUtf8(const std::wstring& s);
std::wstring Utf8ToWide(const std::string& s);

std::wstring FormatDate(const SYSTEMTIME& st);   // "YYYY-MM-DD"
std::wstring NowDateTime();                      // "YYYY-MM-DD HH:MM:SS", local time
std::wstring TodayDate();                        // "YYYY-MM-DD", local time

std::wstring GetExeDir();
// The portable folder's top level: the parent of GetExeDir() when the exe sits in a folder
// named "App" (xSpec32\App\xSpec32.exe), otherwise GetExeDir() itself.
// "Device List" and "Drivers" live here.
std::wstring GetAppRoot();
std::wstring ErrorText(DWORD err);
bool FileExists(const std::wstring& path);
bool DirExists(const std::wstring& path);
bool ReadFileAll(const std::wstring& path, std::string* data, std::wstring* err);
bool WriteFileAll(const std::wstring& path, const std::string& data, std::wstring* err);

// Reads from the 64-bit registry view on 64-bit Windows. Returns "" if missing.
std::wstring RegReadString(HKEY root, const wchar_t* subkey, const wchar_t* name);
bool RegReadDword(HKEY root, const wchar_t* subkey, const wchar_t* name, DWORD* out);
bool RegReadQword(HKEY root, const wchar_t* subkey, const wchar_t* name, unsigned long long* out);

#endif
