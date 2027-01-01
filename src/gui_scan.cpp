// gui_scan.cpp - "Scan This PC" view: current machine's specs, category, nickname, Save.
//
// The scan runs on a worker thread (WMI can take several seconds on old machines)
// and posts its ScanResult back with WM_APP_SCAN_DONE.

#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include <process.h>
#include "gui_scan.h"
#include "gui_common.h"
#include "storage.h"
#include "software.h"
#include "wmi_collect.h"
#include "util.h"

namespace {

const wchar_t kClass[] = L"xSpec32_ScanPanel";

enum {
    IDC_LIST = 100, IDC_STATUS, IDC_CAT_LABEL, IDC_CATEGORY, IDC_NICK_LABEL, IDC_NICKNAME,
    IDC_TXT, IDC_RESCAN, IDC_SAVE
};

HWND g_list, g_status, g_catLabel, g_category, g_nickLabel, g_nickname, g_txt, g_rescan, g_save;
ScanResult* g_result = NULL;
bool g_scanning = false;
std::wstring g_suggested = L"Other";

unsigned __stdcall ScanThread(void* param)
{
    HWND panel = (HWND)param;
    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    ScanResult* r = new ScanResult();
    CollectDeviceSpecs(r);
    if (SUCCEEDED(hr)) CoUninitialize();
    if (!PostMessageW(panel, WM_APP_SCAN_DONE, 0, (LPARAM)r)) delete r;
    return 0;
}

void SetStatus(const std::wstring& s)
{
    SetWindowTextW(g_status, s.c_str());
}

void UpdateButtons()
{
    EnableWindow(g_rescan, !g_scanning);
    EnableWindow(g_save, !g_scanning && g_result != NULL);
}

void StartScan(HWND panel)
{
    if (g_scanning) return;
    g_scanning = true;
    UpdateButtons();
    SetStatus(L"Scanning this PC, please wait...");
    SpecList_Message(g_list, L"Scanning...");

    HANDLE th = (HANDLE)_beginthreadex(NULL, 0, ScanThread, panel, 0, NULL);
    if (th) {
        CloseHandle(th);
    } else {
        g_scanning = false;
        UpdateButtons();
        SetStatus(L"Couldn't start the scan (out of memory?). Try Rescan.");
        SpecList_Message(g_list, L"");
    }
}

void SelectCategory(const std::wstring& name)
{
    int idx = (int)SendMessageW(g_category, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)name.c_str());
    if (idx == CB_ERR) idx = (int)SendMessageW(g_category, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)L"Other");
    SendMessageW(g_category, CB_SETCURSEL, idx == CB_ERR ? 0 : idx, 0);
}

void FillCategories(const std::wstring& select)
{
    SendMessageW(g_category, CB_RESETCONTENT, 0, 0);
    std::vector<std::wstring> folders = ListFolders();
    for (size_t i = 0; i < folders.size(); ++i)
        SendMessageW(g_category, CB_ADDSTRING, 0, (LPARAM)folders[i].c_str());
    SelectCategory(select);
}

void OnScanDone(HWND panel, ScanResult* r)
{
    delete g_result;
    g_result = r;
    g_scanning = false;
    SendMessageW(GetParent(panel), WM_APP_SCAN_RESULT, 0, (LPARAM)r);   // the About view uses it too

    SpecList_Fill(g_list, r->info, false);

    std::wstring reason;
    g_suggested = SuggestCategory(r->chassisTypes, r->hasBattery, &reason);
    FillCategories(g_suggested);

    std::wstring status = L"Scan complete. Suggested category: " + g_suggested + L" (" + reason + L").";
    DeviceRef saved;
    if (FindDeviceForPc(r->info, &saved))
        status += L" This PC is saved as \"" + saved.name + L"\" in \"" + saved.folder + L"\".";
    if (!r->wmiOk) status += L" WMI wasn't available, so some values came from the registry.";
    SetStatus(status);
    UpdateButtons();
}

void ShowSaveError(HWND panel, const std::wstring& err)
{
    Gui_Message(panel,
                L"The device couldn't be saved.\n\n" + err +
                L"\n\nIf the program is running from a read-only or write-protected drive, "
                L"copy it to a writable location (or remove the write protection) and try again.",
                MB_ICONERROR);
}

