// util.cpp - small string, formatting, file and registry helpers.

#include "util.h"
#include "app.h"
#include "os_version.h"

#ifndef KEY_WOW64_64KEY
#define KEY_WOW64_64KEY 0x0100
#endif

void SpecItem::Add(const std::wstring& key, const std::wstring& value)
{
    keys.push_back(key);
    values.push_back(OrUnknown(value));
}

static bool IsBlank(wchar_t c)
{
    return c <= L' ' || c == 0x00A0;
}

std::wstring Trim(const std::wstring& s)
{
    size_t b = 0, e = s.size();
    while (b < e && IsBlank(s[b])) ++b;
    while (e > b && IsBlank(s[e - 1])) --e;
    return s.substr(b, e - b);
}

std::wstring OrUnknown(const std::wstring& s)
{
    std::wstring t = Trim(s);
    return t.empty() ? std::wstring(L"Unknown") : t;
}

std::wstring Pick(const std::wstring& a, const std::wstring& b)
{
    std::wstring t = Trim(a);
    return t.empty() ? Trim(b) : t;
}

bool StartsWithNoCase(const std::wstring& s, const wchar_t* prefix)
{
    size_t n = lstrlenW(prefix);
    if (s.size() < n) return false;
    return CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, s.c_str(), (int)n, prefix, (int)n) == CSTR_EQUAL;
}

bool EqualNoCase(const std::wstring& a, const std::wstring& b)
{
    return lstrcmpiW(a.c_str(), b.c_str()) == 0;
}

std::vector<std::wstring> SplitList(const std::wstring& s, wchar_t sep)
{
    std::vector<std::wstring> out;
    size_t start = 0;
    for (;;) {
        size_t pos = s.find(sep, start);
        std::wstring part = Trim(s.substr(start, pos == std::wstring::npos ? std::wstring::npos : pos - start));
        if (!part.empty()) out.push_back(part);
        if (pos == std::wstring::npos) break;
        start = pos + 1;
    }
    return out;
}

std::wstring UIntToStr(unsigned long long v)
{
    wchar_t buf[24];
    int i = 23;
    buf[i] = 0;
    do {
        buf[--i] = (wchar_t)(L'0' + (v % 10));
        v /= 10;
    } while (v);
    return std::wstring(buf + i);
}

bool ParseUInt(const std::wstring& s, unsigned long long* out)
{
    std::wstring t = Trim(s);
    if (t.empty() || t.size() > 20) return false;
    unsigned long long v = 0;
    for (size_t i = 0; i < t.size(); ++i) {
        if (t[i] < L'0' || t[i] > L'9') return false;
        v = v * 10 + (t[i] - L'0');
    }
    *out = v;
    return true;
}

// num/den rounded to one decimal place; the ".0" is dropped.
static std::wstring OneDecimal(unsigned long long num, unsigned long long den)
{
    unsigned long long tenths = (num * 10 + den / 2) / den;
    std::wstring s = UIntToStr(tenths / 10);
    if (tenths % 10) {
        s += L'.';
        s += (wchar_t)(L'0' + tenths % 10);
    }
    return s;
}

std::wstring FormatBytesBinary(unsigned long long bytes)
{
    const unsigned long long MB = 1024ULL * 1024, GB = MB * 1024;
    if (bytes >= GB) return OneDecimal(bytes, GB) + L" GB";
    return UIntToStr((bytes + MB / 2) / MB) + L" MB";
}

std::wstring FormatBytesDecimal(unsigned long long bytes)
{
    const unsigned long long MB = 1000000ULL, GB = MB * 1000, TB = GB * 1000;
    if (bytes >= TB) return OneDecimal(bytes, TB) + L" TB";
    if (bytes >= GB) return OneDecimal(bytes, GB) + L" GB";
    return UIntToStr((bytes + MB / 2) / MB) + L" MB";
}

std::string WideToUtf8(const std::wstring& s)
{
    if (s.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), NULL, 0, NULL, NULL);
    if (n <= 0) return std::string();
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), &out[0], n, NULL, NULL);
    return out;
}

std::wstring Utf8ToWide(const std::string& s)
{
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), NULL, 0);
    if (n <= 0) return std::wstring();
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &out[0], n);
    return out;
}

static void Append2(std::wstring& s, unsigned v)
{
    s += (wchar_t)(L'0' + (v / 10) % 10);
    s += (wchar_t)(L'0' + v % 10);
}

std::wstring FormatDate(const SYSTEMTIME& st)
{
    std::wstring s = UIntToStr(st.wYear);
    s += L'-';
    Append2(s, st.wMonth);
    s += L'-';
    Append2(s, st.wDay);
    return s;
}

std::wstring NowDateTime()
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    std::wstring s = FormatDate(st);
    s += L' ';
    Append2(s, st.wHour);
    s += L':';
    Append2(s, st.wMinute);
    s += L':';
    Append2(s, st.wSecond);
    return s;
}

std::wstring TodayDate()
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    return FormatDate(st);
}

std::wstring GetExeDir()
{
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(NULL, buf, sizeof(buf) / sizeof(buf[0]));
    if (n == 0 || n >= sizeof(buf) / sizeof(buf[0])) return L".";
    std::wstring p(buf, n);
    size_t pos = p.find_last_of(L"\\/");
    return pos == std::wstring::npos ? std::wstring(L".") : p.substr(0, pos);
}

