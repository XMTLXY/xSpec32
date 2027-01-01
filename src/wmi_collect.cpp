// wmi_collect.cpp - gathers this machine's specs (WMI first, registry/API fallbacks).
//
// Every query uses "SELECT *" and reads properties one by one, because naming a
// property that doesn't exist on this Windows version (e.g. OSArchitecture on XP)
// makes the whole WQL query fail.

#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <wbemidl.h>
#include <cpuid.h>
#include <string.h>
#include "wmi_collect.h"
#include "battery.h"
#include "os_version.h"
#include "util.h"

namespace {

const wchar_t kBiosKey[]   = L"HARDWARE\\DESCRIPTION\\System\\BIOS";
const wchar_t kSystemKey[] = L"HARDWARE\\DESCRIPTION\\System";
const wchar_t kCpuKey[]    = L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0";
const wchar_t kNtKey[]     = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
const wchar_t kVideoClassKey[] = L"SYSTEM\\CurrentControlSet\\Control\\Class\\{4d36e968-e325-11ce-bfc1-08002be10318}";

struct WmiRow {
    std::vector<std::wstring> names;
    std::vector<std::wstring> values;

    std::wstring Get(const wchar_t* name) const
    {
        for (size_t i = 0; i < names.size(); ++i)
            if (lstrcmpiW(names[i].c_str(), name) == 0) return values[i];
        return std::wstring();
    }
};
typedef std::vector<WmiRow> WmiRows;

std::wstring ScalarToText(VARIANT& v, CIMTYPE cimType)
{
    switch (v.vt) {
    case VT_EMPTY:
    case VT_NULL:
        return std::wstring();
    case VT_BSTR:
        return v.bstrVal ? std::wstring(v.bstrVal, SysStringLen(v.bstrVal)) : std::wstring();
    case VT_BOOL:
        return v.boolVal != VARIANT_FALSE ? L"TRUE" : L"FALSE";
    case VT_R4:
    case VT_R8: {
        // One decimal, always with '.', whatever the user's locale.
        double d = v.vt == VT_R4 ? v.fltVal : v.dblVal;
        if (!(d >= 0 && d < 1e15)) return std::wstring();
        unsigned long long tenths = (unsigned long long)(d * 10 + 0.5);
        return UIntToStr(tenths / 10) + L"." + UIntToStr(tenths % 10);
    }
    case VT_I4:
        // WMI hands uint32 values over as VT_I4; keep them unsigned.
        if ((cimType & ~CIM_FLAG_ARRAY) == CIM_UINT32) return UIntToStr((unsigned long)v.lVal);
        if (v.lVal < 0) return L"-" + UIntToStr((unsigned long long)(-(long long)v.lVal));
        return UIntToStr((unsigned long long)v.lVal);
    default: {
        VARIANT tmp;
        VariantInit(&tmp);
        std::wstring s;
        if (SUCCEEDED(VariantChangeType(&tmp, &v, 0, VT_BSTR)) && tmp.bstrVal)
            s.assign(tmp.bstrVal, SysStringLen(tmp.bstrVal));
        VariantClear(&tmp);
        return s;
    }
    }
}

// Arrays (e.g. ChassisTypes) come back as "3, 10".
std::wstring VariantToText(VARIANT& v, CIMTYPE cimType)
{
    if (!(v.vt & VT_ARRAY)) return ScalarToText(v, cimType);

    VARTYPE et = (VARTYPE)(v.vt & ~VT_ARRAY);
    SAFEARRAY* sa = v.parray;
    if (!sa || SafeArrayGetDim(sa) != 1 || et == VT_VARIANT || et == VT_UNKNOWN ||
        et == VT_DISPATCH || et == VT_DECIMAL)
        return std::wstring();

    LONG lb = 0, ub = -1;
    SafeArrayGetLBound(sa, 1, &lb);
    SafeArrayGetUBound(sa, 1, &ub);
    std::wstring out;
    for (LONG i = lb; i <= ub && i - lb < 256; ++i) {
        VARIANT el;
        VariantInit(&el);
        // All union members start at the same address, so this works for every scalar type.
        if (FAILED(SafeArrayGetElement(sa, &i, &el.llVal))) continue;
        el.vt = et;
        std::wstring s = Trim(ScalarToText(el, cimType));
        VariantClear(&el);
        if (s.empty()) continue;
        if (!out.empty()) out += L", ";
        out += s;
    }
    return out;
}

class WmiSession {
public:
    WmiSession() : svc_(NULL) {}
    ~WmiSession() { if (svc_) svc_->Release(); }

    bool Connect()
    {
        IWbemLocator* loc = NULL;
        HRESULT hr = CoCreateInstance(CLSID_WbemLocator, NULL, CLSCTX_INPROC_SERVER,
                                      IID_IWbemLocator, (void**)&loc);
        if (FAILED(hr) || !loc) return false;

        BSTR ns = SysAllocString(L"ROOT\\CIMV2");
        hr = loc->ConnectServer(ns, NULL, NULL, NULL, 0, NULL, NULL, &svc_);
        SysFreeString(ns);
        loc->Release();
        if (FAILED(hr) || !svc_) {
            svc_ = NULL;
            return false;
        }
        CoSetProxyBlanket(svc_, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, NULL, RPC_C_AUTHN_LEVEL_CALL,
                          RPC_C_IMP_LEVEL_IMPERSONATE, NULL, EOAC_NONE);
        return true;
    }

