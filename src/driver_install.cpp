// driver_install.cpp - EXPERIMENTAL: install a driver for one device (Drivers tab, phase D1).

#include <windows.h>
#include <shellapi.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <process.h>
#include <algorithm>
#include "driver_install.h"
#include "app.h"
#include "os_version.h"
#include "util.h"

#ifndef ERROR_SUCCESS_REBOOT_REQUIRED
#define ERROR_SUCCESS_REBOOT_REQUIRED 3010
#endif

namespace {

const DWORD kErrNoSuchDevinst = 0xE000020B;   // ERROR_NO_SUCH_DEVINST
const DWORD kErrInWow64       = 0xE0000235;   // ERROR_IN_WOW64
const DWORD kErrNotInstalled  = 0xE0000203;   // ERROR_NO_DRIVER_SELECTED

std::wstring Lower(std::wstring s)
{
    if (!s.empty()) CharLowerBuffW(&s[0], (DWORD)s.size());
    return s;
}

bool ReadInfText(const std::wstring& path, std::wstring* text)
{
    std::string raw;
    std::wstring err;
    if (!ReadFileAll(path, &raw, &err)) return false;
    if (raw.size() >= 2 && (unsigned char)raw[0] == 0xFF && (unsigned char)raw[1] == 0xFE) {
        text->assign((const wchar_t*)(raw.data() + 2), (raw.size() - 2) / sizeof(wchar_t));
    } else if (raw.size() >= 3 && raw.compare(0, 3, "\xEF\xBB\xBF") == 0) {
        *text = Utf8ToWide(raw.substr(3));
    } else {
        int n = MultiByteToWideChar(CP_ACP, 0, raw.data(), (int)raw.size(), NULL, 0);
        if (n <= 0) return false;
        text->assign(n, L'\0');
        MultiByteToWideChar(CP_ACP, 0, raw.data(), (int)raw.size(), &(*text)[0], n);
    }
    return true;
}

struct InfInfo {
    std::vector<std::wstring> values;       // every value right of '=' (sorted, lower-case)
    std::vector<std::wstring> decorations;  // [Manufacturer] platform decorations, e.g. "ntamd64.6.1"
    std::wstring driverDate;                // "YYYYMMDD" from DriverVer, or ""
    std::wstring driverVersion;             // e.g. "6.1.7600.16385" from DriverVer, or ""
};

std::wstring Unquote(const std::wstring& v)
{
    return (v.size() >= 2 && v[0] == L'"' && v[v.size() - 1] == L'"') ? v.substr(1, v.size() - 2) : v;
}

// Splits on '.', keeping empty parts ("ntamd64...1" -> ntamd64, "", "", 1).
std::vector<std::wstring> SplitDots(const std::wstring& s)
{
    std::vector<std::wstring> out;
    size_t start = 0;
    for (;;) {
        size_t dot = s.find(L'.', start);
        out.push_back(s.substr(start, dot == std::wstring::npos ? std::wstring::npos : dot - start));
        if (dot == std::wstring::npos) break;
        start = dot + 1;
    }
    return out;
}

// "DriverVer = 06/21/2006,6.1.7600.16385" -> "20060621"
std::wstring DriverVerDate(const std::wstring& value)
{
    std::wstring date = Trim(value.substr(0, value.find(L',')));
    std::vector<std::wstring> p = SplitList(date, L'/');
    unsigned long long m = 0, d = 0, y = 0;
    if (p.size() != 3 || !ParseUInt(p[0], &m) || !ParseUInt(p[1], &d) || !ParseUInt(p[2], &y)) return std::wstring();
    return UIntToStr(y) + (m < 10 ? L"0" : L"") + UIntToStr(m) + (d < 10 ? L"0" : L"") + UIntToStr(d);
}

// Model lines look like:  %DeviceDesc% = InstallSection, PCI\VEN_10DE&DEV_1B06, PCI\VEN_10DE&DEV_1B06&SUBSYS_...
// Every value right of '=' (outside [Strings]/[Version]) is collected; values that aren't
// device IDs can't equal one, so that's harmless (and catches generic IDs like "GenDisk").
bool ParseInf(const std::wstring& path, InfInfo* info)
{
    std::wstring text;
    if (!ReadInfText(path, &text)) return false;
    std::wstring sec;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find(L'\n', pos);
        if (end == std::wstring::npos) end = text.size();
        std::wstring line = text.substr(pos, end - pos);
        pos = end + 1;

        bool inQuote = false;
        for (size_t i = 0; i < line.size(); ++i) {
            if (line[i] == L'"') inQuote = !inQuote;
            else if (line[i] == L';' && !inQuote) { line.resize(i); break; }
        }
        line = Trim(line);
        if (line.empty()) continue;
        if (line[0] == L'[') {
            size_t close = line.find(L']');
            sec = Lower(Trim(line.substr(1, close == std::wstring::npos ? std::wstring::npos : close - 1)));
            continue;
        }
        size_t eq = line.find(L'=');
        if (eq == std::wstring::npos) continue;
        if (sec == L"version") {
            if (Lower(Trim(line.substr(0, eq))) == L"driverver") {
                std::wstring value = line.substr(eq + 1);
                info->driverDate = DriverVerDate(value);
                size_t comma = value.find(L',');
                if (comma != std::wstring::npos) info->driverVersion = Trim(value.substr(comma + 1));
            }
            continue;
        }
        if (sec == L"strings" || sec.compare(0, 8, L"strings.") == 0) continue;
        std::vector<std::wstring> parts = SplitList(line.substr(eq + 1), L',');
        for (size_t i = 0; i < parts.size(); ++i) {
            std::wstring v = Lower(Unquote(parts[i]));
            if (v.empty()) continue;
            info->values.push_back(v);
            if (sec == L"manufacturer" && i > 0) info->decorations.push_back(v);
        }
    }
    std::sort(info->values.begin(), info->values.end());
    return true;
}

