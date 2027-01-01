// battery.cpp - laptop battery details and health, read from the battery driver.
//
// Enumerates battery device interfaces (GUID_DEVICE_BATTERY) with SetupAPI, opens each one and
// asks it with IOCTL_BATTERY_QUERY_TAG / _INFORMATION / _STATUS, like Microsoft's battery sample
// and BatteryInfoView. All of this exists on XP. The structures are declared here because
// batclass.h is a DDK header.

#include <windows.h>
#include <winioctl.h>
#include <setupapi.h>
#include "battery.h"
#include "util.h"

namespace {

// {72631e54-78a4-11d0-bcf7-00aa00b7b32a}
const GUID kBatteryInterface = { 0x72631e54, 0x78a4, 0x11d0, { 0xbc, 0xf7, 0x00, 0xaa, 0x00, 0xb7, 0xb3, 0x2a } };

const DWORD kFileDeviceBattery = 0x00000029;
const DWORD kIoctlQueryTag = CTL_CODE(kFileDeviceBattery, 0x10, METHOD_BUFFERED, FILE_READ_ACCESS);
const DWORD kIoctlQueryInformation = CTL_CODE(kFileDeviceBattery, 0x11, METHOD_BUFFERED, FILE_READ_ACCESS);
const DWORD kIoctlQueryStatus = CTL_CODE(kFileDeviceBattery, 0x13, METHOD_BUFFERED, FILE_READ_ACCESS);

enum InfoLevel {
    BatteryInformation = 0, BatteryDeviceName = 4, BatteryManufactureDate = 5,
    BatteryManufactureName = 6, BatterySerialNumber = 8
};

const DWORD kSystemBattery = 0x80000000;     // BATTERY_SYSTEM_BATTERY
const DWORD kCapacityRelative = 0x40000000;  // BATTERY_CAPACITY_RELATIVE
const DWORD kUnknownCapacity = 0xFFFFFFFF;   // BATTERY_UNKNOWN_CAPACITY

struct QueryInformation {   // BATTERY_QUERY_INFORMATION
    ULONG tag;
    DWORD level;
    LONG atRate;
};

struct Information {        // BATTERY_INFORMATION
    ULONG capabilities;
    UCHAR technology;
    UCHAR reserved[3];
    UCHAR chemistry[4];
    ULONG designedCapacity;
    ULONG fullChargedCapacity;
    ULONG defaultAlert1;
    ULONG defaultAlert2;
    ULONG criticalBias;
    ULONG cycleCount;
};

struct WaitStatus {         // BATTERY_WAIT_STATUS
    ULONG tag;
    ULONG timeout;
    ULONG powerState;
    ULONG lowCapacity;
    ULONG highCapacity;
};

struct Status {             // BATTERY_STATUS
    ULONG powerState;
    ULONG capacity;
    ULONG voltage;
    LONG rate;
};

struct ManufactureDate {    // BATTERY_MANUFACTURE_DATE
    UCHAR day;
    UCHAR month;
    USHORT year;
};

std::wstring QueryString(HANDLE h, ULONG tag, InfoLevel level)
{
    QueryInformation q = { tag, (DWORD)level, 0 };
    wchar_t buf[256];
    ZeroMemory(buf, sizeof(buf));
    DWORD got = 0;
    if (!DeviceIoControl(h, kIoctlQueryInformation, &q, sizeof(q), buf, sizeof(buf) - sizeof(wchar_t), &got, NULL))
        return std::wstring();
    return Trim(std::wstring(buf, got / sizeof(wchar_t)).c_str());
}

std::wstring ChemistryName(const UCHAR c[4])
{
    char raw[5] = { (char)c[0], (char)c[1], (char)c[2], (char)c[3], 0 };
    std::string s = raw;
    while (!s.empty() && (s[s.size() - 1] == ' ' || s[s.size() - 1] == 0)) s.erase(s.size() - 1);
    if (s.empty()) return std::wstring();
    // Normalise the common 4-letter codes.
    if (lstrcmpiA(s.c_str(), "LION") == 0 || lstrcmpiA(s.c_str(), "LI-I") == 0) return L"Li-ion";
    if (lstrcmpiA(s.c_str(), "LIP") == 0 || lstrcmpiA(s.c_str(), "LIPO") == 0) return L"Li-polymer";
    if (lstrcmpiA(s.c_str(), "NIMH") == 0) return L"NiMH";
    if (lstrcmpiA(s.c_str(), "NICD") == 0) return L"NiCd";
    if (lstrcmpiA(s.c_str(), "PBAC") == 0) return L"Lead acid";
    std::wstring w;
    for (size_t i = 0; i < s.size(); ++i) w += (wchar_t)(unsigned char)s[i];
    return w;
}

bool ReadOne(const wchar_t* path, BatteryInfo* out)
{
    HANDLE h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;

    bool ok = false;
    DWORD wait = 0;
    ULONG tag = 0;
    DWORD got = 0;
    if (DeviceIoControl(h, kIoctlQueryTag, &wait, sizeof(wait), &tag, sizeof(tag), &got, NULL) && tag != 0) {
        QueryInformation q = { tag, BatteryInformation, 0 };
        Information bi;
        ZeroMemory(&bi, sizeof(bi));
        if (DeviceIoControl(h, kIoctlQueryInformation, &q, sizeof(q), &bi, sizeof(bi), &got, NULL) &&
            (bi.capabilities & kSystemBattery)) {
            ok = true;
            out->relative = (bi.capabilities & kCapacityRelative) != 0;
            out->designCapacity = bi.designedCapacity == kUnknownCapacity ? 0 : bi.designedCapacity;
            out->fullChargeCapacity = bi.fullChargedCapacity == kUnknownCapacity ? 0 : bi.fullChargedCapacity;
            out->cycleCount = bi.cycleCount;
            out->chemistry = ChemistryName(bi.chemistry);
            out->name = QueryString(h, tag, BatteryDeviceName);
            out->manufacturer = QueryString(h, tag, BatteryManufactureName);
            out->serial = QueryString(h, tag, BatterySerialNumber);

            ManufactureDate md;
            ZeroMemory(&md, sizeof(md));
            QueryInformation qd = { tag, BatteryManufactureDate, 0 };
            if (DeviceIoControl(h, kIoctlQueryInformation, &qd, sizeof(qd), &md, sizeof(md), &got, NULL) &&
                md.year >= 1990 && md.year <= 2100 && md.month >= 1 && md.month <= 12 && md.day >= 1 && md.day <= 31) {
                SYSTEMTIME st;
                ZeroMemory(&st, sizeof(st));
                st.wYear = md.year;
                st.wMonth = md.month;
                st.wDay = md.day;
                out->manufactureDate = FormatDate(st);
            }

            WaitStatus ws = { tag, 0, 0, 0, 0 };
            Status s;
            ZeroMemory(&s, sizeof(s));
            if (DeviceIoControl(h, kIoctlQueryStatus, &ws, sizeof(ws), &s, sizeof(s), &got, NULL)) {
                out->haveStatus = true;
                out->powerState = s.powerState;
                out->currentCapacity = s.capacity;
            }
        }
    }
    CloseHandle(h);
    return ok;
}

} // namespace