    // props: comma-separated property names to read from each instance.
    WmiRows Query(const wchar_t* className, const wchar_t* props) const
    {
        WmiRows rows;
        if (!svc_) return rows;

        std::vector<std::wstring> names = SplitList(props, L',');
        std::wstring wql = std::wstring(L"SELECT * FROM ") + className;
        BSTR lang = SysAllocString(L"WQL");
        BSTR query = SysAllocString(wql.c_str());
        IEnumWbemClassObject* en = NULL;
        HRESULT hr = svc_->ExecQuery(lang, query, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, NULL, &en);
        SysFreeString(lang);
        SysFreeString(query);
        if (FAILED(hr) || !en) return rows;

        CoSetProxyBlanket(en, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, NULL, RPC_C_AUTHN_LEVEL_CALL,
                          RPC_C_IMP_LEVEL_IMPERSONATE, NULL, EOAC_NONE);

        for (int guard = 0; guard < 512; ++guard) {
            IWbemClassObject* obj = NULL;
            ULONG got = 0;
            hr = en->Next(20000, 1, &obj, &got);   // a broken provider must not hang the scan forever
            if (FAILED(hr) || got == 0 || !obj) break;

            WmiRow row;
            row.names = names;
            row.values.resize(names.size());
            for (size_t i = 0; i < names.size(); ++i) {
                VARIANT v;
                VariantInit(&v);
                CIMTYPE type = 0;
                if (SUCCEEDED(obj->Get(names[i].c_str(), 0, &v, &type, NULL)))
                    row.values[i] = Trim(VariantToText(v, type));
                VariantClear(&v);
            }
            rows.push_back(row);
            obj->Release();
        }
        en->Release();
        return rows;
    }

private:
    IWbemServices* svc_;
};

WmiRow First(const WmiRows& rows)
{
    return rows.empty() ? WmiRow() : rows[0];
}

// CIM datetime "yyyymmddHHMMSS.mmmmmmsUUU" -> "yyyy-mm-dd".
std::wstring CimDate(const std::wstring& s)
{
    if (s.size() < 8) return s;
    for (int i = 0; i < 8; ++i)
        if (s[i] < L'0' || s[i] > L'9') return s;
    return s.substr(0, 4) + L"-" + s.substr(4, 2) + L"-" + s.substr(6, 2);
}

std::wstring UnixTimeToDate(DWORD t)
{
    ULARGE_INTEGER u;
    u.QuadPart = ((unsigned long long)t + 11644473600ULL) * 10000000ULL;
    FILETIME ft;
    ft.dwLowDateTime = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    SYSTEMTIME st;
    if (!FileTimeToSystemTime(&ft, &st)) return std::wstring();
    return FormatDate(st);
}

std::wstring BytesBinaryText(const std::wstring& raw)
{
    unsigned long long v = 0;
    return (ParseUInt(raw, &v) && v) ? FormatBytesBinary(v) : std::wstring();
}

std::wstring MHzText(const std::wstring& raw)
{
    unsigned long long v = 0;
    return (ParseUInt(raw, &v) && v) ? UIntToStr(v) + L" MHz" : std::wstring();
}

void EnsureNotEmpty(SpecSection& sec, const wchar_t* key, const wchar_t* value)
{
    if (!sec.items.empty()) return;
    SpecItem it;
    it.Add(key, value);
    sec.items.push_back(it);
}

// Win32_VideoController.AdapterRAM is a uint32, so cards with 4 GB or more are
// misreported. Vista+ drivers store the real size in the display class key.
unsigned long long VideoMemoryFromRegistry(const std::wstring& adapterName)
{
    for (int i = 0; i < 64; ++i) {
        std::wstring idx = UIntToStr(i);
        while (idx.size() < 4) idx = L"0" + idx;
        std::wstring key = std::wstring(kVideoClassKey) + L"\\" + idx;
        std::wstring desc = RegReadString(HKEY_LOCAL_MACHINE, key.c_str(), L"DriverDesc");
        if (desc.empty() || !EqualNoCase(desc, adapterName)) continue;
        unsigned long long mem = 0;
        if (RegReadQword(HKEY_LOCAL_MACHINE, key.c_str(), L"HardwareInformation.qwMemorySize", &mem) && mem)
            return mem;
        if (RegReadQword(HKEY_LOCAL_MACHINE, key.c_str(), L"HardwareInformation.MemorySize", &mem) && mem)
            return mem;
    }
    return 0;
}

// <Tag ...>value</Tag> inside `xml`, or "".
std::wstring XmlTagText(const std::wstring& xml, const wchar_t* tag)
{
    std::wstring open = std::wstring(L"<") + tag, close = std::wstring(L"</") + tag + L">";
    size_t p = xml.find(open + L">");
    if (p == std::wstring::npos) p = xml.find(open + L" ");
    if (p == std::wstring::npos) return std::wstring();
    size_t start = xml.find(L'>', p);
    size_t end = start == std::wstring::npos ? start : xml.find(close, start);
    if (end == std::wstring::npos) return std::wstring();
    return Trim(xml.substr(start + 1, end - start - 1));
}

// WinSAT scores are written like "7.8" or "6"; show them as "7.8" / "6.0".
std::wstring OneDecimalScore(const std::wstring& s)
{
    if (s.empty()) return s;
    for (size_t i = 0; i < s.size(); ++i)
        if (!(s[i] == L'.' || (s[i] >= L'0' && s[i] <= L'9'))) return std::wstring();
    std::wstring v = s.find(L'.') == std::wstring::npos ? s + L".0" : s;
    return (v == L"0.0") ? std::wstring() : v;
}

// Fills the scores from %windir%\Performance\WinSAT\DataStore\<newest> Formal.Assessment*.WinSAT.xml.
void ReadWinSatDataStore(WeiScores* s)
{
    wchar_t win[MAX_PATH];
    UINT n = GetSystemWindowsDirectoryW(win, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return;
    std::wstring dir = std::wstring(win) + L"\\Performance\\WinSAT\\DataStore\\";

    // File names start with a "YYYY-MM-DD HH.MM.SS.mmm" timestamp, so the largest name is the newest.
    std::wstring newest;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"*Formal.Assessment*.WinSAT.xml").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && newest < fd.cFileName) newest = fd.cFileName;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (newest.empty()) return;

