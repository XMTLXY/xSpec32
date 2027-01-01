// gui_about.cpp - "About" view: Windows logo + basic system summary, like winver /
// "View basic information about your computer".
//
// Everything is painted (no child controls). XP through 10 use the logo icons in
// res\logos (80 px frame). Windows 11 (no icon in the set) and anything unknown get a
// logo drawn with GDI polygons at 4x size and scaled down with HALFTONE.

#include <windows.h>
#include <commctrl.h>
#include <math.h>
#include "gui_about.h"
#include "gui_common.h"
#include "os_version.h"
#include "wmi_collect.h"
#include "resource.h"
#include "driver_install.h"
#include "driver_install_core.h"
#include "util.h"

namespace {

const wchar_t kClass[] = L"xSpec32_AboutPanel";
const int kIdRate = 600;
const UINT WM_APP_PLACE_RATE_BUTTON = WM_APP + 20;
const int kLogoSize = 80;
const int kSuper = 4;   // drawn-logo supersampling factor
const wchar_t kWeiUnsupportedTip[] =
    L"The Windows Experience Index isn't available on Windows XP or Windows Server.";
const wchar_t kWeiNotRatedTip[] =
    L"Windows hasn't rated this PC yet. To rate it, open a Command Prompt as administrator and run "
    L"\"winsat formal\" (laptops must be plugged in; it takes a few minutes), then click Rescan on the "
    L"Scan This PC tab.";

enum LogoStyle { LOGO_FLAG, LOGO_XP, LOGO_VISTA, LOGO_7, LOGO_8_10, LOGO_WIN11 };

struct Row {
    std::wstring label;
    std::wstring value;
};

struct AboutState {
    std::wstring title;      // "Windows 7"
    LogoStyle logo;
    bool ready;              // scan finished
    std::vector<Row> windowsRows;
    std::vector<Row> systemRows;
    std::vector<Row> weiRows;  // 5 subscores, then the base score
    bool weiSupported;         // Vista and newer (workstation); WinSAT still exists on 8.1 / 10 / 11
    bool weiRated;             // Windows has saved scores
    HWND tip;                  // balloon over the WEI section when it's greyed out or not rated
    HWND rateBtn;              // "Rate this PC" / "Re-run assessment" (runs winsat formal)
    bool winsatAvailable;      // winsat.exe exists on this PC
    bool rating;               // an assessment is running
    int weiHeadingY;           // where the WEI heading was last painted (-1 = not shown)
    HFONT titleFont;
    HICON logoIcon;          // NULL -> drawn logo
    HBITMAP oemLogo;         // PC maker's logo, NULL if the PC has none
};

AboutState g_state;

// ---- What Windows is this? ---------------------------------------------------

void DescribeWindows(const OsVersion& v, std::wstring* title, LogoStyle* logo)
{
    bool server = v.productType != VER_NT_WORKSTATION;
    unsigned ver = v.major * 100 + v.minor;
    *logo = LOGO_FLAG;

    if (!v.valid) { *title = L"Windows"; return; }
    if (ver == 500) { *title = server ? L"Windows 2000 Server" : L"Windows 2000"; return; }
    if (ver == 501) { *logo = LOGO_XP; *title = L"Windows XP"; return; }
    if (ver == 502) { *logo = LOGO_XP; *title = server ? L"Windows Server 2003" : L"Windows XP"; return; }   // XP x64 is 5.2
    if (ver == 600) { *logo = LOGO_VISTA; *title = server ? L"Windows Server 2008" : L"Windows Vista"; return; }
    if (ver == 601) { *logo = LOGO_7; *title = server ? L"Windows Server 2008 R2" : L"Windows 7"; return; }
    if (ver == 602) { *logo = LOGO_8_10; *title = server ? L"Windows Server 2012" : L"Windows 8"; return; }
    if (ver == 603) { *logo = LOGO_8_10; *title = server ? L"Windows Server 2012 R2" : L"Windows 8.1"; return; }
    if (v.major >= 10) {
        if (server) {
            *logo = v.build >= 26100 ? LOGO_WIN11 : LOGO_8_10;
            *title = v.build >= 26100 ? L"Windows Server 2025" : v.build >= 20348 ? L"Windows Server 2022"
                   : v.build >= 17763 ? L"Windows Server 2019" : L"Windows Server 2016";
        } else if (v.build >= 22000) {
            *logo = LOGO_WIN11;
            *title = L"Windows 11";
        } else {
            *logo = LOGO_8_10;
            *title = L"Windows 10";
        }
        return;
    }
    *title = L"Windows";
}

// ---- Logo drawing --------------------------------------------------------------

void FillPolygon(HDC dc, const POINT* pts, int n, COLORREF color)
{
    HBRUSH b = CreateSolidBrush(color);
    HGDIOBJ oldBrush = SelectObject(dc, b);
    HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
    Polygon(dc, pts, n);
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
    DeleteObject(b);
}

// XP / Vista / 7: the four-colour waving flag.
POINT FlagPoint(double u, double v, int size)
{
    const double pi = 3.14159265358979;
    double x = 0.04 + u * 0.84 + (1.0 - v) * 0.10;            // leans right
    double y = 0.10 + v * 0.74 - 0.07 * sin(pi * u * 1.2);    // waves
    POINT p = { (LONG)(x * size), (LONG)(y * size) };
    return p;
}

void DrawFlag(HDC dc, int size)
{
    static const COLORREF kColors[4] = {
        RGB(0xF2, 0x50, 0x22), RGB(0x7F, 0xBA, 0x00),   // red, green
        RGB(0x00, 0xA4, 0xEF), RGB(0xFF, 0xB9, 0x00)    // blue, yellow
    };
    const double gap = 0.05;
    const int steps = 16;
    for (int pane = 0; pane < 4; ++pane) {
        int c = pane % 2, r = pane / 2;
        double u0 = c ? 0.5 + gap / 2 : 0.0, u1 = c ? 1.0 : 0.5 - gap / 2;
        double v0 = r ? 0.5 + gap / 2 : 0.0, v1 = r ? 1.0 : 0.5 - gap / 2;
        POINT pts[steps * 4];
        int n = 0;
        for (int i = 0; i < steps; ++i) pts[n++] = FlagPoint(u0 + (u1 - u0) * i / steps, v0, size);
        for (int i = 0; i < steps; ++i) pts[n++] = FlagPoint(u1, v0 + (v1 - v0) * i / steps, size);
        for (int i = 0; i < steps; ++i) pts[n++] = FlagPoint(u1 - (u1 - u0) * i / steps, v1, size);
        for (int i = 0; i < steps; ++i) pts[n++] = FlagPoint(u0, v1 - (v1 - v0) * i / steps, size);
        FillPolygon(dc, pts, n, kColors[pane]);
    }
}

// 11: four flat squares.
void DrawSquares(HDC dc, int size)
{
    const double sq = 0.45, gap = 0.04, start = (1.0 - 2 * sq - gap) / 2;
    for (int pane = 0; pane < 4; ++pane) {
        int c = pane % 2, r = pane / 2;
        double x = start + c * (sq + gap), y = start + r * (sq + gap);
        RECT rc = { (LONG)(x * size), (LONG)(y * size), (LONG)((x + sq) * size), (LONG)((y + sq) * size) };
        HBRUSH b = CreateSolidBrush(RGB(0x00, 0x78, 0xD4));
        FillRect(dc, &rc, b);
        DeleteObject(b);
    }
}

// The icon for this logo style, or NULL if it has to be drawn.
HICON LoadLogoIcon(LogoStyle style)
{
    int id = 0;
    switch (style) {
    case LOGO_XP:    id = IDI_LOGO_XP; break;
    case LOGO_VISTA: id = IDI_LOGO_VISTA; break;
    case LOGO_7:     id = IDI_LOGO_7; break;
    case LOGO_8_10:  id = IDI_LOGO_8_10; break;
    default:         return NULL;
    }
    return (HICON)LoadImageW(g_hInst, MAKEINTRESOURCEW(id), IMAGE_ICON, kLogoSize, kLogoSize, 0);
}

void DrawLogo(HDC target, int x, int y, LogoStyle style, HICON icon, COLORREF background)
{
    if (icon) {
        DrawIconEx(target, x, y, icon, kLogoSize, kLogoSize, 0, NULL, DI_NORMAL);
        return;
    }

    int big = kLogoSize * kSuper;
    HDC mem = CreateCompatibleDC(target);
    HBITMAP bmp = CreateCompatibleBitmap(target, big, big);
    if (!mem || !bmp) {
        if (bmp) DeleteObject(bmp);
        if (mem) DeleteDC(mem);
        return;
    }
    HGDIOBJ old = SelectObject(mem, bmp);
    RECT all = { 0, 0, big, big };
    HBRUSH bg = CreateSolidBrush(background);
    FillRect(mem, &all, bg);
    DeleteObject(bg);

    if (style == LOGO_WIN11) DrawSquares(mem, big);
    else DrawFlag(mem, big);   // Windows 2000/unknown, or an icon that failed to load

    int oldMode = SetStretchBltMode(target, HALFTONE);
    POINT org;
    SetBrushOrgEx(target, 0, 0, &org);
    StretchBlt(target, x, y, kLogoSize, kLogoSize, mem, 0, 0, big, big, SRCCOPY);
    SetBrushOrgEx(target, org.x, org.y, NULL);
    SetStretchBltMode(target, oldMode);

    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
}

// ---- OEM logo ---------------------------------------------------------------------
// The PC maker's logo from System Properties. Vista+ register it under OEMInformation\Logo;
// XP uses System32\oemlogo.bmp. Both are usually 120x120 BMPs.

typedef BOOL (WINAPI *Wow64DisableFn)(PVOID*);
typedef BOOL (WINAPI *Wow64RevertFn)(PVOID);

HBITMAP LoadBmpFile(const std::wstring& path)
{
    return (HBITMAP)LoadImageW(NULL, path.c_str(), IMAGE_BITMAP, 0, 0, LR_LOADFROMFILE | LR_CREATEDIBSECTION);
}

HBITMAP LoadOemLogo()
{
    std::wstring path = RegReadString(HKEY_LOCAL_MACHINE,
                                      L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\OEMInformation", L"Logo");
    if (path.empty()) {
        wchar_t sys[MAX_PATH];
        UINT n = GetSystemDirectoryW(sys, MAX_PATH);
        if (n == 0 || n >= MAX_PATH) return NULL;
        path = std::wstring(sys) + L"\\oemlogo.bmp";
    }
    wchar_t expanded[MAX_PATH * 2];
    DWORD n = ExpandEnvironmentStringsW(path.c_str(), expanded, MAX_PATH * 2);
    if (n > 0 && n <= MAX_PATH * 2) path = expanded;

    HBITMAP bmp = LoadBmpFile(path);
    if (bmp || !Is64BitWindows()) return bmp;

    // We're 32-bit, so on 64-bit Windows "System32" is redirected to SysWOW64, which
    // usually doesn't have the logo. "Sysnative" reaches the real System32 (Vista+)...
    std::wstring upper = path;
    CharUpperBuffW(&upper[0], (DWORD)upper.size());
    size_t pos = upper.find(L"\\SYSTEM32\\");
    if (pos != std::wstring::npos) {
        bmp = LoadBmpFile(path.substr(0, pos) + L"\\Sysnative\\" + path.substr(pos + 10));
        if (bmp) return bmp;
    }
    // ...and XP x64 / Server 2003 can switch the redirection off instead.
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    Wow64DisableFn disable = k32 ? (Wow64DisableFn)(void*)GetProcAddress(k32, "Wow64DisableWow64FsRedirection") : NULL;
    Wow64RevertFn revert = k32 ? (Wow64RevertFn)(void*)GetProcAddress(k32, "Wow64RevertWow64FsRedirection") : NULL;
    PVOID old = NULL;
    if (disable && revert && disable(&old)) {
        bmp = LoadBmpFile(path);
        revert(old);
    }
    return bmp;
}

// Draws the OEM logo scaled to fit maxH, right-aligned at `right`; returns the width used.
int DrawOemLogo(HDC target, HBITMAP logo, int right, int centerY, int maxH)
{
    BITMAP bm;
    if (!logo || !GetObjectW(logo, sizeof(bm), &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0) return 0;
    int h = bm.bmHeight < maxH ? bm.bmHeight : maxH;
    int w = MulDiv(bm.bmWidth, h, bm.bmHeight);
    if (w > maxH * 2) {          // very wide logos: cap the width too
        w = maxH * 2;
        h = MulDiv(bm.bmHeight, w, bm.bmWidth);
    }
    HDC mem = CreateCompatibleDC(target);
    if (!mem) return 0;
    HGDIOBJ old = SelectObject(mem, logo);
    int oldMode = SetStretchBltMode(target, HALFTONE);
    POINT org;
    SetBrushOrgEx(target, 0, 0, &org);
    StretchBlt(target, right - w, centerY - h / 2, w, h, mem, 0, 0, bm.bmWidth, bm.bmHeight, SRCCOPY);
    SetBrushOrgEx(target, org.x, org.y, NULL);
    SetStretchBltMode(target, oldMode);
    SelectObject(mem, old);
    DeleteDC(mem);
    return w;
}

// ---- Data -----------------------------------------------------------------------

const SpecSection* FindSection(const DeviceInfo& d, const wchar_t* name)
{
    for (size_t i = 0; i < d.sections.size(); ++i)
        if (d.sections[i].name == name) return &d.sections[i];
    return NULL;
}

// "" for missing or "Unknown" values, so callers can skip them.
std::wstring Field(const SpecItem& item, const wchar_t* key)
{
    for (size_t i = 0; i < item.keys.size(); ++i)
        if (item.keys[i] == key) return item.values[i] == L"Unknown" ? std::wstring() : item.values[i];
    return std::wstring();
}

std::wstring Field(const DeviceInfo& d, const wchar_t* section, const wchar_t* key)
{
    const SpecSection* s = FindSection(d, section);
    return (s && !s->items.empty()) ? Field(s->items[0], key) : std::wstring();
}

std::wstring JoinNonEmpty(const std::wstring& a, const std::wstring& b, const wchar_t* sep)
{
    if (a.empty()) return b;
    if (b.empty()) return a;
    return a + sep + b;
}

void BuildRows(const ScanResult& r)
{
    const DeviceInfo& d = r.info;
    std::vector<Row>& win = g_state.windowsRows;
    std::vector<Row>& sys = g_state.systemRows;
    win.clear();
    sys.clear();

    // Windows edition
    std::wstring edition = Field(d, L"Operating System", L"Name");
    if (StartsWithNoCase(edition, L"Microsoft ")) edition = edition.substr(10);

    std::wstring build = Field(d, L"Operating System", L"Build");
    std::wstring display = Field(d, L"Operating System", L"Display Version");
    std::wstring sp = Field(d, L"Operating System", L"Service Pack");
    std::wstring version;
    if (!display.empty()) version = display + (build.empty() ? L"" : L" (OS build " + build + L")");
    else version = build.empty() ? Field(d, L"Operating System", L"Version") : L"Build " + build;
    if (!sp.empty() && sp != L"None") version = JoinNonEmpty(version, sp, L", ");

    std::wstring arch = Field(d, L"Operating System", L"Architecture");
    Row rows1[] = {
        { L"Edition:", edition },
        { L"Version:", version },
        { L"System type:", arch.empty() ? arch : arch + L" operating system" },
        { L"Installed on:", Field(d, L"Operating System", L"Install Date") },
    };
    for (size_t i = 0; i < sizeof(rows1) / sizeof(rows1[0]); ++i) win.push_back(rows1[i]);

    // Processor (with "2 x" for multi-socket machines)
    std::wstring cpu;
    if (const SpecSection* s = FindSection(d, L"Processor")) {
        if (!s->items.empty()) {
            const SpecItem& c = s->items[0];
            cpu = Field(c, L"Name");
            std::wstring cores = Field(c, L"Cores"), threads = Field(c, L"Threads");
            std::wstring detail = JoinNonEmpty(cores.empty() ? cores : cores + L" cores",
                                               threads.empty() ? threads : threads + L" threads", L", ");
            if (!detail.empty()) cpu += L"  (" + detail + L")";
            if (s->items.size() > 1) cpu = UIntToStr(s->items.size()) + L" x " + cpu;
        }
    }

    // Memory: installed vs usable, like the Windows System page
    std::wstring ram;
    if (r.installedRam) {
        ram = FormatBytesBinary(r.installedRam);
        if (r.usableRam && FormatBytesBinary(r.usableRam) != ram)
            ram += L" (" + FormatBytesBinary(r.usableRam) + L" usable)";
    } else {
        ram = Field(d, L"System", L"Total RAM");
    }

    std::wstring gpu;
    if (const SpecSection* s = FindSection(d, L"Graphics")) {
        for (size_t i = 0; i < s->items.size(); ++i) {
            std::wstring name = Field(s->items[i], L"Name"), vram = Field(s->items[i], L"VRAM");
            if (name.empty()) continue;
            if (!vram.empty()) name += L" (" + vram + L")";
            gpu = JoinNonEmpty(gpu, name, L"; ");
        }
    }

    Row rows2[] = {
        { L"Manufacturer:", Field(d, L"System", L"Manufacturer") },
        { L"Model:", Field(d, L"System", L"Model") },
        { L"Processor:", cpu },
        { L"Installed RAM:", ram },
        { L"Graphics:", gpu },
        { L"Motherboard:", JoinNonEmpty(Field(d, L"Motherboard", L"Manufacturer"), Field(d, L"Motherboard", L"Model"), L" ") },
        { L"Computer name:", Field(d, L"System", L"Hostname") },
    };
    for (size_t i = 0; i < sizeof(rows2) / sizeof(rows2[0]); ++i) sys.push_back(rows2[i]);
    if (FindSection(d, L"Battery")) {   // laptops only: first battery's health, before the computer name
        Row battery = { L"Battery health:", Field(d, L"Battery", L"Health") };
        sys.insert(sys.end() - 1, battery);
    }

    for (size_t i = 0; i < win.size(); ++i) win[i].value = OrUnknown(win[i].value);
    for (size_t i = 0; i < sys.size(); ++i) sys[i].value = OrUnknown(sys[i].value);

    // Windows Experience Index, labelled like Windows 7's performance page.
    const WeiScores& s = r.wei;
    bool rated = s.found && s.state != 3 && !s.base.empty();
    Row rows3[] = {
        { L"Processor:", s.cpu }, { L"Memory (RAM):", s.memory }, { L"Graphics:", s.graphics },
        { L"Gaming graphics:", s.gaming }, { L"Primary hard disk:", s.disk }, { L"Base score:", s.base },
    };
    std::vector<Row>& wei = g_state.weiRows;
    wei.assign(rows3, rows3 + sizeof(rows3) / sizeof(rows3[0]));
    for (size_t i = 0; i < wei.size(); ++i) {
        if (!g_state.weiSupported) wei[i].value = L"\x2014";          // em dash
        else if (!rated) wei[i].value = L"Not rated";
        else if (wei[i].value.empty()) wei[i].value = L"Unknown";
    }
    if (g_state.weiSupported && rated && s.state == 2) wei.back().value += L" (out of date)";
    g_state.weiRated = rated;

    // The balloon explains a greyed-out section, or how to get a rating.
    if (g_state.tip) {
        TOOLINFOW ti;
        ZeroMemory(&ti, sizeof(ti));
        ti.cbSize = TTTOOLINFOW_V2_SIZE;
        ti.hwnd = GetParent(g_state.tip);
        ti.uId = 1;
        ti.lpszText = (LPWSTR)(g_state.weiSupported ? kWeiNotRatedTip : kWeiUnsupportedTip);
        SendMessageW(g_state.tip, TTM_UPDATETIPTEXTW, 0, (LPARAM)&ti);
    }

    g_state.ready = true;
}

// ---- Painting ---------------------------------------------------------------------

int DrawSection(HDC dc, int y, int width, int lineH, const wchar_t* heading, const std::vector<Row>& rows)
{
    const int left = 24, labelW = 130;
    SelectObject(dc, g_fontBold);
    SetTextColor(dc, GetSysColor(COLOR_HOTLIGHT));
    RECT h = { left, y, width - 24, y + lineH };
    DrawTextW(dc, heading, -1, &h, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX | DT_VCENTER);
    y += lineH + 2;

    SelectObject(dc, g_font);
    for (size_t i = 0; i < rows.size(); ++i) {
        SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
        RECT lr = { left + 16, y, left + 16 + labelW, y + lineH };
        DrawTextW(dc, rows[i].label.c_str(), -1, &lr, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX | DT_VCENTER);
        SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
        RECT vr = { left + 16 + labelW, y, width - 24, y + lineH };
        DrawTextW(dc, rows[i].value.c_str(), -1, &vr,
                  DT_LEFT | DT_SINGLELINE | DT_NOPREFIX | DT_VCENTER | DT_END_ELLIPSIS);
        y += lineH;
    }
    return y + lineH / 2;
}

// Windows Experience Index: two columns of three (subscores, then base score last, in bold).
// Everything is grey when this Windows has no WEI. Returns the section's bounds.
RECT DrawWeiSection(HDC dc, int y, int width, int lineH)
{
    const int left = 24, labelW = 130, valueW = 120, colW = 16 + labelW + valueW + 24;
    bool off = !g_state.weiSupported;
    RECT bounds = { left, y, left + 16 + colW + labelW + valueW, y };

    SelectObject(dc, g_fontBold);
    SetTextColor(dc, GetSysColor(off ? COLOR_GRAYTEXT : COLOR_HOTLIGHT));
    RECT h = { left, y, width - 24, y + lineH };
    DrawTextW(dc, L"Windows Experience Index", -1, &h, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX | DT_VCENTER);
    y += lineH + 2;

    const std::vector<Row>& rows = g_state.weiRows;
    for (size_t i = 0; i < rows.size(); ++i) {
        int col = (int)(i / 3), row = (int)(i % 3);
        int x = left + 16 + col * colW, ry = y + row * lineH;
        bool base = i + 1 == rows.size();

        SelectObject(dc, base && !off ? g_fontBold : g_font);
        SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
        RECT lr = { x, ry, x + labelW, ry + lineH };
        DrawTextW(dc, rows[i].label.c_str(), -1, &lr, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX | DT_VCENTER);
        SetTextColor(dc, GetSysColor(off ? COLOR_GRAYTEXT : COLOR_WINDOWTEXT));
        RECT vr = { x + labelW, ry, x + labelW + valueW, ry + lineH };
        DrawTextW(dc, rows[i].value.c_str(), -1, &vr, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX | DT_VCENTER | DT_END_ELLIPSIS);
    }
    SelectObject(dc, g_font);
    bounds.bottom = y + 3 * lineH;
    return bounds;
}

// Points the balloon tooltip at the greyed-out WEI section (or nowhere).
void SetTipRect(HWND panel, const RECT& r)
{
    if (!g_state.tip) return;
    TOOLINFOW ti;
    ZeroMemory(&ti, sizeof(ti));
    ti.cbSize = TTTOOLINFOW_V2_SIZE;
    ti.hwnd = panel;
    ti.uId = 1;
    ti.rect = r;
    SendMessageW(g_state.tip, TTM_NEWTOOLRECTW, 0, (LPARAM)&ti);
}

void CreateWeiTip(HWND panel)
{
    g_state.tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL,
                                  WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX | TTS_BALLOON,
                                  CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                                  panel, NULL, g_hInst, NULL);
    if (!g_state.tip) return;
    TOOLINFOW ti;
    ZeroMemory(&ti, sizeof(ti));
    ti.cbSize = TTTOOLINFOW_V2_SIZE;   // accepted by both comctl32 v5 and v6
    ti.uFlags = TTF_SUBCLASS;
    ti.hwnd = panel;
    ti.uId = 1;
    ti.lpszText = (LPWSTR)kWeiUnsupportedTip;
    SendMessageW(g_state.tip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    SendMessageW(g_state.tip, TTM_SETMAXTIPWIDTH, 0, 320);
    SendMessageW(g_state.tip, TTM_SETDELAYTIME, TTDT_AUTOPOP, 15000);
}

void Paint(HWND hwnd, HDC target)
{
    RECT rc;
    GetClientRect(hwnd, &rc);
    if (rc.right <= 0 || rc.bottom <= 0) return;

    // Double-buffered so resizing doesn't flicker.
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bmp = CreateCompatibleBitmap(target, rc.right, rc.bottom);
    HGDIOBJ oldBmp = SelectObject(dc, bmp);
    COLORREF bgColor = GetSysColor(COLOR_WINDOW);
    FillRect(dc, &rc, GetSysColorBrush(COLOR_WINDOW));
    SetBkMode(dc, TRANSPARENT);
    HGDIOBJ oldFont = SelectObject(dc, g_font);

    TEXTMETRICW tm;
    GetTextMetricsW(dc, &tm);
    int lineH = tm.tmHeight + 8;

    // Banner: logo + Windows name
    const int logoX = 24, logoY = 20;
    DrawLogo(dc, logoX, logoY, g_state.logo, g_state.logoIcon, bgColor);

    // PC maker's logo on the far right; the text stops short of it.
    int oemW = DrawOemLogo(dc, g_state.oemLogo, rc.right - 24, logoY + kLogoSize / 2, kLogoSize + 10);
    int textRight = rc.right - 24 - (oemW ? oemW + 16 : 0);

    int textX = logoX + kLogoSize + 20;
    SelectObject(dc, g_state.titleFont ? g_state.titleFont : g_fontBold);
    SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
    RECT tr = { textX, logoY + 2, textRight, logoY + kLogoSize / 2 + 12 };
    DrawTextW(dc, g_state.title.c_str(), -1, &tr, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX | DT_BOTTOM | DT_END_ELLIPSIS);

    SelectObject(dc, g_font);
    SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
    std::wstring sub = g_state.ready ? g_state.windowsRows[0].value + L"    " + g_state.windowsRows[1].value
                                     : std::wstring(L"Reading system information...");
    RECT sr = { textX, logoY + kLogoSize / 2 + 16, textRight, logoY + kLogoSize / 2 + 16 + lineH };
    DrawTextW(dc, sub.c_str(), -1, &sr, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);

    int y = logoY + kLogoSize + 18;
    HPEN pen = CreatePen(PS_SOLID, 1, GetSysColor(COLOR_3DSHADOW));
    HGDIOBJ oldPen = SelectObject(dc, pen);
    MoveToEx(dc, 24, y, NULL);
    LineTo(dc, rc.right - 24, y);
    SelectObject(dc, oldPen);
    DeleteObject(pen);
    y += 14;

    RECT tipRect = { 0, 0, 0, 0 };
    int headingY = -1;
    if (g_state.ready) {
        y = DrawSection(dc, y, rc.right, lineH, L"Windows edition", g_state.windowsRows);
        y = DrawSection(dc, y, rc.right, lineH, L"System", g_state.systemRows);
        headingY = y;
        RECT wei = DrawWeiSection(dc, y, rc.right, lineH);
        if (!g_state.weiSupported || !g_state.weiRated) tipRect = wei;
    } else {
        SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
        RECT wr = { 24, y, rc.right - 24, y + lineH };
        DrawTextW(dc, L"Scanning this PC, please wait...", -1, &wr, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);
    }

    SetTipRect(hwnd, tipRect);
    // The button sits on the WEI heading line; move it after painting, not during.
    if (headingY != g_state.weiHeadingY) {
        g_state.weiHeadingY = headingY;
        PostMessageW(hwnd, WM_APP_PLACE_RATE_BUTTON, 0, 0);
    }

    BitBlt(target, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldFont);
    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
}

// ---- "Rate this PC" (Experience Index assessment) ---------------------------------------

void UpdateRateButton(HWND panel)
{
    if (!g_state.rateBtn) return;
    bool show = g_state.ready && g_state.winsatAvailable && g_state.weiHeadingY >= 0;
    if (show) {
        RECT rc;
        GetClientRect(panel, &rc);
        const int w = 150, h = 24;
        MoveWindow(g_state.rateBtn, rc.right - 24 - w, g_state.weiHeadingY - 2, w, h, TRUE);
        SetWindowTextW(g_state.rateBtn, g_state.rating ? L"Rating this PC..." :
                                        g_state.weiRated ? L"Re-run assessment" : L"Rate this PC");
        EnableWindow(g_state.rateBtn, !g_state.rating);
    }
    ShowWindow(g_state.rateBtn, show ? SW_SHOWNA : SW_HIDE);
}

void RatePc(HWND panel)
{
    if (g_state.rating) return;
    SYSTEM_POWER_STATUS ps;
    if (GetSystemPowerStatus(&ps) && ps.ACLineStatus == 0) {
        Gui_Message(panel, L"Plug this PC in first. Windows won't run the assessment on battery power.", MB_ICONINFORMATION);
        return;
    }
    if (Gui_Message(panel, L"Rate this PC with the Windows System Assessment Tool (winsat formal)?\n\n"
                           L"- It takes about 1 to 5 minutes.\n"
                           L"- It needs administrator permission.\n"
                           L"- The screen may flicker during the graphics tests; avoid using the PC until it's done.",
                    MB_YESNO | MB_ICONQUESTION) != IDYES)
        return;
    std::wstring err;
    if (!StartWinsatJob(panel, &err)) {
        Gui_Message(panel, L"The assessment couldn't start.\n\n" + err, MB_ICONWARNING);
        return;
    }
    g_state.rating = true;
    UpdateRateButton(panel);
}

void OnRateDone(HWND panel, DWORD code)
{
    g_state.rating = false;
    UpdateRateButton(panel);
    Gui_Message(panel, DriverJobResultText(code, JOB_WINSAT), code == 0 ? MB_ICONINFORMATION : MB_ICONWARNING);
    // Re-read everything so the new scores show (the main window passes this to the scan).
    PostMessageW(GetParent(panel), WM_APP_START_SCAN, 0, 0);
}

HFONT CreateTitleFont(HWND hwnd)
{
    LOGFONTW lf;
    if (!GetObjectW(g_font, sizeof(lf), &lf)) return NULL;
    HDC dc = GetDC(hwnd);
    lf.lfHeight = -MulDiv(20, GetDeviceCaps(dc, LOGPIXELSY), 72);
    ReleaseDC(hwnd, dc);
    lf.lfWidth = 0;
    lf.lfWeight = FW_NORMAL;
    return CreateFontIndirectW(&lf);
}

LRESULT CALLBACK PanelProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE: {
        OsVersion v = GetRealOsVersion();
        DescribeWindows(v, &g_state.title, &g_state.logo);
        // Vista, 7 and 8 show the Experience Index; 8.1 / 10 / 11 hid it, but WinSAT still runs
        // and saves its scores, so they're shown here too (like Winaero Tweaker). Not on XP/Server.
        g_state.weiSupported = v.valid && v.productType == VER_NT_WORKSTATION && v.major >= 6;
        g_state.winsatAvailable = g_state.weiSupported && !WinsatPath().empty();
        g_state.rating = false;
        g_state.weiHeadingY = -1;
        g_state.rateBtn = Gui_Create(L"BUTTON", L"Rate this PC", WS_TABSTOP | BS_PUSHBUTTON, 0, hwnd, kIdRate);
        CreateWeiTip(hwnd);
        g_state.ready = false;
        g_state.titleFont = CreateTitleFont(hwnd);
        g_state.logoIcon = LoadLogoIcon(g_state.logo);
        g_state.oemLogo = LoadOemLogo();
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;   // WM_PAINT covers everything

    case WM_SIZE:
        InvalidateRect(hwnd, NULL, FALSE);
        UpdateRateButton(hwnd);
        return 0;

    case WM_APP_PLACE_RATE_BUTTON:
        UpdateRateButton(hwnd);
        return 0;

    case WM_COMMAND:
        if (LOWORD(wParam) == kIdRate) RatePc(hwnd);
        return 0;

    case WM_APP_DRIVER_JOB_DONE:
        if ((lParam & 0xFF) == JOB_WINSAT) OnRateDone(hwnd, (DWORD)wParam);
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        Paint(hwnd, dc);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_DESTROY:
        if (g_state.titleFont) DeleteObject(g_state.titleFont);
        g_state.titleFont = NULL;
        if (g_state.logoIcon) DestroyIcon(g_state.logoIcon);
        if (g_state.oemLogo) DeleteObject(g_state.oemLogo);
        g_state.oemLogo = NULL;
        g_state.logoIcon = NULL;
        if (g_state.tip) DestroyWindow(g_state.tip);
        g_state.tip = NULL;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

bool AboutPanel_Register()
{
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = PanelProc;
    wc.hInstance = g_hInst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.lpszClassName = kClass;
    return RegisterClassExW(&wc) != 0;
}

HWND AboutPanel_Create(HWND parent)
{
    // CLIPCHILDREN: the painted page mustn't draw over the "Rate this PC" button.
    return CreateWindowExW(WS_EX_CONTROLPARENT, kClass, L"", WS_CHILD | WS_CLIPCHILDREN, 0, 0, 0, 0,
                           parent, NULL, g_hInst, NULL);
}

void AboutPanel_SetScan(HWND panel, const ScanResult& r)
{
    BuildRows(r);
    InvalidateRect(panel, NULL, FALSE);
    UpdateRateButton(panel);   // "Rate this PC" vs "Re-run assessment"
}