void Save(HWND panel)
{
    if (!g_result || g_scanning) return;

    std::wstring category = Gui_GetText(g_category);
    if (category.empty()) category = L"Other";
    std::wstring nickname = Trim(Gui_GetText(g_nickname));
    std::wstring name = SanitizeFileName(nickname.empty() ? g_result->info.hostname : nickname);

    std::wstring err;
    if (!EnsureDeviceList(&err) || !EnsureFolder(category, &err)) {
        ShowSaveError(panel, err);
        return;
    }

    // This PC already saved under another name (e.g. a nickname, or before a reinstall renamed
    // the PC): offer to update that device instead of saving a second one.
    DeviceRef match;
    if (FindDeviceForPc(g_result->info, &match) && !EqualNoCase(match.name, name)) {
        std::wstring msg = L"This PC is already saved as \"" + match.name + L"\" in \"" + match.folder + L"\".\n\n";
        msg += L"Yes:\tUpdate \"" + match.name + L"\" with this scan (keeps its name, folder, nickname,\n"
               L"\tsoftware list and notes)\n";
        msg += L"No:\tSave this as a new device \"" + name + L"\" (e.g. this is the other Windows of a\n"
               L"\tdual-boot PC; Saved Devices shows both under one entry)\nCancel:\tDon't save";
        int answer = Gui_Message(panel, msg, MB_YESNOCANCEL | MB_ICONQUESTION);
        if (answer == IDCANCEL) return;
        if (answer == IDYES) {
            if (!UpdateDeviceSpecs(match.folder, match.name, g_result->info, &err)) {
                ShowSaveError(panel, err);
                return;
            }
            SoftwarePanel_DevicesChanged();
            SetStatus(L"Updated Device List\\" + match.folder + L"\\" + match.name + L".json");
            return;
        }
    }

    std::wstring removeFrom;   // an older copy in a different folder that an overwrite replaces
    std::wstring existing = FindDeviceFolder(name);
    std::wstring existingName = name;
    if (!existing.empty()) {
        std::wstring dated = MakeDatedName(name);
        bool otherFolder = !EqualNoCase(existing, category);
        std::wstring msg = L"A device named \"" + name + L"\" is already saved in \"" + existing + L"\".\n\n";
        msg += L"Yes:\tOverwrite it";
        if (otherFolder) msg += L" (it will move to \"" + category + L"\")";
        msg += L"\nNo:\tKeep the old one and save this as \"" + dated + L"\"\nCancel:\tDon't save";

        int answer = Gui_Message(panel, msg, MB_YESNOCANCEL | MB_ICONQUESTION);
        if (answer == IDCANCEL) return;
        if (answer == IDYES) {
            if (otherFolder) removeFrom = existing;
        } else {
            name = dated;
        }
    }

    DeviceInfo d = g_result->info;
    d.category = category;
    d.nickname = nickname;
    if (!existing.empty()) {
        // An overwrite or a dated copy keeps the software list of the device already saved.
        DeviceInfo old;
        std::wstring loadErr;
        if (LoadDevice(existing, existingName, &old, &loadErr)) {
            d.software = old.software;
            d.machineName = old.machineName;
        }
    } else {
        // A list made in the Software tab before this PC was saved goes into the new device.
        d.software = SoftwarePanel_ListForNewDevice(category, name);
    }
    bool txt = SendMessageW(g_txt, BM_GETCHECK, 0, 0) == BST_CHECKED;
    if (!WriteDevice(category, name, d, txt, &err)) {
        ShowSaveError(panel, err);
        return;
    }
    if (!removeFrom.empty()) {
        // The overwritten device moved to another folder: its notes go with it.
        if (!MoveNotes(removeFrom, name, category, name, &err))
            Gui_Message(panel, L"Saved, but the device's notes couldn't be moved.\n\n" + err, MB_ICONWARNING);
        if (!DeleteDevice(removeFrom, name, &err))
            Gui_Message(panel, L"Saved, but the old copy couldn't be removed.\n\n" + err, MB_ICONWARNING);
        SoftwarePanel_DeviceMoved(removeFrom, name, category, name);
    } else if (!existing.empty() && name != existingName) {
        CopyNotes(existing, existingName, category, name);   // a dated copy keeps the notes too
    }
    SoftwarePanel_DevicesChanged();

    SetStatus(L"Saved to Device List\\" + category + L"\\" + name + L".json");
}