    std::string raw;
    std::wstring err;
    if (!ReadFileAll(dir + newest, &raw, &err)) return;
    std::wstring xml;
    if (raw.size() >= 2 && (unsigned char)raw[0] == 0xFF && (unsigned char)raw[1] == 0xFE) {
        xml.assign((const wchar_t*)(raw.data() + 2), (raw.size() - 2) / sizeof(wchar_t));   // UTF-16 LE
    } else {
        if (raw.size() >= 3 && raw.compare(0, 3, "\xEF\xBB\xBF") == 0) raw.erase(0, 3);
        xml = Utf8ToWide(raw);
    }
    size_t spr = xml.find(L"<WinSPR>");
    if (spr == std::wstring::npos) return;
    xml = xml.substr(spr, xml.find(L"</WinSPR>", spr) - spr);

    s->found = true;
    s->state = 1;   // the file has no "out of date" flag
    s->cpu = OneDecimalScore(XmlTagText(xml, L"CpuScore"));
    s->memory = OneDecimalScore(XmlTagText(xml, L"MemoryScore"));
    s->graphics = OneDecimalScore(XmlTagText(xml, L"GraphicsScore"));
    s->gaming = OneDecimalScore(XmlTagText(xml, L"GamingScore"));
    s->disk = OneDecimalScore(XmlTagText(xml, L"DiskScore"));
    s->base = OneDecimalScore(XmlTagText(xml, L"SystemScore"));
    if (s->base.empty()) s->state = 3;
}

// The processor's own name via CPUID (leaves 0x80000002-4), e.g.
// "Intel(R) Core(TM) i3 CPU M 330 @ 2.13GHz". Every CPU since the Pentium 4 / Athlon has it;
// "" on older ones. Runs of padding spaces are collapsed.
std::wstring CpuBrandString()
{
    unsigned int a = 0, b = 0, c = 0, d = 0;
    if (!__get_cpuid(0x80000000, &a, &b, &c, &d) || a < 0x80000004) return std::wstring();
    unsigned int regs[12];
    for (unsigned int i = 0; i < 3; ++i)
        __get_cpuid(0x80000002 + i, &regs[i * 4], &regs[i * 4 + 1], &regs[i * 4 + 2], &regs[i * 4 + 3]);
    char brand[49];
    memcpy(brand, regs, 48);
    brand[48] = 0;
    std::wstring out;
    for (const char* p = brand; *p; ++p) {
        if (*p == ' ' && (out.empty() || out[out.size() - 1] == L' ')) continue;
        out += (wchar_t)(unsigned char)*p;
    }
    return Trim(out);
}

