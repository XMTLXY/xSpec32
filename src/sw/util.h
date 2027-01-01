#pragma once
#include "common.h"

namespace sw {

std::wstring Utf8ToWide(const std::string& s);
std::string WideToUtf8(const std::wstring& s);
std::wstring ToLower(std::wstring s);
std::wstring Trim(const std::wstring& s);
std::string TrimA(const std::string& s);
bool StartsWithI(const std::wstring& s, const std::wstring& prefix);
std::string I64ToStr(long long v);
std::wstring I64ToWStr(long long v);
std::wstring Fmt(const wchar_t* fmt, ...);
std::wstring FormatSize(long long bytes);

std::wstring GetExeDir();
std::wstring PathJoin(const std::wstring& a, const std::wstring& b);
std::wstring PathDir(const std::wstring& p);
std::wstring PathFileName(const std::wstring& p);
std::wstring PathExt(const std::wstring& p);  // lower case, including the dot
std::wstring MakeRelativeToExe(const std::wstring& p);
std::wstring ResolveFromExe(const std::wstring& p);
bool FileExists(const std::wstring& p);
bool DirExists(const std::wstring& p);
bool EnsureDir(const std::wstring& p);
long long GetFileSize64(const std::wstring& p);  // -1 if missing
bool ReadWholeFile(const std::wstring& p, std::string& out, std::wstring& err);

std::wstring SanitizeFileName(const std::wstring& s);
std::wstring FileNameFromUrl(const std::wstring& url);
std::vector<std::wstring> SplitLines(const std::wstring& s);
std::wstring JoinStrings(const std::vector<std::wstring>& v, const wchar_t* sep);
std::wstring ToCrLf(const std::wstring& s);
std::wstring FromCrLf(const std::wstring& s);

std::wstring GetWndText(HWND h);
std::wstring GetDlgText(HWND dlg, int id);

std::wstring BytesToHex(const unsigned char* p, size_t n);
std::wstring NormalizeHash(const std::wstring& s);
bool IsValidSha256(const std::wstring& s);

// Progress callback: return false to abort.
typedef bool (*HashProgressFn)(void* ctx, long long done);
// Returns 1 on success, 0 on read error, -2 if aborted.
int HashFileSha256(const std::wstring& path, std::wstring& hex, HashProgressFn fn, void* ctx);

std::wstring NewId();
std::wstring LastErrorText(DWORD err);

extern "C" int sm_random(void* buf, size_t len);

} // namespace sw
