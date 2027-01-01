// drivers.cpp - enumerates the PC's devices and their drivers (SetupAPI), like Device Manager.
//
// Everything used here exists on XP: SetupDiGetClassDevs / SetupDiGetDeviceRegistryProperty /
// SetupDiOpenDevRegKey (setupapi.dll) and CM_Get_DevNode_Status.

#include <windows.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <objbase.h>
#include "drivers.h"
#include "util.h"

#ifndef DN_HAS_PROBLEM
#define DN_HAS_PROBLEM 0x00000400
#endif
#ifndef DN_NO_SHOW_IN_DM
#define DN_NO_SHOW_IN_DM 0x40000000
#endif

namespace {

// {4d36e97e-e325-11ce-bfc1-08002be10318}: "Other devices" (no driver / unknown class)
const GUID kUnknownClass = { 0x4d36e97e, 0xe325, 0x11ce, { 0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18 } };
// {8ecc055d-047f-11d1-a537-0000f8753ed1}: "Non-Plug and Play Drivers", hidden by Device Manager
const GUID kLegacyDriverClass = { 0x8ecc055d, 0x047f, 0x11d1, { 0xa5, 0x37, 0x00, 0x00, 0xf8, 0x75, 0x3e, 0xd1 } };

bool SameGuid(const GUID& a, const GUID& b)
{
    return memcmp(&a, &b, sizeof(GUID)) == 0;
}

// REG_SZ or REG_MULTI_SZ device property; multi-strings come back as a list.
std::vector<std::wstring> PropertyStrings(HDEVINFO info, SP_DEVINFO_DATA* dev, DWORD prop)
{
    std::vector<std::wstring> out;
    DWORD type = 0, size = 0;
    SetupDiGetDeviceRegistryPropertyW(info, dev, prop, &type, NULL, 0, &size);
    if (size == 0 || size > 64 * 1024) return out;
    std::vector<wchar_t> buf(size / sizeof(wchar_t) + 2, 0);
    if (!SetupDiGetDeviceRegistryPropertyW(info, dev, prop, &type, (PBYTE)&buf[0], size, NULL)) return out;
    if (type == REG_MULTI_SZ) {
        size_t i = 0, n = size / sizeof(wchar_t);
        while (i < n && buf[i]) {
            std::wstring s(&buf[i]);
            i += s.size() + 1;
            s = Trim(s);
            if (!s.empty()) out.push_back(s);
        }
    } else if (type == REG_SZ || type == REG_EXPAND_SZ) {
        std::wstring s = Trim(std::wstring(&buf[0]));
        if (!s.empty()) out.push_back(s);
    }
    return out;
}

std::wstring PropertyString(HDEVINFO info, SP_DEVINFO_DATA* dev, DWORD prop)
{
    std::vector<std::wstring> v = PropertyStrings(info, dev, prop);
    return v.empty() ? std::wstring() : v[0];
}

std::wstring KeyString(HKEY key, const wchar_t* name)
{
    DWORD type = 0, size = 0;
    if (RegQueryValueExW(key, name, NULL, &type, NULL, &size) != ERROR_SUCCESS || size == 0 || size > 16384 ||
        (type != REG_SZ && type != REG_EXPAND_SZ))
        return std::wstring();
    std::vector<wchar_t> buf(size / sizeof(wchar_t) + 2, 0);
    if (RegQueryValueExW(key, name, NULL, &type, (LPBYTE)&buf[0], &size) != ERROR_SUCCESS) return std::wstring();
    return Trim(std::wstring(&buf[0]));
}

// Driver dates are stored as "M-D-YYYY"; show them as "YYYY-MM-DD".
std::wstring IsoDate(const std::wstring& s)
{
    std::vector<std::wstring> parts = SplitList(s, s.find(L'/') != std::wstring::npos ? L'/' : L'-');
    unsigned long long m = 0, d = 0, y = 0;
    if (parts.size() != 3 || !ParseUInt(parts[0], &m) || !ParseUInt(parts[1], &d) || !ParseUInt(parts[2], &y) ||
        m < 1 || m > 12 || d < 1 || d > 31 || y < 1980)
        return s;
    SYSTEMTIME st;
    ZeroMemory(&st, sizeof(st));
    st.wYear = (WORD)y;
    st.wMonth = (WORD)m;
    st.wDay = (WORD)d;
    return FormatDate(st);
}

// Classes marked NoDisplayClass are hidden in Device Manager.
bool IsHiddenClass(const GUID& g)
{
    HKEY key = SetupDiOpenClassRegKey(&g, KEY_READ);
    if (key == INVALID_HANDLE_VALUE) return false;
    bool hidden = RegQueryValueExW(key, L"NoDisplayClass", NULL, NULL, NULL, NULL) == ERROR_SUCCESS;
    RegCloseKey(key);
    return hidden;
}

std::wstring ClassDescription(const GUID& g, const std::wstring& fallback)
{
    wchar_t buf[256];
    if (SetupDiGetClassDescriptionW(&g, buf, 256, NULL) && buf[0]) return buf;
    return fallback.empty() ? std::wstring(L"Other devices") : fallback;
}

} // namespace