// Physical cores via GetLogicalProcessorInformation (XP SP3+, loaded at runtime), for when
// WMI has no NumberOfCores (XP without KB936235). 0 if unavailable.
DWORD PhysicalCoreCount()
{
    struct ProcInfo {   // SYSTEM_LOGICAL_PROCESSOR_INFORMATION
        ULONG_PTR mask;
        DWORD relationship;   // 0 = RelationProcessorCore
        union { BYTE flags; DWORD node; ULONGLONG reserved[2]; } u;
    };
    typedef BOOL (WINAPI *GlpiFn)(ProcInfo*, PDWORD);
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    GlpiFn glpi = k32 ? (GlpiFn)(void*)GetProcAddress(k32, "GetLogicalProcessorInformation") : NULL;
    if (!glpi) return 0;
    // Start with a real buffer: XP's version may fail outright when asked for the size with NULL.
    std::vector<BYTE> buf(sizeof(ProcInfo) * 64);
    DWORD len = (DWORD)buf.size();
    bool ok = false;
    for (int tries = 0; tries < 4 && !ok; ++tries) {
        ok = glpi((ProcInfo*)&buf[0], &len) != FALSE;
        if (ok) break;
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || len <= buf.size() || len > 1024 * 1024) return 0;
        buf.resize(len);
    }
    if (!ok) return 0;
    DWORD cores = 0;
    for (DWORD off = 0; off + sizeof(ProcInfo) <= len; off += sizeof(ProcInfo))
        if (((ProcInfo*)&buf[off])->relationship == 0) ++cores;
    return cores;
}

// Last resort when Windows can't say: ask the CPU (one package assumed).
//   Intel with leaf 0xB (Nehalem / Core i and newer): enabled logical CPUs per core and per
//     package, so cores = package / per-core (an i3-330M: 4 / 2 = 2).
//   Older Intel (Core 2 era): leaf 4 EAX[31:26] + 1; no leaf 4 at all = single-core.
//   AMD: leaf 0x80000008 ECX[7:0] + 1 (Zen: divided by threads per core); none = single-core.
// 0 if unknown. Never more than `threads`.
DWORD CpuidCoreCount(DWORD threads)
{
    unsigned int a = 0, b = 0, c = 0, d = 0;
    if (!__get_cpuid(0, &a, &b, &c, &d)) return 0;
    unsigned int maxLeaf = a;
    char vendor[13];
    memcpy(vendor, &b, 4);
    memcpy(vendor + 4, &d, 4);
    memcpy(vendor + 8, &c, 4);
    vendor[12] = 0;

    DWORD cores = 0;
    if (strcmp(vendor, "GenuineIntel") == 0) {
        if (maxLeaf >= 0xB) {
            unsigned int perCore = 0, perPackage = 0;
            for (unsigned int level = 0; level < 8; ++level) {
                __cpuid_count(0xB, level, a, b, c, d);
                unsigned int type = (c >> 8) & 0xFF;     // 1 = SMT (threads per core), 2 = core
                if (type == 0) break;
                if (type == 1) perCore = b & 0xFFFF;
                if (type == 2) perPackage = b & 0xFFFF;
            }
            if (perCore && perPackage && perPackage >= perCore) cores = perPackage / perCore;
        }
        if (!cores && maxLeaf >= 4) {
            __cpuid_count(4, 0, a, b, c, d);
            if (a & 0x1F) cores = ((a >> 26) & 0x3F) + 1;
        }
        // Intel CPUs without leaf 4 (Pentium III, Pentium 4 Willamette/Northwood, Pentium M,
        // early Celerons) are all single-core; a Hyper-Threading Pentium 4 is 1 core, 2 threads.
        if (!cores && maxLeaf < 4) cores = 1;
    } else if (strcmp(vendor, "AuthenticAMD") == 0) {
        unsigned int maxExt = 0;
        if (__get_cpuid(0x80000000, &a, &b, &c, &d)) maxExt = a;
        if (maxExt >= 0x80000008 && __get_cpuid(0x80000008, &a, &b, &c, &d)) {
            cores = (c & 0xFF) + 1;
            // Zen (family 17h+) counts threads there, not cores: divide by threads per core
            // (leaf 0x8000001E EBX[15:8] + 1). Bulldozer (15h) is left alone: Windows also
            // counts each of its integer cores (an FX-8350 is 8).
            unsigned int family = 0;
            if (__get_cpuid(1, &a, &b, &c, &d)) {
                family = (a >> 8) & 0xF;
                if (family == 0xF) family += (a >> 20) & 0xFF;
            }
            if (family >= 0x17 && maxExt >= 0x8000001E && __get_cpuid(0x8000001E, &a, &b, &c, &d)) {
                unsigned int perCore = ((b >> 8) & 0xFF) + 1;
                if (perCore > 1 && cores >= perCore) cores /= perCore;
            }
        } else {
            cores = 1;   // K6 / Athlon / Athlon XP / Duron / Sempron (K7): single-core
        }
    }
    if (cores && threads && cores > threads) cores = threads;
    return cores;
}

bool IsVirtualPnpId(const std::wstring& pnp)
{
    return pnp.empty() || StartsWithNoCase(pnp, L"ROOT\\") || StartsWithNoCase(pnp, L"SW\\") ||
           StartsWithNoCase(pnp, L"V1394\\") || StartsWithNoCase(pnp, L"{");
}

} // namespace