std::wstring GetAppRoot()
{
    std::wstring dir = GetExeDir();
    size_t pos = dir.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return dir;
    if (!EqualNoCase(dir.substr(pos + 1), L"App")) return dir;
    return dir.substr(0, pos);   // "E:\App" -> "E:" works too ("E:\Device List")
}

std::wstring ErrorText(DWORD err)
{
    wchar_t* msg = NULL;
    DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                             NULL, err, 0, (LPWSTR)&msg, 0, NULL);
    std::wstring s = (n && msg) ? Trim(msg) : std::wstring(L"Unknown error");
    if (msg) LocalFree(msg);
    return s + L" (error " + UIntToStr(err) + L")";
}

bool FileExists(const std::wstring& path)
{
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

bool DirExists(const std::wstring& path)
{
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

bool ReadFileAll(const std::wstring& path, std::string* data, std::wstring* err)
{
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        *err = ErrorText(GetLastError());
        return false;
    }
    DWORD size = GetFileSize(f, NULL);
    if (size == INVALID_FILE_SIZE || size > 16 * 1024 * 1024) {
        CloseHandle(f);
        *err = L"The file is too large or its size can't be read.";
        return false;
    }
    data->assign(size, '\0');
    DWORD got = 0;
    BOOL ok = size == 0 || ReadFile(f, &(*data)[0], size, &got, NULL);
    DWORD e = GetLastError();
    CloseHandle(f);
    if (!ok || got != size) {
        *err = ok ? std::wstring(L"The file could not be read completely.") : ErrorText(e);
        return false;
    }
    return true;
}

// Writes to "<path>.tmp" first and then replaces the target, so an unplugged
// USB stick never leaves a half-written device file behind.
bool WriteFileAll(const std::wstring& path, const std::string& data, std::wstring* err)
{
    std::wstring tmp = path + L".tmp";
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        *err = ErrorText(GetLastError());
        return false;
    }
    DWORD written = 0;
    BOOL ok = data.empty() || WriteFile(f, data.data(), (DWORD)data.size(), &written, NULL);
    DWORD e = GetLastError();
    if (ok && !FlushFileBuffers(f)) {
        ok = FALSE;
        e = GetLastError();
    }
    CloseHandle(f);
    if (!ok || written != data.size()) {
        DeleteFileW(tmp.c_str());
        *err = ok ? std::wstring(L"The file could not be written completely (is the drive full?).") : ErrorText(e);
        return false;
    }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        e = GetLastError();
        DeleteFileW(tmp.c_str());
        *err = ErrorText(e);
        return false;
    }
    return true;
}

static REGSAM RegView()
{
    return Is64BitWindows() ? KEY_WOW64_64KEY : 0;
}

std::wstring RegReadString(HKEY root, const wchar_t* subkey, const wchar_t* name)
{
    HKEY k;
    if (RegOpenKeyExW(root, subkey, 0, KEY_QUERY_VALUE | RegView(), &k) != ERROR_SUCCESS) return std::wstring();
    std::wstring out;
    DWORD type = 0, size = 0;
    if (RegQueryValueExW(k, name, NULL, &type, NULL, &size) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ || type == REG_MULTI_SZ) && size > 0 && size < 65536) {
        std::vector<wchar_t> buf(size / sizeof(wchar_t) + 2, 0);
        DWORD got = size;
        if (RegQueryValueExW(k, name, NULL, &type, (LPBYTE)&buf[0], &got) == ERROR_SUCCESS) {
            if (type == REG_MULTI_SZ) {
                // Join the strings with "; " (the buffer always ends in extra zeros).
                size_t count = got / sizeof(wchar_t);
                size_t i = 0;
                while (i < count && buf[i]) {
                    std::wstring part(&buf[i]);
                    i += part.size() + 1;
                    part = Trim(part);
                    if (part.empty()) continue;
                    if (!out.empty()) out += L"; ";
                    out += part;
                }
            } else {
                out.assign(&buf[0]);
            }
        }
    }
    RegCloseKey(k);
    return Trim(out);
}

bool RegReadDword(HKEY root, const wchar_t* subkey, const wchar_t* name, DWORD* out)
{
    HKEY k;
    if (RegOpenKeyExW(root, subkey, 0, KEY_QUERY_VALUE | RegView(), &k) != ERROR_SUCCESS) return false;
    DWORD type = 0, v = 0, size = sizeof(v);
    bool ok = RegQueryValueExW(k, name, NULL, &type, (LPBYTE)&v, &size) == ERROR_SUCCESS &&
              type == REG_DWORD && size == sizeof(v);
    RegCloseKey(k);
    if (ok) *out = v;
    return ok;
}

bool RegReadQword(HKEY root, const wchar_t* subkey, const wchar_t* name, unsigned long long* out)
{
    HKEY k;
    if (RegOpenKeyExW(root, subkey, 0, KEY_QUERY_VALUE | RegView(), &k) != ERROR_SUCCESS) return false;
    BYTE buf[8] = { 0 };
    DWORD type = 0, size = sizeof(buf);
    bool ok = RegQueryValueExW(k, name, NULL, &type, buf, &size) == ERROR_SUCCESS &&
              (type == REG_QWORD || type == REG_BINARY || type == REG_DWORD) && (size == 4 || size == 8);
    RegCloseKey(k);
    if (!ok) return false;
    unsigned long long v = 0;
    for (int i = (int)size - 1; i >= 0; --i) v = (v << 8) | buf[i];
    *out = v;
    return true;
}
