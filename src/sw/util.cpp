#include "util.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "mbedtls/sha256.h"

std::wstring GetAppRoot();   // src\util.cpp

namespace sw {

std::wstring Utf8ToWide(const std::string& s)
{
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), NULL, 0);
    if (n <= 0) return std::wstring();
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

std::string WideToUtf8(const std::wstring& w)
{
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), NULL, 0, NULL, NULL);
    if (n <= 0) return std::string();
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, NULL, NULL);
    return s;
}

std::wstring ToLower(std::wstring s)
{
    if (!s.empty()) CharLowerBuffW(&s[0], (DWORD)s.size());
    return s;
}

static bool IsSpaceW(wchar_t c) { return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n'; }

std::wstring Trim(const std::wstring& s)
{
    size_t a = 0, b = s.size();
    while (a < b && IsSpaceW(s[a])) ++a;
    while (b > a && IsSpaceW(s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::string TrimA(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

bool StartsWithI(const std::wstring& s, const std::wstring& prefix)
{
    return s.size() >= prefix.size() && ToLower(s.substr(0, prefix.size())) == ToLower(prefix);
}

std::string I64ToStr(long long v)
{
    char buf[32];
    int i = 31;
    buf[i] = 0;
    bool neg = v < 0;
    unsigned long long u = neg ? (unsigned long long)(-(v + 1)) + 1 : (unsigned long long)v;
    do {
        buf[--i] = (char)('0' + (int)(u % 10));
        u /= 10;
    } while (u);
    if (neg) buf[--i] = '-';
    return std::string(buf + i);
}

std::wstring I64ToWStr(long long v)
{
    std::string s = I64ToStr(v);
    return std::wstring(s.begin(), s.end());
}

std::wstring Fmt(const wchar_t* fmt, ...)
{
    wchar_t buf[4096];
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnwprintf(buf, 4095, fmt, ap);
    va_end(ap);
    if (n < 0 || n > 4095) buf[4095] = 0;
    return std::wstring(buf);
}

std::wstring FormatSize(long long b)
{
    if (b < 0) return std::wstring();
    if (b < 1024) return I64ToWStr(b) + L" B";
    static const wchar_t* units[] = { L"KB", L"MB", L"GB", L"TB" };
    double v = (double)b;
    int u = -1;
    while (v >= 1024.0 && u < 3) { v /= 1024.0; ++u; }
    return Fmt(v < 10 ? L"%.2f %ls" : (v < 100 ? L"%.1f %ls" : L"%.0f %ls"), v, units[u]);
}

// The xSpec32 folder (above App\), where Downloads, xSpec32.ini and Device List live.
std::wstring GetExeDir()
{
    return ::GetAppRoot();
}

std::wstring PathJoin(const std::wstring& a, const std::wstring& b)
{
    if (a.empty()) return b;
    if (b.empty()) return a;
    wchar_t last = a[a.size() - 1];
    if (last == L'\\' || last == L'/') return a + b;
    return a + L"\\" + b;
}

std::wstring PathDir(const std::wstring& p)
{
    size_t pos = p.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return std::wstring();
    if (pos == 2 && p.size() > 1 && p[1] == L':') return p.substr(0, 3);
    return p.substr(0, pos);
}

std::wstring PathFileName(const std::wstring& p)
{
    size_t pos = p.find_last_of(L"\\/");
    return pos == std::wstring::npos ? p : p.substr(pos + 1);
}

std::wstring PathExt(const std::wstring& p)
{
    std::wstring name = PathFileName(p);
    size_t dot = name.rfind(L'.');
    return dot == std::wstring::npos ? std::wstring() : ToLower(name.substr(dot));
}

std::wstring MakeRelativeToExe(const std::wstring& p)
{
    std::wstring base = GetExeDir();
    if (base.empty() || p.empty()) return p;
    std::wstring bl = ToLower(base), pl = ToLower(p);
    if (pl == bl) return L".";
    std::wstring prefix = bl;
    if (prefix[prefix.size() - 1] != L'\\') prefix += L'\\';
    if (pl.size() > prefix.size() && pl.compare(0, prefix.size(), prefix) == 0) return p.substr(prefix.size());
    return p;
}

std::wstring ResolveFromExe(const std::wstring& p)
{
    if (p.empty()) return p;
    if (p == L".") return GetExeDir();
    bool absolute = (p.size() >= 2 && p[1] == L':') || (p.size() >= 2 && p[0] == L'\\' && p[1] == L'\\');
    if (absolute) return p;
    return PathJoin(GetExeDir(), p);
}

bool FileExists(const std::wstring& p)
{
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

bool DirExists(const std::wstring& p)
{
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

bool EnsureDir(const std::wstring& path)
{
    std::wstring p = path;
    while (p.size() > 3 && (p[p.size() - 1] == L'\\' || p[p.size() - 1] == L'/')) p.erase(p.size() - 1);
    if (p.empty()) return false;
    if (DirExists(p)) return true;
    std::wstring parent = PathDir(p);
    if (!parent.empty() && parent != p && parent.size() > 2 && !(parent.size() == 3 && parent[1] == L':')) {
        if (!EnsureDir(parent)) return false;
    }
    if (CreateDirectoryW(p.c_str(), NULL)) return true;
    return DirExists(p);
}

long long GetFileSize64(const std::wstring& p)
{
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &fa)) return -1;
    if (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return -1;
    return ((long long)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
}

bool ReadWholeFile(const std::wstring& p, std::string& out, std::wstring& err)
{
    HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        err = L"Cannot open " + p + L": " + LastErrorText(GetLastError());
        return false;
    }
    LARGE_INTEGER size;
    if (!GetFileSizeEx(h, &size) || size.QuadPart > 256LL * 1024 * 1024) {
        CloseHandle(h);
        err = L"File is too large: " + p;
        return false;
    }
    out.resize((size_t)size.QuadPart);
    DWORD total = 0;
    while (total < (DWORD)size.QuadPart) {
        DWORD got = 0;
        if (!ReadFile(h, &out[total], (DWORD)size.QuadPart - total, &got, NULL) || got == 0) break;
        total += got;
    }
    CloseHandle(h);
    out.resize(total);
    return true;
}

std::wstring SanitizeFileName(const std::wstring& s)
{
    std::wstring r;
    for (size_t i = 0; i < s.size(); ++i) {
        wchar_t c = s[i];
        if (c < 32 || wcschr(L"<>:\"/\\|?*", c)) r += L'_';
        else r += c;
    }
    r = Trim(r);
    while (!r.empty() && (r[r.size() - 1] == L'.' || r[r.size() - 1] == L' ')) r.erase(r.size() - 1);
    if (r.empty()) r = L"_";
    return r;
}

static int HexVal(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::wstring FileNameFromUrl(const std::wstring& url)
{
    std::string u = WideToUtf8(Trim(url));
    size_t cut = u.find_first_of("?#");
    if (cut != std::string::npos) u.resize(cut);
    while (!u.empty() && u[u.size() - 1] == '/') u.erase(u.size() - 1);
    size_t scheme = u.find("://");
    size_t slash = u.find_last_of('/');
    std::string last;
    if (slash != std::string::npos && !(scheme != std::string::npos && slash <= scheme + 2)) last = u.substr(slash + 1);
    std::string dec;
    for (size_t i = 0; i < last.size(); ++i) {
        if (last[i] == '%' && i + 2 < last.size() && HexVal(last[i + 1]) >= 0 && HexVal(last[i + 2]) >= 0) {
            dec += (char)(HexVal(last[i + 1]) * 16 + HexVal(last[i + 2]));
            i += 2;
        } else {
            dec += last[i];
        }
    }
    std::wstring w = SanitizeFileName(Utf8ToWide(dec));
    if (w == L"_" || w.empty()) w = L"download.bin";
    return w;
}

std::vector<std::wstring> SplitLines(const std::wstring& s)
{
    std::vector<std::wstring> out;
    size_t start = 0;
    while (start <= s.size()) {
        size_t nl = s.find(L'\n', start);
        if (nl == std::wstring::npos) nl = s.size();
        std::wstring line = Trim(s.substr(start, nl - start));
        if (!line.empty()) out.push_back(line);
        start = nl + 1;
    }
    return out;
}

std::wstring JoinStrings(const std::vector<std::wstring>& v, const wchar_t* sep)
{
    std::wstring r;
    for (size_t i = 0; i < v.size(); ++i) {
        if (i) r += sep;
        r += v[i];
    }
    return r;
}

std::wstring ToCrLf(const std::wstring& s)
{
    std::wstring r;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'\n' && (i == 0 || s[i - 1] != L'\r')) r += L'\r';
        r += s[i];
    }
    return r;
}

std::wstring FromCrLf(const std::wstring& s)
{
    std::wstring r;
    for (size_t i = 0; i < s.size(); ++i)
        if (s[i] != L'\r') r += s[i];
    return r;
}

std::wstring GetWndText(HWND h)
{
    int n = GetWindowTextLengthW(h);
    if (n <= 0) return std::wstring();
    std::vector<wchar_t> buf((size_t)n + 2);
    GetWindowTextW(h, &buf[0], n + 1);
    return std::wstring(&buf[0]);
}

std::wstring GetDlgText(HWND dlg, int id)
{
    return GetWndText(GetDlgItem(dlg, id));
}

std::wstring BytesToHex(const unsigned char* p, size_t n)
{
    static const wchar_t* hex = L"0123456789abcdef";
    std::wstring r;
    for (size_t i = 0; i < n; ++i) {
        r += hex[p[i] >> 4];
        r += hex[p[i] & 15];
    }
    return r;
}

std::wstring NormalizeHash(const std::wstring& s)
{
    std::wstring r;
    for (size_t i = 0; i < s.size(); ++i)
        if (!IsSpaceW(s[i])) r += s[i];
    return ToLower(r);
}

bool IsValidSha256(const std::wstring& s)
{
    if (s.size() != 64) return false;
    for (size_t i = 0; i < s.size(); ++i) {
        wchar_t c = s[i];
        if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F'))) return false;
    }
    return true;
}

int HashFileSha256(const std::wstring& path, std::wstring& hex, HashProgressFn fn, void* ctx)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                           FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    mbedtls_sha256_context c;
    mbedtls_sha256_init(&c);
    mbedtls_sha256_starts(&c, 0);
    std::vector<unsigned char> buf(256 * 1024);
    long long done = 0;
    int result = 1;
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(h, &buf[0], (DWORD)buf.size(), &got, NULL)) { result = 0; break; }
        if (got == 0) break;
        mbedtls_sha256_update(&c, &buf[0], got);
        done += got;
        if (fn && !fn(ctx, done)) { result = -2; break; }
    }
    CloseHandle(h);
    if (result == 1) {
        unsigned char out[32];
        mbedtls_sha256_finish(&c, out);
        hex = BytesToHex(out, 32);
    }
    mbedtls_sha256_free(&c);
    return result;
}

std::wstring NewId()
{
    unsigned char b[16];
    if (sm_random(b, sizeof b) != 0) {
        DWORD t = GetTickCount() ^ GetCurrentProcessId();
        for (int i = 0; i < 16; ++i) { t = t * 1103515245 + 12345; b[i] = (unsigned char)(t >> 16); }
    }
    b[6] = (unsigned char)((b[6] & 0x0f) | 0x40);
    b[8] = (unsigned char)((b[8] & 0x3f) | 0x80);
    std::wstring h = BytesToHex(b, 16);
    return h.substr(0, 8) + L"-" + h.substr(8, 4) + L"-" + h.substr(12, 4) + L"-" + h.substr(16, 4) + L"-" + h.substr(20);
}

std::wstring LastErrorText(DWORD err)
{
    wchar_t* msg = NULL;
    DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                             NULL, err, 0, (LPWSTR)&msg, 0, NULL);
    std::wstring r;
    if (n && msg) r = Trim(msg);
    if (msg) LocalFree(msg);
    if (r.empty()) r = Fmt(L"error %lu", err);
    return r;
}

} // namespace sw