std::wstring ChassisTypeName(int type)
{
    static const wchar_t* const kNames[] = {
        L"", L"Other", L"Unknown", L"Desktop", L"Low Profile Desktop", L"Pizza Box", L"Mini Tower",
        L"Tower", L"Portable", L"Laptop", L"Notebook", L"Hand Held", L"Docking Station",
        L"All in One", L"Sub Notebook", L"Space-saving", L"Lunch Box", L"Main System Chassis",
        L"Expansion Chassis", L"SubChassis", L"Bus Expansion Chassis", L"Peripheral Chassis",
        L"Storage Chassis", L"Rack Mount Chassis", L"Sealed-case PC", L"Multi-system Chassis",
        L"Compact PCI", L"Advanced TCA", L"Blade", L"Blade Enclosure", L"Tablet", L"Convertible",
        L"Detachable", L"IoT Gateway", L"Embedded PC", L"Mini PC", L"Stick PC"
    };
    if (type >= 1 && type < (int)(sizeof(kNames) / sizeof(kNames[0]))) return kNames[type];
    return L"Type " + UIntToStr((unsigned)type);
}

void CollectDeviceSpecs(ScanResult* out)
{
    DeviceInfo& info = out->info;
    info.scanDate = NowDateTime();
    info.appVersion = APP_VERSION;

    WmiSession wmi;
    out->wmiOk = wmi.Connect();

    // ---- System -------------------------------------------------------------
    WmiRow cs = First(wmi.Query(L"Win32_ComputerSystem", L"Name,Manufacturer,Model,TotalPhysicalMemory"));

    std::wstring host = cs.Get(L"Name");
    if (host.empty()) {
        wchar_t buf[MAX_COMPUTERNAME_LENGTH + 1];
        DWORD n = MAX_COMPUTERNAME_LENGTH + 1;
        if (GetComputerNameW(buf, &n)) host.assign(buf, n);
    }
    info.hostname = OrUnknown(host);

    // Hardware ID: unique per machine (not per model). Saved as-is; junk values such as
    // "To be filled by O.E.M." are ignored when matching (IsRealHardwareId in storage.cpp).
    WmiRow product = First(wmi.Query(L"Win32_ComputerSystemProduct", L"UUID,IdentifyingNumber"));
    info.systemUuid = Trim(product.Get(L"UUID"));
    info.biosSerial = Trim(First(wmi.Query(L"Win32_BIOS", L"SerialNumber")).Get(L"SerialNumber"));
    if (info.biosSerial.empty()) info.biosSerial = Trim(product.Get(L"IdentifyingNumber"));
    info.boardSerial = Trim(First(wmi.Query(L"Win32_BaseBoard", L"SerialNumber")).Get(L"SerialNumber"));
    // This Windows install (differs between the systems of a dual-boot PC). RegReadString reads
    // the 64-bit view on 64-bit Windows, where this value lives.
    info.installId = Trim(RegReadString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Cryptography", L"MachineGuid"));

    unsigned long long ram = 0;
    if (!ParseUInt(cs.Get(L"TotalPhysicalMemory"), &ram) || !ram) {
        MEMORYSTATUSEX ms;
        ms.dwLength = sizeof(ms);
        if (GlobalMemoryStatusEx(&ms)) ram = ms.ullTotalPhys;
    }
    out->usableRam = ram;

    WmiRows enclosures = wmi.Query(L"Win32_SystemEnclosure", L"ChassisTypes");
    std::wstring chassisText;
    for (size_t r = 0; r < enclosures.size(); ++r) {
        std::vector<std::wstring> codes = SplitList(enclosures[r].Get(L"ChassisTypes"), L',');
        for (size_t i = 0; i < codes.size(); ++i) {
            unsigned long long code = 0;
            if (!ParseUInt(codes[i], &code) || code > 1000) continue;
            bool seen = false;
            for (size_t j = 0; j < out->chassisTypes.size(); ++j)
                if (out->chassisTypes[j] == (int)code) seen = true;
            if (seen) continue;
            out->chassisTypes.push_back((int)code);
            if (!chassisText.empty()) chassisText += L", ";
            chassisText += ChassisTypeName((int)code);
        }
    }

    std::vector<BatteryInfo> batteries = ReadBatteries();
    out->hasBattery = !batteries.empty() || !wmi.Query(L"Win32_Battery", L"Name").empty();
    if (!out->hasBattery) {
        SYSTEM_POWER_STATUS ps;
        if (GetSystemPowerStatus(&ps) && ps.BatteryFlag != 255 && !(ps.BatteryFlag & 128))
            out->hasBattery = true;
    }

    {
        SpecSection sec;
        sec.name = L"System";
        SpecItem it;
        it.Add(L"Hostname", info.hostname);
        it.Add(L"Manufacturer", Pick(cs.Get(L"Manufacturer"), RegReadString(HKEY_LOCAL_MACHINE, kBiosKey, L"SystemManufacturer")));
        it.Add(L"Model", Pick(cs.Get(L"Model"), RegReadString(HKEY_LOCAL_MACHINE, kBiosKey, L"SystemProductName")));
        it.Add(L"Total RAM", ram ? FormatBytesBinary(ram) : std::wstring());
        it.Add(L"Chassis Type", chassisText);
        it.Add(L"Battery", out->hasBattery ? L"Present" : L"Not detected");
        sec.items.push_back(it);
        info.sections.push_back(sec);
    }

    // ---- Battery (laptops; one item per battery) ----------------------------
    if (!batteries.empty()) {
        SpecSection sec;
        sec.name = L"Battery";
        for (size_t i = 0; i < batteries.size(); ++i) {
            const BatteryInfo& b = batteries[i];
            int health = BatteryHealthPercent(b);
            std::wstring unit = b.relative ? L"" : L" mWh";
            SpecItem it;
            it.Add(L"Name", b.name);
            it.Add(L"Manufacturer", b.manufacturer);
            if (!b.chemistry.empty()) it.Add(L"Chemistry", b.chemistry);
            it.Add(L"Health", health >= 0 ? UIntToStr(health) + L"% (" + BatteryHealthRating(health) + L")"
                                          : std::wstring(L"Can't be measured (the battery reports invalid capacities)"));
            it.Add(L"Design Capacity", b.designCapacity ? UIntToStr(b.designCapacity) + unit : std::wstring());
            it.Add(L"Full Charge Capacity", b.fullChargeCapacity ? UIntToStr(b.fullChargeCapacity) + unit : std::wstring());
            it.Add(L"Charge Cycles", b.cycleCount ? UIntToStr(b.cycleCount) : std::wstring(L"Not reported"));
            if (b.haveStatus) {
                if (b.currentCapacity != 0xFFFFFFFF && b.fullChargeCapacity) {
                    unsigned long long pct = (unsigned long long)b.currentCapacity * 100 / b.fullChargeCapacity;
                    it.Add(L"Current Charge", UIntToStr(pct > 100 ? 100 : pct) + L"%");
                }
                std::wstring state;
                if (b.powerState & 0x4) state = L"Charging";                         // BATTERY_CHARGING
                else if (b.powerState & 0x2) state = L"On battery";                  // BATTERY_DISCHARGING
                else if (b.powerState & 0x1) state = L"Plugged in, not charging";    // BATTERY_POWER_ON_LINE
                if (b.powerState & 0x8) state += state.empty() ? L"Critically low" : L" (critically low)";
                it.Add(L"Status", state);
            }
            if (!b.manufactureDate.empty()) it.Add(L"Manufacture Date", b.manufactureDate);
            if (!b.serial.empty()) it.Add(L"Serial Number", b.serial);
            sec.items.push_back(it);
        }
        info.sections.push_back(sec);
    }

    // ---- Operating system ---------------------------------------------------
    {
        WmiRows osRows = wmi.Query(L"Win32_OperatingSystem", L"Caption,Version,BuildNumber,CSDVersion,OSArchitecture,InstallDate");
        WmiRow os = First(osRows);
        OsVersion ver = GetRealOsVersion();

        std::wstring name = Pick(os.Get(L"Caption"), RegReadString(HKEY_LOCAL_MACHINE, kNtKey, L"ProductName"));
        // Windows 11 still reports "Windows 10" in some places.
        if (ver.valid && ver.major == 10 && ver.build >= 22000) {
            size_t p = name.find(L"Windows 10");
            if (p != std::wstring::npos) name.replace(p, 10, L"Windows 11");
        }

        std::wstring version = ver.valid
            ? UIntToStr(ver.major) + L"." + UIntToStr(ver.minor) + L"." + UIntToStr(ver.build)
            : os.Get(L"Version");

        std::wstring build = Pick(RegReadString(HKEY_LOCAL_MACHINE, kNtKey, L"CurrentBuildNumber"), os.Get(L"BuildNumber"));
        if (build.empty() && ver.valid) build = UIntToStr(ver.build);
        DWORD ubr = 0;
        if (!build.empty() && RegReadDword(HKEY_LOCAL_MACHINE, kNtKey, L"UBR", &ubr))
            build += L"." + UIntToStr(ubr);

        std::wstring displayVersion = Pick(RegReadString(HKEY_LOCAL_MACHINE, kNtKey, L"DisplayVersion"),
                                           RegReadString(HKEY_LOCAL_MACHINE, kNtKey, L"ReleaseId"));

        std::wstring sp = Pick(Pick(os.Get(L"CSDVersion"), RegReadString(HKEY_LOCAL_MACHINE, kNtKey, L"CSDVersion")),
                               ver.servicePack);
        if (sp.empty() && (ver.valid || !osRows.empty())) sp = L"None";

        std::wstring arch = Pick(os.Get(L"OSArchitecture"), Is64BitWindows() ? L"64-bit" : L"32-bit");

        std::wstring installed = CimDate(os.Get(L"InstallDate"));
        DWORD installTime = 0;
        if (installed.empty() && RegReadDword(HKEY_LOCAL_MACHINE, kNtKey, L"InstallDate", &installTime) && installTime)
            installed = UnixTimeToDate(installTime);

        SpecSection sec;
        sec.name = L"Operating System";
        SpecItem it;
        it.Add(L"Name", name);
        it.Add(L"Version", version);
        it.Add(L"Build", build);
        it.Add(L"Display Version", displayVersion);
        it.Add(L"Service Pack", sp);
        it.Add(L"Architecture", arch);
        it.Add(L"Install Date", installed);
        sec.items.push_back(it);
        info.sections.push_back(sec);
    }

    // ---- Processor ----------------------------------------------------------
    {
        WmiRows cpus = wmi.Query(L"Win32_Processor", L"Name,NumberOfCores,NumberOfLogicalProcessors,MaxClockSpeed");
        SYSTEM_INFO si;
        GetSystemInfo(&si);

        // XP without KB936235 has no core counts and lists one instance per logical CPU.
        bool oldWmi = !cpus.empty() && cpus[0].Get(L"NumberOfCores").empty();
        if (oldWmi && cpus.size() > 1) cpus.resize(1);
        if (cpus.empty()) cpus.push_back(WmiRow());

        SpecSection sec;
        sec.name = L"Processor";
        for (size_t i = 0; i < cpus.size(); ++i) {
            const WmiRow& c = cpus[i];
            std::wstring threads = c.Get(L"NumberOfLogicalProcessors");
            if (threads.empty() && cpus.size() == 1) threads = UIntToStr(si.dwNumberOfProcessors);
            std::wstring clock = MHzText(c.Get(L"MaxClockSpeed"));
            DWORD mhz = 0;
            if (clock.empty() && RegReadDword(HKEY_LOCAL_MACHINE, kCpuKey, L"~MHz", &mhz) && mhz)
                clock = UIntToStr(mhz) + L" MHz";

            // XP's WMI names CPUs from an old built-in table (a Core i3 comes out as "Pentium II"),
            // so the CPU's own brand string comes first, then the registry, then WMI.
            std::wstring name = Pick(CpuBrandString(), RegReadString(HKEY_LOCAL_MACHINE, kCpuKey, L"ProcessorNameString"));
            std::wstring cores = c.Get(L"NumberOfCores");
            if (cores.empty() && cpus.size() == 1) {
                DWORD n = PhysicalCoreCount();
                if (!n) n = CpuidCoreCount(si.dwNumberOfProcessors);
                if (n) cores = UIntToStr(n);
            }

            SpecItem it;
            it.Add(L"Name", Pick(name, c.Get(L"Name")));
            it.Add(L"Cores", cores);
            it.Add(L"Threads", threads);
            it.Add(L"Clock Speed", clock);
            sec.items.push_back(it);
        }
        info.sections.push_back(sec);
    }

    // ---- Memory sticks ------------------------------------------------------
    {
        WmiRows sticks = wmi.Query(L"Win32_PhysicalMemory", L"DeviceLocator,BankLabel,Capacity,Speed,ConfiguredClockSpeed");
        SpecSection sec;
        sec.name = L"Memory";
        for (size_t i = 0; i < sticks.size(); ++i) {
            const WmiRow& m = sticks[i];
            unsigned long long capacity = 0;
            if (ParseUInt(m.Get(L"Capacity"), &capacity)) out->installedRam += capacity;
            SpecItem it;
            it.Add(L"Slot", Pick(m.Get(L"DeviceLocator"), m.Get(L"BankLabel")));
            it.Add(L"Capacity", BytesBinaryText(m.Get(L"Capacity")));
            it.Add(L"Speed", Pick(MHzText(m.Get(L"Speed")), MHzText(m.Get(L"ConfiguredClockSpeed"))));
            sec.items.push_back(it);
        }
        EnsureNotEmpty(sec, L"Modules", L"Unknown");
        info.sections.push_back(sec);
    }

    // ---- Disks --------------------------------------------------------------
    {
        WmiRows disks = wmi.Query(L"Win32_DiskDrive", L"Model,Size,InterfaceType");
        SpecSection sec;
        sec.name = L"Disk";
        for (size_t i = 0; i < disks.size(); ++i) {
            const WmiRow& d = disks[i];
            unsigned long long size = 0;
            SpecItem it;
            it.Add(L"Model", d.Get(L"Model"));
            it.Add(L"Size", (ParseUInt(d.Get(L"Size"), &size) && size) ? FormatBytesDecimal(size) : std::wstring());
            it.Add(L"Interface", d.Get(L"InterfaceType"));
            sec.items.push_back(it);
        }
        EnsureNotEmpty(sec, L"Disks", L"Unknown");
        info.sections.push_back(sec);
    }

    // ---- Graphics -----------------------------------------------------------
    {
        WmiRows gpus = wmi.Query(L"Win32_VideoController", L"Name,AdapterRAM,DriverVersion");
        SpecSection sec;
        sec.name = L"Graphics";
        for (size_t i = 0; i < gpus.size(); ++i) {
            const WmiRow& g = gpus[i];
            unsigned long long vram = 0;
            ParseUInt(g.Get(L"AdapterRAM"), &vram);
            if (vram == 0 || vram >= 0xFFF00000ULL) {   // missing, or capped by the uint32
                unsigned long long reg = VideoMemoryFromRegistry(g.Get(L"Name"));
                if (reg) vram = reg;
            }
            SpecItem it;
            it.Add(L"Name", g.Get(L"Name"));
            it.Add(L"VRAM", vram ? FormatBytesBinary(vram) : std::wstring());
            it.Add(L"Driver Version", g.Get(L"DriverVersion"));
            sec.items.push_back(it);
        }
        EnsureNotEmpty(sec, L"Adapters", L"Unknown");
        info.sections.push_back(sec);
    }

    // ---- Motherboard --------------------------------------------------------
    {
        WmiRow b = First(wmi.Query(L"Win32_BaseBoard", L"Manufacturer,Product"));
        SpecSection sec;
        sec.name = L"Motherboard";
        SpecItem it;
        it.Add(L"Manufacturer", Pick(b.Get(L"Manufacturer"), RegReadString(HKEY_LOCAL_MACHINE, kBiosKey, L"BaseBoardManufacturer")));
        it.Add(L"Model", Pick(b.Get(L"Product"), RegReadString(HKEY_LOCAL_MACHINE, kBiosKey, L"BaseBoardProduct")));
        sec.items.push_back(it);
        info.sections.push_back(sec);
    }

    // ---- BIOS ---------------------------------------------------------------
    {
        WmiRow b = First(wmi.Query(L"Win32_BIOS", L"Manufacturer,SMBIOSBIOSVersion,Version,ReleaseDate"));
        std::wstring version = Pick(Pick(b.Get(L"SMBIOSBIOSVersion"), b.Get(L"Version")),
                                    Pick(RegReadString(HKEY_LOCAL_MACHINE, kBiosKey, L"BIOSVersion"),
                                         RegReadString(HKEY_LOCAL_MACHINE, kSystemKey, L"SystemBiosVersion")));
        std::wstring date = Pick(CimDate(b.Get(L"ReleaseDate")),
                                 Pick(RegReadString(HKEY_LOCAL_MACHINE, kBiosKey, L"BIOSReleaseDate"),
                                      RegReadString(HKEY_LOCAL_MACHINE, kSystemKey, L"SystemBiosDate")));
        SpecSection sec;
        sec.name = L"BIOS";
        SpecItem it;
        it.Add(L"Vendor", Pick(b.Get(L"Manufacturer"), RegReadString(HKEY_LOCAL_MACHINE, kBiosKey, L"BIOSVendor")));
        it.Add(L"Version", version);
        it.Add(L"Date", date);
        sec.items.push_back(it);
        info.sections.push_back(sec);
    }

    // ---- Windows Experience Index (Vista+ class; simply absent on XP) --------
    {
        WmiRows sat = wmi.Query(L"Win32_WinSAT",
                                L"CPUScore,MemoryScore,GraphicsScore,D3DScore,DiskScore,WinSPRLevel,WinSATAssessmentState");
        if (!sat.empty()) {
            const WmiRow& w = sat[0];
            WeiScores& s = out->wei;
            s.found = true;
            unsigned long long state = 0;
            if (ParseUInt(w.Get(L"WinSATAssessmentState"), &state)) s.state = (int)state;
            // A score of 0.0 means "not assessed".
            struct { std::wstring* dst; const wchar_t* prop; } map[] = {
                { &s.cpu, L"CPUScore" }, { &s.memory, L"MemoryScore" }, { &s.graphics, L"GraphicsScore" },
                { &s.gaming, L"D3DScore" }, { &s.disk, L"DiskScore" }, { &s.base, L"WinSPRLevel" }
            };
            for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); ++i) {
                std::wstring v = w.Get(map[i].prop);
                *map[i].dst = (v.empty() || v == L"0.0") ? std::wstring() : v;
            }
        }
        // On 64-bit Windows the WinSAT provider gives 32-bit callers (us) "not rated" and no
        // scores, so read the latest formal assessment file instead.
        if (out->wei.base.empty()) ReadWinSatDataStore(&out->wei);
    }

    // ---- Network adapters (physical only) -----------------------------------
    {
        WmiRows nics = wmi.Query(L"Win32_NetworkAdapter", L"Name,MACAddress,AdapterType,PNPDeviceID,PhysicalAdapter");
        SpecSection sec;
        sec.name = L"Network";
        for (size_t i = 0; i < nics.size(); ++i) {
            const WmiRow& n = nics[i];
            if (n.Get(L"MACAddress").empty() || IsVirtualPnpId(n.Get(L"PNPDeviceID"))) continue;
            // PhysicalAdapter only exists on Vista+; on XP the PnP ID check above is all we have.
            std::wstring phys = n.Get(L"PhysicalAdapter");
            if (!phys.empty() && phys != L"TRUE") continue;

            SpecItem it;
            it.Add(L"Name", n.Get(L"Name"));
            it.Add(L"MAC Address", n.Get(L"MACAddress"));
            it.Add(L"Type", n.Get(L"AdapterType"));
            sec.items.push_back(it);
        }
        EnsureNotEmpty(sec, L"Adapters", out->wmiOk ? L"None found" : L"Unknown");
        info.sections.push_back(sec);
    }
}
