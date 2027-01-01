// gui_common.cpp - fonts, control creation and the shared "specs" list view.

#include <windows.h>
#include <commctrl.h>
#include "gui_common.h"
#include "software.h"
#include "util.h"

HINSTANCE g_hInst = NULL;
HFONT g_font = NULL;
HFONT g_fontBold = NULL;

static bool g_ownFonts = false;

void Gui_InitFonts()
{
    // With WINVER 0x0501 this is the XP-sized struct, which every later Windows accepts.
    NONCLIENTMETRICSW ncm;
    ZeroMemory(&ncm, sizeof(ncm));
    ncm.cbSize = sizeof(ncm);
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0)) {
        g_font = CreateFontIndirectW(&ncm.lfMessageFont);
        ncm.lfMessageFont.lfWeight = FW_BOLD;
        g_fontBold = CreateFontIndirectW(&ncm.lfMessageFont);
    }
    if (g_font && g_fontBold) {
        g_ownFonts = true;
    } else {
        if (g_font) DeleteObject(g_font);
        if (g_fontBold) DeleteObject(g_fontBold);
        g_font = g_fontBold = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    }
}

void Gui_FreeFonts()
{
    if (g_ownFonts) {
        DeleteObject(g_font);
        DeleteObject(g_fontBold);
    }
    g_font = g_fontBold = NULL;
    g_ownFonts = false;
}

HWND Gui_Create(const wchar_t* cls, const wchar_t* text, DWORD style, DWORD exStyle, HWND parent, int id)
{
    HWND h = CreateWindowExW(exStyle, cls, text, style | WS_CHILD, 0, 0, 0, 0, parent,
                             (HMENU)(INT_PTR)id, g_hInst, NULL);
    if (h) SendMessageW(h, WM_SETFONT, (WPARAM)g_font, FALSE);
    return h;
}

std::wstring Gui_GetText(HWND h)
{
    int n = GetWindowTextLengthW(h);
    if (n <= 0) return std::wstring();
    std::wstring s(n + 1, L'\0');
    n = GetWindowTextW(h, &s[0], n + 1);
    s.resize(n > 0 ? n : 0);
    return s;
}

int Gui_Message(HWND owner, const std::wstring& text, UINT flags)
{
    HWND top = owner ? GetAncestor(owner, GA_ROOT) : NULL;
    return MessageBoxW(top, text.c_str(), APP_NAME, flags);
}

HWND SpecList_Create(HWND parent, int id)
{
    HWND lv = Gui_Create(WC_LISTVIEWW, L"",
                         WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER,
                         WS_EX_CLIENTEDGE, parent, id);
    if (!lv) return NULL;
    ListView_SetExtendedListViewStyle(lv, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_LABELTIP);

    LVCOLUMNW col;
    ZeroMemory(&col, sizeof(col));
    col.mask = LVCF_TEXT | LVCF_WIDTH;
    col.cx = 200;
    col.pszText = (LPWSTR)L"Property";
    ListView_InsertColumn(lv, 0, &col);
    col.cx = 400;
    col.pszText = (LPWSTR)L"Value";
    ListView_InsertColumn(lv, 1, &col);
    return lv;
}

static void AddRow(HWND lv, const std::wstring& name, const std::wstring& value, bool heading)
{
    LVITEMW it;
    ZeroMemory(&it, sizeof(it));
    it.mask = LVIF_TEXT | LVIF_PARAM;
    it.iItem = ListView_GetItemCount(lv);
    it.pszText = (LPWSTR)name.c_str();
    it.lParam = heading ? 1 : 0;
    int idx = ListView_InsertItem(lv, &it);
    if (idx >= 0 && !value.empty()) ListView_SetItemText(lv, idx, 1, (LPWSTR)value.c_str());
}

void SpecList_Fill(HWND lv, const DeviceInfo& d, bool withFileInfo)
{
    SendMessageW(lv, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(lv);

    if (withFileInfo) {
        AddRow(lv, L"Saved Device", L"", true);
        AddRow(lv, L"    Category", OrUnknown(d.category), false);
        AddRow(lv, L"    Nickname", d.nickname.empty() ? std::wstring(L"(none)") : d.nickname, false);
        AddRow(lv, L"    Hostname", OrUnknown(d.hostname), false);
        AddRow(lv, L"    Scan Date", OrUnknown(d.scanDate), false);
        AddRow(lv, L"    App Version", OrUnknown(d.appVersion), false);
    }
    for (size_t s = 0; s < d.sections.size(); ++s) {
        const SpecSection& sec = d.sections[s];
        for (size_t i = 0; i < sec.items.size(); ++i) {
            std::wstring title = sec.name;
            if (sec.items.size() > 1) title += L" " + UIntToStr(i + 1);
            AddRow(lv, title, L"", true);
            const SpecItem& item = sec.items[i];
            for (size_t k = 0; k < item.keys.size(); ++k)
                AddRow(lv, L"    " + item.keys[k], item.values[k], false);
        }
    }

    if (withFileInfo) {
        std::vector<SoftwareLine> software;
        Software_List(d.software, &software);
        AddRow(lv, L"Software",
               software.empty() ? std::wstring(L"none yet (Edit Software... adds programs)")
                                : UIntToStr(software.size()) + (software.size() == 1 ? L" program" : L" programs"),
               true);
        for (size_t i = 0; i < software.size(); ++i) {
            std::wstring value = software[i].category;
            if (!software[i].version.empty()) value = software[i].version + L"  -  " + value;
            AddRow(lv, L"    " + software[i].name, value, false);
        }
    }

    SendMessageW(lv, WM_SETREDRAW, TRUE, 0);
    SpecList_FitColumns(lv);
    InvalidateRect(lv, NULL, TRUE);
}

void SpecList_Message(HWND lv, const std::wstring& msg)
{
    ListView_DeleteAllItems(lv);
    if (!msg.empty()) AddRow(lv, msg, L"", false);
}

void SpecList_FitColumns(HWND lv)
{
    ListView_SetColumnWidth(lv, 1, LVSCW_AUTOSIZE_USEHEADER);   // last column fills the rest
}

LRESULT SpecList_CustomDraw(LPARAM lParam)
{
    NMLVCUSTOMDRAW* cd = (NMLVCUSTOMDRAW*)lParam;
    switch (cd->nmcd.dwDrawStage) {
    case CDDS_PREPAINT:
        return CDRF_NOTIFYITEMDRAW;
    case CDDS_ITEMPREPAINT:
        if (cd->nmcd.lItemlParam == 1) {
            SelectObject(cd->nmcd.hdc, g_fontBold);
            cd->clrTextBk = GetSysColor(COLOR_BTNFACE);
            return CDRF_NEWFONT;
        }
        return CDRF_DODEFAULT;
    }
    return CDRF_DODEFAULT;
}