// Whether the INF declares models for this Windows: 32/64-bit and minimum version.
// 64-bit Windows only accepts INFs with NTamd64-decorated models.
bool InfSupportsThisWindows(const InfInfo& inf)
{
    bool x64 = Is64BitWindows();
    if (inf.decorations.empty()) return !x64;
    OsVersion v = GetRealOsVersion();
    for (size_t i = 0; i < inf.decorations.size(); ++i) {
        std::vector<std::wstring> p = SplitDots(inf.decorations[i]);
        bool archOk = x64 ? p[0] == L"ntamd64" : (p[0] == L"nt" || p[0] == L"ntx86");
        if (!archOk) continue;
        unsigned long long major = 0, minor = 0;
        if (v.valid && p.size() >= 2 && ParseUInt(p[1], &major)) {
            if (p.size() < 3 || !ParseUInt(p[2], &minor)) minor = 0;
            if (major > v.major || (major == v.major && minor > v.minor)) continue;   // needs a newer Windows
        }
        return true;
    }
    return false;
}

// Index of the first (most specific) of `ids` the INF lists, or npos.
size_t BestIdIndex(const InfInfo& inf, const std::vector<std::wstring>& ids)
{
    for (size_t i = 0; i < ids.size(); ++i)
        if (std::binary_search(inf.values.begin(), inf.values.end(), Lower(ids[i]))) return i;
    return std::wstring::npos;
}