void Layout(int w, int h)
{
    const int m = 8, bh = 25, bw = 85;
    int rowY = h - m - bh;
    int statusY = rowY - 8 - 18;

    MoveWindow(g_list, m, m, w - 2 * m, statusY - 6 - m, TRUE);
    MoveWindow(g_status, m, statusY, w - 2 * m, 18, TRUE);

    int x = m;
    MoveWindow(g_catLabel, x, rowY + 5, 56, 16, TRUE);   x += 58;
    MoveWindow(g_category, x, rowY + 1, 130, 240, TRUE); x += 130 + 16;
    MoveWindow(g_nickLabel, x, rowY + 5, 58, 16, TRUE);  x += 60;
    MoveWindow(g_nickname, x, rowY + 1, 150, 23, TRUE);  x += 150 + 16;
    MoveWindow(g_txt, x, rowY + 3, 130, 20, TRUE);

    MoveWindow(g_save, w - m - bw, rowY, bw, bh, TRUE);
    MoveWindow(g_rescan, w - m - 2 * bw - 6, rowY, bw, bh, TRUE);
    SpecList_FitColumns(g_list);
}

LRESULT CALLBACK PanelProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE:
        g_list      = SpecList_Create(hwnd, IDC_LIST);
        g_status    = Gui_Create(L"STATIC", L"", WS_VISIBLE | SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS, 0, hwnd, IDC_STATUS);
        g_catLabel  = Gui_Create(L"STATIC", L"Category:", WS_VISIBLE | SS_LEFT, 0, hwnd, IDC_CAT_LABEL);
        g_category  = Gui_Create(L"COMBOBOX", L"", WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, hwnd, IDC_CATEGORY);
        g_nickLabel = Gui_Create(L"STATIC", L"Nickname:", WS_VISIBLE | SS_LEFT, 0, hwnd, IDC_NICK_LABEL);
        g_nickname  = Gui_Create(L"EDIT", L"", WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, hwnd, IDC_NICKNAME);
        g_txt       = Gui_Create(L"BUTTON", L"Also save a .txt copy", WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 0, hwnd, IDC_TXT);
        g_rescan    = Gui_Create(L"BUTTON", L"&Rescan", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, hwnd, IDC_RESCAN);
        g_save      = Gui_Create(L"BUTTON", L"&Save", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, hwnd, IDC_SAVE);
        if (!g_list || !g_status || !g_category || !g_nickname || !g_txt || !g_rescan || !g_save) return -1;

        SendMessageW(g_nickname, EM_LIMITTEXT, 80, 0);
        SendMessageW(g_txt, BM_SETCHECK, BST_CHECKED, 0);
        FillCategories(g_suggested);
        UpdateButtons();
        return 0;

    case WM_SIZE:
        Layout(LOWORD(lParam), HIWORD(lParam));
        return 0;

    case WM_COMMAND:
        if (LOWORD(wParam) == IDC_RESCAN) StartScan(hwnd);
        else if (LOWORD(wParam) == IDC_SAVE) Save(hwnd);
        return 0;

    case WM_NOTIFY: {
        NMHDR* nh = (NMHDR*)lParam;
        if (nh->hwndFrom == g_list && nh->code == NM_CUSTOMDRAW) return SpecList_CustomDraw(lParam);
        break;
    }

    case WM_APP_START_SCAN:
        StartScan(hwnd);
        return 0;

    case WM_APP_SCAN_DONE:
        OnScanDone(hwnd, (ScanResult*)lParam);
        return 0;

    case WM_DESTROY:
        delete g_result;
        g_result = NULL;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

bool ScanPanel_Register()
{
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = PanelProc;
    wc.hInstance = g_hInst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = kClass;
    return RegisterClassExW(&wc) != 0;
}

HWND ScanPanel_Create(HWND parent)
{
    return CreateWindowExW(WS_EX_CONTROLPARENT, kClass, L"", WS_CHILD | WS_CLIPCHILDREN, 0, 0, 0, 0,
                           parent, NULL, g_hInst, NULL);
}

void ScanPanel_RefreshCategories(HWND)
{
    std::wstring current = Gui_GetText(g_category);
    FillCategories(current.empty() ? g_suggested : current);
}