std::vector<BatteryInfo> ReadBatteries()
{
    std::vector<BatteryInfo> out;
    HDEVINFO info = SetupDiGetClassDevsW(&kBatteryInterface, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (info == INVALID_HANDLE_VALUE) return out;
    for (DWORD i = 0; i < 16; ++i) {
        SP_DEVICE_INTERFACE_DATA did;
        ZeroMemory(&did, sizeof(did));
        did.cbSize = sizeof(did);
        if (!SetupDiEnumDeviceInterfaces(info, NULL, &kBatteryInterface, i, &did)) break;
        DWORD size = 0;
        SetupDiGetDeviceInterfaceDetailW(info, &did, NULL, 0, &size, NULL);
        if (size == 0 || size > 4096) continue;
        std::vector<BYTE> buf(size);
        SP_DEVICE_INTERFACE_DETAIL_DATA_W* detail = (SP_DEVICE_INTERFACE_DETAIL_DATA_W*)&buf[0];
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(info, &did, detail, size, NULL, NULL)) continue;
        BatteryInfo b;
        if (ReadOne(detail->DevicePath, &b)) out.push_back(b);
    }
    SetupDiDestroyDeviceInfoList(info);
    return out;
}

int BatteryHealthPercent(const BatteryInfo& b)
{
    if (b.designCapacity == 0 || b.fullChargeCapacity == 0) return -1;
    unsigned long long pct = (unsigned long long)b.fullChargeCapacity * 100 / b.designCapacity;
    if (pct > 110) return -1;   // nonsense figures from some old firmware
    return pct > 100 ? 100 : (int)pct;
}

std::wstring BatteryHealthRating(int percent)
{
    if (percent < 0) return std::wstring();
    if (percent >= 80) return L"Good";
    if (percent >= 60) return L"Fair";
    if (percent >= 40) return L"Poor";
    return L"Replace";
}