void FindInfFilesIn(const std::wstring& folder, std::vector<std::wstring>* out, int depth)
{
    if (depth > 8 || out->size() > 20000) return;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((folder + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::wstring name = fd.cFileName;
        if (name == L"." || name == L"..") continue;
        std::wstring path = folder + L"\\" + name;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) FindInfFilesIn(path, out, depth + 1);
        } else if (name.size() > 4 && lstrcmpiW(name.c_str() + name.size() - 4, L".inf") == 0) {
            out->push_back(path);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

struct WaitJob {
    HANDLE process;
    HWND notify;
    DriverJobKind kind;
    unsigned tag;
};

unsigned __stdcall WaitThread(void* p)
{
    WaitJob* job = (WaitJob*)p;
    WaitForSingleObject(job->process, INFINITE);
    DWORD code = ERROR_GEN_FAILURE;
    GetExitCodeProcess(job->process, &code);
    CloseHandle(job->process);
    PostMessageW(job->notify, WM_APP_DRIVER_JOB_DONE, (WPARAM)code, (LPARAM)(job->kind | (job->tag << 8)));
    delete job;
    return 0;
}

std::wstring Quote(const std::wstring& s) { return L"\"" + s + L"\""; }

std::wstring SelfPath()
{
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(NULL, buf, MAX_PATH * 2);
    return (n == 0 || n >= MAX_PATH * 2) ? std::wstring() : std::wstring(buf, n);
}

// Runs `file params` as a hidden job ("runas" unless we're already elevated) and waits for
// it on a background thread.
bool LaunchJob(HWND notify, const std::wstring& file, const std::wstring& params, DriverJobKind kind, std::wstring* err,
               unsigned tag = 0)
{
    SHELLEXECUTEINFOW sei;
    ZeroMemory(&sei, sizeof(sei));
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    sei.hwnd = notify;
    sei.lpVerb = IsProcessElevated() ? L"open" : L"runas";   // XP shows the classic Run As dialog
    sei.lpFile = file.c_str();
    sei.lpParameters = params.c_str();
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei)) {
        DWORD e = GetLastError();
        *err = (e == ERROR_CANCELLED) ? std::wstring(L"Cancelled: administrator permission wasn't given.") : ErrorText(e);
        return false;
    }
    if (!sei.hProcess) {
        *err = L"The job process couldn't be tracked.";
        return false;
    }
    WaitJob* job = new WaitJob();
    job->process = sei.hProcess;
    job->notify = notify;
    job->kind = kind;
    job->tag = tag;
    HANDLE th = (HANDLE)_beginthreadex(NULL, 0, WaitThread, job, 0, NULL);
    if (!th) {
        CloseHandle(job->process);
        delete job;
        *err = L"Couldn't start waiting for the job.";
        return false;
    }
    CloseHandle(th);
    return true;
}

// On 64-bit Windows jobs run in the 64-bit helper when it's there.
std::wstring Helper64Path()
{
    std::wstring helper = GetExeDir() + L"\\xSpec32Drv64.exe";
    return (Is64BitWindows() && FileExists(helper)) ? helper : std::wstring();
}

std::wstring HexCode(DWORD code)
{
    static const wchar_t kHex[] = L"0123456789ABCDEF";
    std::wstring s = L"0x";
    for (int i = 7; i >= 0; --i) s += kHex[(code >> (i * 4)) & 0xF];
    return s;
}

} // namespace

bool IsProcessElevated()
{
    HANDLE token = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    bool elevated = false;
    OsVersion v = GetRealOsVersion();
    if (v.valid && v.major >= 6) {
        DWORD value = 0, len = 0;
        // TokenElevation (20) only exists on Vista+.
        if (GetTokenInformation(token, (TOKEN_INFORMATION_CLASS)20, &value, sizeof(value), &len)) elevated = value != 0;
    } else {
        SID_IDENTIFIER_AUTHORITY nt = { SECURITY_NT_AUTHORITY };
        PSID admins = NULL;
        if (AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &admins)) {
            BOOL member = FALSE;
            if (CheckTokenMembership(NULL, admins, &member)) elevated = member != FALSE;
            FreeSid(admins);
        }
    }
    CloseHandle(token);
    return elevated;
}

bool InfMatchesIds(const std::wstring& infPath, const std::vector<std::wstring>& ids, size_t* bestIndex)
{
    InfInfo inf;
    if (!ParseInf(infPath, &inf)) return false;
    size_t idx = BestIdIndex(inf, ids);
    if (idx == std::wstring::npos) return false;
    *bestIndex = idx;
    return true;
}

bool ChooseInf(const std::wstring& fileOrFolder, const std::vector<std::wstring>& ids, InfChoice* out)
{
    *out = InfChoice();
    std::vector<std::wstring> infs;
    if (DirExists(fileOrFolder)) FindInfFiles(fileOrFolder, &infs);
    else infs.push_back(fileOrFolder);
    out->checked = infs.size();

    size_t bestIdx = std::wstring::npos;
    std::wstring bestDate;
    for (size_t i = 0; i < infs.size(); ++i) {
        InfInfo inf;
        if (!ParseInf(infs[i], &inf)) continue;
        size_t idx = BestIdIndex(inf, ids);
        if (idx == std::wstring::npos) continue;
        ++out->matching;
        if (!InfSupportsThisWindows(inf)) {
            ++out->wrongPlatform;
            continue;
        }
        // Like Windows: most specific ID first, then the newest driver.
        if (idx < bestIdx || (idx == bestIdx && inf.driverDate > bestDate)) {
            bestIdx = idx;
            bestDate = inf.driverDate;
            out->inf = infs[i];
            out->matchedId = ids[idx];
            out->matchedIndex = idx;
        }
    }
    return !out->inf.empty();
}