std::vector<DriverDevice> EnumerateDevices()
{
    std::vector<DriverDevice> out;
    HDEVINFO info = SetupDiGetClassDevsW(NULL, NULL, NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (info == INVALID_HANDLE_VALUE) return out;

    SP_DEVINFO_DATA dev;
    for (DWORD i = 0; i < 4096; ++i) {
        ZeroMemory(&dev, sizeof(dev));
        dev.cbSize = sizeof(dev);
        if (!SetupDiEnumDeviceInfo(info, i, &dev)) break;

        ULONG status = 0, problem = 0;
        bool haveStatus = CM_Get_DevNode_Status(&status, &problem, dev.DevInst, 0) == CR_SUCCESS;
        if (haveStatus && (status & DN_NO_SHOW_IN_DM)) continue;

        DriverDevice d;
        d.classGuid = dev.ClassGuid;
        GUID nullGuid = GUID();
        if (SameGuid(d.classGuid, nullGuid)) d.classGuid = kUnknownClass;
        if (SameGuid(d.classGuid, kLegacyDriverClass) || IsHiddenClass(d.classGuid)) continue;

        d.className = ClassDescription(d.classGuid, PropertyString(info, &dev, SPDRP_CLASS));
        d.name = Pick(PropertyString(info, &dev, SPDRP_FRIENDLYNAME), PropertyString(info, &dev, SPDRP_DEVICEDESC));
        d.manufacturer = PropertyString(info, &dev, SPDRP_MFG);
        d.location = PropertyString(info, &dev, SPDRP_LOCATION_INFORMATION);
        d.service = PropertyString(info, &dev, SPDRP_SERVICE);
        d.hardwareIds = PropertyStrings(info, &dev, SPDRP_HARDWAREID);
        d.compatibleIds = PropertyStrings(info, &dev, SPDRP_COMPATIBLEIDS);

        wchar_t idBuf[MAX_DEVICE_ID_LEN + 1];
        if (SetupDiGetDeviceInstanceIdW(info, &dev, idBuf, MAX_DEVICE_ID_LEN + 1, NULL)) d.instanceId = idBuf;
        if (d.name.empty()) d.name = L"Unknown device";   // same as Device Manager

        if (haveStatus && (status & DN_HAS_PROBLEM)) {
            d.hasProblem = true;
            d.problem = problem;
            d.disabled = problem == CM_PROB_DISABLED;
        }

        HKEY drv = SetupDiOpenDevRegKey(info, &dev, DICS_FLAG_GLOBAL, 0, DIREG_DRV, KEY_READ);
        if (drv != INVALID_HANDLE_VALUE) {
            d.driverProvider = KeyString(drv, L"ProviderName");
            d.driverVersion = KeyString(drv, L"DriverVersion");
            d.driverDate = IsoDate(KeyString(drv, L"DriverDate"));
            d.infPath = KeyString(drv, L"InfPath");
            d.hasDriver = !d.infPath.empty() || !d.driverVersion.empty() || !d.driverProvider.empty();
            RegCloseKey(drv);
        }
        out.push_back(d);
    }
    SetupDiDestroyDeviceInfoList(info);
    return out;
}

std::wstring DeviceStatusText(const DriverDevice& d)
{
    if (!d.hasProblem) return L"Working properly";

    const wchar_t* text = NULL;
    switch (d.problem) {
    case 1:  text = L"Not configured correctly"; break;
    case 3:  text = L"Driver may be corrupted or out of memory"; break;
    case 10: text = L"Device cannot start"; break;
    case 12: text = L"Not enough free resources"; break;
    case 14: text = L"Restart needed"; break;
    case 18: text = L"Drivers need to be reinstalled"; break;
    case 19: text = L"Registry information is incomplete or damaged"; break;
    case 21: text = L"Windows is removing this device"; break;
    case 22: text = L"Disabled"; break;
    case 24: text = L"Not present, not working or missing drivers"; break;
    case 28: text = L"Drivers not installed"; break;
    case 29: text = L"Disabled in the BIOS/firmware"; break;
    case 31: text = L"Not working properly (driver could not load)"; break;
    case 32: text = L"Driver service is disabled"; break;
    case 37: text = L"Driver failed to initialise"; break;
    case 39: text = L"Driver is corrupted or missing"; break;
    case 41: text = L"Driver loaded but the hardware was not found"; break;
    case 43: text = L"Stopped: the device reported problems"; break;
    case 45: text = L"Not connected"; break;
    case 48: text = L"Driver blocked (known compatibility problem)"; break;
    case 52: text = L"Driver is not digitally signed"; break;
    }
    std::wstring s = text ? text : L"Problem";
    return s + L" (code " + UIntToStr(d.problem) + L")";
}

bool DeviceNeedsDriver(const DriverDevice& d)
{
    return !d.hasDriver || (d.hasProblem && !d.disabled);
}

std::wstring CurrentDriverText(const DriverDevice& d)
{
    if (!d.hasDriver) return (d.hasProblem && !d.disabled) ? L"None (needs a driver)" : L"None";
    std::wstring s = d.driverProvider;
    if (!d.driverVersion.empty()) s += (s.empty() ? L"" : L" ") + d.driverVersion;
    if (!d.driverDate.empty()) s += L" (" + d.driverDate + L")";
    if (d.hasProblem && !d.disabled) s += L", not working";
    return s.empty() ? std::wstring(L"Installed") : s;
}