void MatchInfsToDevices(const std::wstring& fileOrFolder, const std::vector<DriverDevice>& devices,
                        std::vector<InfDeviceMatch>* out, size_t* infsChecked)
{
    out->clear();
    std::vector<std::wstring> infs;
    if (DirExists(fileOrFolder)) FindInfFiles(fileOrFolder, &infs);
    else infs.push_back(fileOrFolder);
    *infsChecked = infs.size();

    // Each device's IDs: hardware IDs first, then compatible IDs.
    std::vector<std::vector<std::wstring> > deviceIds(devices.size());
    for (size_t d = 0; d < devices.size(); ++d) {
        deviceIds[d] = devices[d].hardwareIds;
        deviceIds[d].insert(deviceIds[d].end(), devices[d].compatibleIds.begin(), devices[d].compatibleIds.end());
    }

    for (size_t i = 0; i < infs.size(); ++i) {
        InfInfo inf;
        if (!ParseInf(infs[i], &inf)) continue;
        bool forThisWindows = InfSupportsThisWindows(inf);
        std::wstring version = inf.driverVersion;
        if (inf.driverDate.size() == 8) {
            std::wstring date = inf.driverDate.substr(0, 4) + L"-" + inf.driverDate.substr(4, 2) + L"-" + inf.driverDate.substr(6, 2);
            version = version.empty() ? date : version + L" (" + date + L")";
        }
        for (size_t d = 0; d < devices.size(); ++d) {
            size_t idx = BestIdIndex(inf, deviceIds[d]);
            if (idx == std::wstring::npos) continue;
            InfDeviceMatch m;
            m.device = d;
            m.inf = infs[i];
            m.matchedId = deviceIds[d][idx];
            m.hardwareMatch = idx < devices[d].hardwareIds.size();
            m.forThisWindows = forThisWindows;
            m.infVersion = version;
            out->push_back(m);
        }
    }
}

std::wstring InfChoiceProblem(const InfChoice& c)
{
    if (c.checked == 0) return L"No .inf files were found there.";
    if (c.matching == 0)
        return UIntToStr(c.checked) + L" .inf file(s) checked; none lists this device's hardware or compatible IDs.";
    return UIntToStr(c.matching) + L" matching driver(s) found, but none is for this version of Windows " +
           (Is64BitWindows() ? L"(64-bit)." : L"(32-bit).");
}

void FindInfFiles(const std::wstring& folder, std::vector<std::wstring>* out)
{
    std::wstring f = folder;
    while (f.size() > 3 && (f[f.size() - 1] == L'\\' || f[f.size() - 1] == L'/')) f.erase(f.size() - 1);
    if (f.size() == 3 && f[2] == L'\\') f.erase(2);   // "E:\" -> "E:"
    FindInfFilesIn(f, out, 0);
}

bool StartDriverInstall(HWND notify, const std::wstring& hardwareId, const std::wstring& infPath,
                        bool force, std::wstring* err, unsigned tag)
{
    std::wstring self = SelfPath();
    if (self.empty()) {
        *err = L"Couldn't find xSpec32's own path.";
        return false;
    }
    std::wstring installArgs = L"--install-inf " + Quote(hardwareId) + L" " + Quote(infPath) + (force ? L" --force" : L"");

    if (!Is64BitWindows()) return LaunchJob(notify, self, installArgs, JOB_INSTALL, err, tag);

    std::wstring helper = Helper64Path();
    if (!helper.empty()) return LaunchJob(notify, helper, installArgs, JOB_INSTALL, err, tag);

    OsVersion v = GetRealOsVersion();
    if (v.valid && v.major >= 6)   // Vista+ x64 without the helper: pnputil via an elevated xSpec32
        return LaunchJob(notify, self, L"--pnputil " + Quote(infPath), JOB_INSTALL_PNPUTIL, err, tag);

    *err = L"Installing drivers on 64-bit Windows XP needs xSpec32Drv64.exe in the same folder as xSpec32.exe.";
    return false;
}

bool StartRescanJob(HWND notify, std::wstring* err)
{
    std::wstring helper = Helper64Path();
    std::wstring file = helper.empty() ? SelfPath() : helper;
    if (file.empty()) {
        *err = L"Couldn't find xSpec32's own path.";
        return false;
    }
    return LaunchJob(notify, file, L"--rescan", JOB_RESCAN, err);
}

bool StartWinsatJob(HWND notify, std::wstring* err)
{
    // Always our own 32-bit exe: it reaches the 64-bit winsat.exe through Sysnative.
    std::wstring self = SelfPath();
    if (self.empty()) {
        *err = L"Couldn't find xSpec32's own path.";
        return false;
    }
    return LaunchJob(notify, self, L"--winsat", JOB_WINSAT, err);
}

std::wstring DriverJobResultText(DWORD code, DriverJobKind kind)
{
    if (kind == JOB_WINSAT) {
        if (code == 0) return L"The assessment finished. The new scores are shown on the About tab.";
        if (code == ERROR_FILE_NOT_FOUND) return L"winsat.exe wasn't found on this PC.";
        return L"The assessment didn't finish (WinSAT exit code " + UIntToStr(code) + L").\n\n"
               L"Make sure the PC is plugged in (it won't run on battery), close other programs, and try again. "
               L"It can also fail in a virtual machine or over Remote Desktop.";
    }
    bool viaPnputil = kind == JOB_INSTALL_PNPUTIL;
    if (kind == JOB_RESCAN) {
        if (code == 0) return L"Scan for hardware changes finished.";
        return L"Scanning for hardware changes failed (CONFIGRET " + UIntToStr(code) + L").";
    }
    switch (code) {
    case 0:
        return viaPnputil ? L"The driver package was added and installed." : L"The driver was installed.";
    case ERROR_SUCCESS_REBOOT_REQUIRED:
    case 1641:
        return L"The driver was installed. Restart Windows to finish.";
    case ERROR_NO_MORE_ITEMS:
        return viaPnputil
            ? L"The driver package was added, but no device was updated. The current driver is probably the same or newer."
            : L"Windows kept the current driver: the selected one isn't newer or a better match. Tick \"Force\" to install it anyway.";
    case ERROR_CANCELLED:
        return L"Cancelled.";
    case ERROR_ACCESS_DENIED:
        return L"Access denied: installing drivers needs administrator rights.";
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
        return L"The .inf file (or a file it needs) couldn't be found.";
    }
    if (code == kErrNoSuchDevinst)
        return L"No connected device matches this driver's hardware ID.";
    if (code == kErrInWow64)
        return L"A 32-bit program can't install drivers on 64-bit Windows. xSpec32Drv64.exe is needed.";
    if (code == kErrNotInstalled)
        return L"Windows didn't find a suitable driver for this device in that .inf.";
    if (code >= 0x80000000)
        return L"The install failed (error " + HexCode(code) + L").";
    return L"The install failed: " + ErrorText(code);
}

void ShowDeviceProperties(HWND owner, const std::wstring& instanceId)
{
    typedef int (WINAPI *DevicePropertiesFn)(HWND, LPCWSTR, LPCWSTR, BOOL);
    wchar_t sys[MAX_PATH];
    UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        HMODULE devmgr = LoadLibraryW((std::wstring(sys) + L"\\devmgr.dll").c_str());
        DevicePropertiesFn fn = devmgr ? (DevicePropertiesFn)(void*)GetProcAddress(devmgr, "DevicePropertiesW") : NULL;
        if (fn) {
            fn(owner, NULL, instanceId.c_str(), FALSE);
            FreeLibrary(devmgr);
            return;
        }
        if (devmgr) FreeLibrary(devmgr);
    }
    std::wstring args = L"devmgr.dll,DeviceProperties_RunDLL /DeviceID " + Quote(instanceId);
    ShellExecuteW(owner, L"open", L"rundll32.exe", args.c_str(), NULL, SW_SHOWNORMAL);
}
