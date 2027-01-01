// gui_drivers.cpp - "Drivers" view: Device Manager-style tree of devices and their drivers.
//
// Tree: computer -> device classes (with Windows' own class icons from SetupAPI) -> devices.
// Devices with a problem get a warning icon and their class is expanded, like Device Manager.
// The right side shows the selected device's status, driver details and hardware IDs.
//
// EXPERIMENTAL (phase D1): right-click a device to install a driver from an .inf or a folder,
// open its Windows properties, or rescan for hardware changes. See driver_install.h.

#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <setupapi.h>
#include <algorithm>
#include "gui_drivers.h"
#include "gui_common.h"
#include "drivers.h"
#include "driver_install.h"
#include "install_queue.h"
#include "os_version.h"
#include "storage.h"
#include "resource.h"
#include "util.h"

namespace {

const wchar_t kClass[] = L"xSpec32_DriversPanel";

enum { IDC_TREE = 300, IDC_LIST, IDC_SUMMARY, IDC_FORCE, IDC_REFRESH, IDC_QUEUE, IDC_MATCH };
enum { KIND_ROOT = 0, KIND_CLASS = 1, KIND_DEVICE = 2 };
enum { IDM_INSTALL_INF = 1, IDM_INSTALL_FOLDER, IDM_PROPERTIES, IDM_RESCAN };

// {4d36e966-e325-11ce-bfc1-08002be10318}: "Computer" class, used for the root icon
const GUID kComputerClass = { 0x4d36e966, 0xe325, 0x11ce, { 0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18 } };

struct ClassGroup {
    std::wstring name;
    GUID guid;
    std::vector<size_t> devices;   // indexes into g_devices
    bool anyProblem;
};

HWND g_tree, g_list, g_summary, g_force, g_refresh, g_queue, g_match;
std::vector<DriverDevice> g_devices;
std::vector<ClassGroup> g_groups;
bool g_loaded = false;
bool g_rebuilding = false;
bool g_installing = false;          // a driver job is running
std::wstring g_installingFor;       // device name, for the result message

SP_CLASSIMAGELIST_DATA g_images;
bool g_haveImages = false;
int g_warningImage = -1;

LPARAM MakeParam(int kind, size_t index) { return (LPARAM)((kind << 24) | (int)(index & 0xFFFFFF)); }
int ParamKind(LPARAM p) { return (int)((p >> 24) & 0xFF); }
size_t ParamIndex(LPARAM p) { return (size_t)(p & 0xFFFFFF); }

bool LessNoCase(const std::wstring& a, const std::wstring& b) { return lstrcmpiW(a.c_str(), b.c_str()) < 0; }
bool GroupLess(const ClassGroup& a, const ClassGroup& b) { return LessNoCase(a.name, b.name); }

int ClassImage(const GUID& g)
{
    int idx = 0;
    if (!g_haveImages || !SetupDiGetClassImageIndex(&g_images, &g, &idx)) return 0;
    return idx;
}

void InitImages()
{
    ZeroMemory(&g_images, sizeof(g_images));
    g_images.cbSize = sizeof(g_images);
    g_haveImages = SetupDiGetClassImageList(&g_images) != FALSE;
    if (!g_haveImages) return;
    // Our own "problem" image, added to the end of SetupAPI's class icons.
    HICON warn = (HICON)LoadImageW(NULL, MAKEINTRESOURCEW(32515) /* IDI_WARNING */, IMAGE_ICON,
                                   GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED);
    if (warn) g_warningImage = ImageList_AddIcon(g_images.ImageList, warn);
    TreeView_SetImageList(g_tree, g_images.ImageList, TVSIL_NORMAL);
}

HTREEITEM Insert(HTREEITEM parent, const std::wstring& text, LPARAM param, int image)
{
    TVINSERTSTRUCTW ins;
    ZeroMemory(&ins, sizeof(ins));
    ins.hParent = parent;
    ins.hInsertAfter = TVI_LAST;
    ins.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_IMAGE | TVIF_SELECTEDIMAGE;
    ins.item.pszText = (LPWSTR)text.c_str();
    ins.item.lParam = param;
    ins.item.iImage = ins.item.iSelectedImage = image;
    return TreeView_InsertItem(g_tree, &ins);
}

LPARAM SelectedParam(bool* ok)
{
    *ok = false;
    HTREEITEM item = TreeView_GetSelection(g_tree);
    if (!item) return 0;
    TVITEMW it;
    ZeroMemory(&it, sizeof(it));
    it.mask = TVIF_PARAM;
    it.hItem = item;
    if (!TreeView_GetItem(g_tree, &it)) return 0;
    *ok = true;
    return it.lParam;
}

void AddRow(SpecItem& item, const wchar_t* key, const std::wstring& value)
{
    item.keys.push_back(key);
    item.values.push_back(value.empty() ? std::wstring(L"Unknown") : value);
}

void ShowDevice(const DriverDevice& d)
{
    DeviceInfo view;   // reuse the shared spec list layout

    SpecSection dev;
    dev.name = L"Device";
    SpecItem a;
    AddRow(a, L"Name", d.name);
    AddRow(a, L"Category", d.className);
    AddRow(a, L"Manufacturer", d.manufacturer);
    AddRow(a, L"Status", DeviceStatusText(d));
    if (!d.location.empty()) AddRow(a, L"Location", d.location);
    AddRow(a, L"Device instance ID", d.instanceId);
    dev.items.push_back(a);
    view.sections.push_back(dev);

    SpecSection drv;
    drv.name = L"Driver";
    SpecItem b;
    if (d.hasDriver) {
        AddRow(b, L"Provider", d.driverProvider);
        AddRow(b, L"Version", d.driverVersion);
        AddRow(b, L"Date", d.driverDate);
        AddRow(b, L"INF file", d.infPath);
        if (!d.service.empty()) AddRow(b, L"Service", d.service);
    } else {
        AddRow(b, L"Driver", L"No driver installed");
    }
    drv.items.push_back(b);
    view.sections.push_back(drv);

    SpecSection ids;
    ids.name = L"Hardware IDs";
    SpecItem c;
    for (size_t i = 0; i < d.hardwareIds.size(); ++i)
        AddRow(c, i == 0 ? L"Most specific" : L"", d.hardwareIds[i]);
    if (d.hardwareIds.empty()) AddRow(c, L"Hardware ID", L"None reported");
    ids.items.push_back(c);
    view.sections.push_back(ids);

    if (!d.compatibleIds.empty()) {
        SpecSection compat;
        compat.name = L"Compatible IDs";
        SpecItem e;
        for (size_t i = 0; i < d.compatibleIds.size(); ++i) AddRow(e, L"", d.compatibleIds[i]);
        compat.items.push_back(e);
        view.sections.push_back(compat);
    }

    SpecList_Fill(g_list, view, false);
}

void ShowSelection()
{
    bool ok;
    LPARAM p = SelectedParam(&ok);
    if (!ok) { SpecList_Message(g_list, L""); return; }
    int kind = ParamKind(p);
    if (kind == KIND_DEVICE && ParamIndex(p) < g_devices.size()) {
        ShowDevice(g_devices[ParamIndex(p)]);
    } else if (kind == KIND_CLASS && ParamIndex(p) < g_groups.size()) {
        const ClassGroup& grp = g_groups[ParamIndex(p)];
        size_t n = grp.devices.size();
        SpecList_Message(g_list, grp.name + L": " + UIntToStr(n) + (n == 1 ? L" device" : L" devices") +
                                 L". Select a device to see its driver.");
    } else {
        SpecList_Message(g_list, L"Select a device to see its driver details and hardware IDs.");
    }
}

void Load(HWND panel)
{
    // Remember the selected device so Refresh keeps it.
    std::wstring keep;
    bool ok;
    LPARAM p = SelectedParam(&ok);
    if (ok && ParamKind(p) == KIND_DEVICE && ParamIndex(p) < g_devices.size()) keep = g_devices[ParamIndex(p)].instanceId;

    HCURSOR oldCursor = SetCursor(LoadCursor(NULL, IDC_WAIT));
    SetWindowTextW(g_summary, L"Reading devices...");
    UpdateWindow(g_summary);
    g_devices = EnumerateDevices();
    SetCursor(oldCursor);

    // Group by class, sorted like Device Manager.
    g_groups.clear();
    for (size_t i = 0; i < g_devices.size(); ++i) {
        size_t gi = 0;
        while (gi < g_groups.size() && memcmp(&g_groups[gi].guid, &g_devices[i].classGuid, sizeof(GUID)) != 0) ++gi;
        if (gi == g_groups.size()) {
            ClassGroup grp;
            grp.name = g_devices[i].className;
            grp.guid = g_devices[i].classGuid;
            grp.anyProblem = false;
            g_groups.push_back(grp);
        }
        g_groups[gi].devices.push_back(i);
        if (g_devices[i].hasProblem && !g_devices[i].disabled) g_groups[gi].anyProblem = true;
    }
    std::sort(g_groups.begin(), g_groups.end(), GroupLess);

    g_rebuilding = true;
    SendMessageW(g_tree, WM_SETREDRAW, FALSE, 0);
    TreeView_DeleteAllItems(g_tree);

    wchar_t host[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD hn = MAX_COMPUTERNAME_LENGTH + 1;
    std::wstring rootName = GetComputerNameW(host, &hn) ? std::wstring(host, hn) : std::wstring(L"This PC");
    HTREEITEM root = Insert(TVI_ROOT, rootName, MakeParam(KIND_ROOT, 0), ClassImage(kComputerClass));
    HTREEITEM select = root;

    size_t problems = 0;
    for (size_t gi = 0; gi < g_groups.size(); ++gi) {
        ClassGroup& grp = g_groups[gi];
        HTREEITEM gItem = Insert(root, grp.name, MakeParam(KIND_CLASS, gi), ClassImage(grp.guid));

        std::vector<std::pair<std::wstring, size_t> > sorted;
        for (size_t k = 0; k < grp.devices.size(); ++k) sorted.push_back(std::make_pair(g_devices[grp.devices[k]].name, grp.devices[k]));
        std::sort(sorted.begin(), sorted.end());

        for (size_t k = 0; k < sorted.size(); ++k) {
            const DriverDevice& d = g_devices[sorted[k].second];
            bool bad = d.hasProblem && !d.disabled;
            if (bad) ++problems;
            int image = (bad && g_warningImage >= 0) ? g_warningImage : ClassImage(grp.guid);
            std::wstring text = d.disabled ? d.name + L" (disabled)" : d.name;
            HTREEITEM dItem = Insert(gItem, text, MakeParam(KIND_DEVICE, sorted[k].second), image);
            if (!keep.empty() && d.instanceId == keep) select = dItem;
        }
        if (grp.anyProblem) TreeView_Expand(g_tree, gItem, TVE_EXPAND);
    }
    TreeView_Expand(g_tree, root, TVE_EXPAND);
    TreeView_SelectItem(g_tree, select);
    TreeView_EnsureVisible(g_tree, select);
    SendMessageW(g_tree, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_tree, NULL, TRUE);
    g_rebuilding = false;

    std::wstring summary = UIntToStr(g_devices.size()) + L" devices";
    if (problems) summary += L", " + UIntToStr(problems) + (problems == 1 ? L" with a driver problem" : L" with driver problems");
    else summary += L", no driver problems found";
    if (g_devices.empty()) summary = L"No devices could be read.";
    SetWindowTextW(g_summary, summary.c_str());

    g_loaded = true;
    ShowSelection();
    (void)panel;
}

// ---- Driver install (EXPERIMENTAL) ------------------------------------------------------

const DriverDevice* SelectedDevice()
{
    bool ok;
    LPARAM p = SelectedParam(&ok);
    if (!ok || ParamKind(p) != KIND_DEVICE || ParamIndex(p) >= g_devices.size()) return NULL;
    return &g_devices[ParamIndex(p)];
}

// Hardware IDs (most specific first), then compatible IDs.
std::vector<std::wstring> DeviceIds(const DriverDevice& d)
{
    std::vector<std::wstring> ids = d.hardwareIds;
    ids.insert(ids.end(), d.compatibleIds.begin(), d.compatibleIds.end());
    return ids;
}

void SetBusy(bool busy)
{
    g_installing = busy;
    EnableWindow(g_refresh, !busy);
    if (busy) SetWindowTextW(g_summary, (L"Installing a driver for " + g_installingFor + L"... (waiting for the installer)").c_str());
}

void BeginInstall(HWND panel, const DriverDevice& d, const std::wstring& hardwareId, const std::wstring& inf)
{
    bool force = SendMessageW(g_force, BM_GETCHECK, 0, 0) == BST_CHECKED;
    std::wstring err;
    g_installingFor = d.name;
    if (!StartDriverInstall(panel, hardwareId, inf, force, &err)) {
        Gui_Message(panel, L"The driver install couldn't start.\n\n" + err, MB_ICONERROR);
        return;
    }
    SetBusy(true);
}

void InstallFromInf(HWND panel, const DriverDevice& d)
{
    wchar_t file[MAX_PATH * 2] = L"";
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = panel;
    ofn.lpstrFilter = L"Driver setup information (*.inf)\0*.inf\0All files (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.lpstrTitle = L"Choose the driver's .inf file";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return;

    std::vector<std::wstring> ids = DeviceIds(d);
    size_t idx = 0;
    std::wstring hwid;
    std::wstring msg = L"Install this driver for \"" + d.name + L"\"?\n\n" + file + L"\n\n";
    if (InfMatchesIds(file, ids, &idx)) {
        hwid = ids[idx];
        msg += L"Matched ID: " + hwid;
    } else if (!d.hardwareIds.empty()) {
        hwid = d.hardwareIds[0];
        msg += L"Warning: this .inf doesn't list any of this device's hardware or compatible IDs, "
               L"so Windows will probably refuse it.\n\nTry anyway with " + hwid + L"?";
    } else {
        Gui_Message(panel, L"This device reports no hardware IDs, so a driver can't be installed for it.", MB_ICONERROR);
        return;
    }
    if (Gui_Message(panel, msg, MB_YESNO | MB_ICONQUESTION) == IDYES) BeginInstall(panel, d, hwid, file);
}

// Opens the folder picker on xSpec32's own Drivers folder (when it exists).
int CALLBACK BrowseStartInDrivers(HWND hwnd, UINT msg, LPARAM, LPARAM data)
{
    if (msg == BFFM_INITIALIZED && data) SendMessageW(hwnd, BFFM_SETSELECTIONW, TRUE, data);
    return 0;
}

void InstallFromFolder(HWND panel, const DriverDevice& d)
{
    std::wstring start = DriversFolder();
    BROWSEINFOW bi;
    ZeroMemory(&bi, sizeof(bi));
    bi.hwndOwner = panel;
    bi.lpszTitle = L"Choose a folder with drivers. Its subfolders are searched too.";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    bi.lpfn = BrowseStartInDrivers;
    bi.lParam = DirExists(start) ? (LPARAM)start.c_str() : 0;
    LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return;
    wchar_t folder[MAX_PATH];
    BOOL gotPath = SHGetPathFromIDListW(pidl, folder);
    CoTaskMemFree(pidl);
    if (!gotPath) return;

    HCURSOR old = SetCursor(LoadCursor(NULL, IDC_WAIT));
    std::vector<std::wstring> ids = DeviceIds(d);
    InfChoice choice;
    bool found = ChooseInf(folder, ids, &choice);
    SetCursor(old);

    if (!found) {
        Gui_Message(panel, L"No driver for \"" + d.name + L"\" was found in that folder.\n\n" + InfChoiceProblem(choice),
                    MB_ICONINFORMATION);
        return;
    }
    std::wstring kind = choice.matchedIndex < d.hardwareIds.size() ? L"hardware ID" : L"compatible ID (a generic match)";
    std::wstring msg = L"Found a driver for \"" + d.name + L"\":\n\n" + choice.inf + L"\n\nMatched " + kind + L": " +
                       choice.matchedId + L"\n\nInstall it?";
    if (Gui_Message(panel, msg, MB_YESNO | MB_ICONQUESTION) == IDYES) BeginInstall(panel, d, choice.matchedId, choice.inf);
}

void Rescan(HWND panel)
{
    HCURSOR old = SetCursor(LoadCursor(NULL, IDC_WAIT));
    SetWindowTextW(g_summary, L"Scanning for hardware changes...");
    UpdateWindow(g_summary);
    DWORD cr = RescanDevices();
    SetCursor(old);
    if (cr == 0x33) {   // CR_ACCESS_DENIED: Vista+ without admin rights -> do it as an elevated job
        std::wstring err;
        g_installingFor = L"Scan for hardware changes";
        if (StartRescanJob(panel, &err)) {
            g_installing = true;
            EnableWindow(g_refresh, FALSE);
            SetWindowTextW(g_summary, L"Scanning for hardware changes (as administrator)...");
            return;
        }
        Gui_Message(panel, L"Scanning for hardware changes needs administrator rights.\n\n" + err, MB_ICONWARNING);
    } else if (cr != 0) {
        Gui_Message(panel, L"Scanning for hardware changes failed (CONFIGRET " + UIntToStr(cr) + L").", MB_ICONWARNING);
    }
    Load(panel);
}

void OnTreeContextMenu(HWND panel, LPARAM lParam)
{
    HTREEITEM item = NULL;
    POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    if (lParam == (LPARAM)-1) {               // keyboard (Shift+F10 / menu key)
        item = TreeView_GetSelection(g_tree);
        RECT r;
        if (!item || !TreeView_GetItemRect(g_tree, item, &r, TRUE)) return;
        pt.x = r.left;
        pt.y = r.bottom;
        ClientToScreen(g_tree, &pt);
    } else {
        TVHITTESTINFO ht;
        ZeroMemory(&ht, sizeof(ht));
        ht.pt = pt;
        ScreenToClient(g_tree, &ht.pt);
        item = TreeView_HitTest(g_tree, &ht);
        if (!item) return;
        TreeView_SelectItem(g_tree, item);
    }

    const DriverDevice* d = SelectedDevice();
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    if (d) {
        UINT installFlags = MF_STRING | ((g_installing || d->hardwareIds.empty()) ? MF_GRAYED : 0);
        AppendMenuW(menu, installFlags, IDM_INSTALL_INF, L"Install driver from .&inf...");
        AppendMenuW(menu, installFlags, IDM_INSTALL_FOLDER, L"Install driver from &folder...");
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
        AppendMenuW(menu, MF_STRING, IDM_PROPERTIES, L"&Properties");
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    }
    AppendMenuW(menu, MF_STRING | (g_installing ? MF_GRAYED : 0), IDM_RESCAN, L"&Rescan for hardware changes");
    int cmd = (int)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, panel, NULL);
    DestroyMenu(menu);

    // Copy: Load() inside these actions replaces g_devices.
    DriverDevice dev = d ? *d : DriverDevice();
    switch (cmd) {
    case IDM_INSTALL_INF:    if (d) InstallFromInf(panel, dev); break;
    case IDM_INSTALL_FOLDER: if (d) InstallFromFolder(panel, dev); break;
    case IDM_PROPERTIES:     if (d) ShowDeviceProperties(GetAncestor(panel, GA_ROOT), dev.instanceId); break;
    case IDM_RESCAN:         Rescan(panel); break;
    }
}

void OnDriverJobDone(HWND panel, DWORD code, DriverJobKind kind)
{
    SetBusy(false);
    bool ok = code == 0 || (kind != JOB_RESCAN && (code == 3010 || code == 1641));
    if (!(kind == JOB_RESCAN && ok))   // a successful rescan just refreshes the list
        Gui_Message(panel, g_installingFor + L"\n\n" + DriverJobResultText(code, kind), ok ? MB_ICONINFORMATION : MB_ICONWARNING);
    Load(panel);
}

// ---- Match INF: "which device is this driver for?" ---------------------------------------

struct MatchState {
    std::vector<DriverDevice> devices;
    std::vector<InfDeviceMatch> matches;
    size_t checked;
    std::wstring source;     // the file or folder that was scanned
    int chosen;              // index into matches
};

const std::vector<DriverDevice>* g_sortDevices = NULL;

// Devices that need a driver first, then exact (hardware ID) matches, then ones for this Windows.
bool MatchLess(const InfDeviceMatch& a, const InfDeviceMatch& b)
{
    const DriverDevice& da = (*g_sortDevices)[a.device];
    const DriverDevice& db = (*g_sortDevices)[b.device];
    if (DeviceNeedsDriver(da) != DeviceNeedsDriver(db)) return DeviceNeedsDriver(da);
    if (a.hardwareMatch != b.hardwareMatch) return a.hardwareMatch;
    if (a.forThisWindows != b.forThisWindows) return a.forThisWindows;
    int c = lstrcmpiW(da.name.c_str(), db.name.c_str());
    if (c != 0) return c < 0;
    return lstrcmpiW(a.inf.c_str(), b.inf.c_str()) < 0;
}

// The .inf's path relative to the scanned folder (or just its name).
std::wstring InfDisplayPath(const MatchState* s, const std::wstring& inf)
{
    std::wstring base = s->source + L"\\";
    if (DirExists(s->source) && StartsWithNoCase(inf, base.c_str())) return inf.substr(base.size());
    size_t slash = inf.find_last_of(L"\\/");
    return slash == std::wstring::npos ? inf : inf.substr(slash + 1);
}

int MatchSelected(HWND dlg)
{
    return ListView_GetNextItem(GetDlgItem(dlg, IDC_IM_LIST), -1, LVNI_SELECTED);
}

INT_PTR CALLBACK MatchDlgProc(HWND dlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    MatchState* s = (MatchState*)GetWindowLongPtrW(dlg, DWLP_USER);
    switch (msg) {
    case WM_INITDIALOG: {
        SetWindowLongPtrW(dlg, DWLP_USER, lParam);
        s = (MatchState*)lParam;
        HWND lv = GetDlgItem(dlg, IDC_IM_LIST);
        ListView_SetExtendedListViewStyle(lv, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_LABELTIP);
        struct { const wchar_t* name; int width; } cols[] = {
            { L"Device", 175 }, { L"Matched by", 95 }, { L"INF file", 150 }, { L"For this Windows", 95 },
            { L"INF version", 160 }, { L"Current driver", 165 }
        };
        for (int i = 0; i < 6; ++i) {
            LVCOLUMNW c;
            ZeroMemory(&c, sizeof(c));
            c.mask = LVCF_TEXT | LVCF_WIDTH;
            c.cx = cols[i].width;
            c.pszText = (LPWSTR)cols[i].name;
            ListView_InsertColumn(lv, i, &c);
        }
        size_t needing = 0;
        std::vector<size_t> seenDevices;
        for (size_t i = 0; i < s->matches.size(); ++i) {
            const InfDeviceMatch& m = s->matches[i];
            const DriverDevice& d = s->devices[m.device];
            if (std::find(seenDevices.begin(), seenDevices.end(), m.device) == seenDevices.end()) {
                seenDevices.push_back(m.device);
                if (DeviceNeedsDriver(d)) ++needing;
            }
            LVITEMW it;
            ZeroMemory(&it, sizeof(it));
            it.mask = LVIF_TEXT;
            it.iItem = (int)i;
            it.pszText = (LPWSTR)d.name.c_str();
            ListView_InsertItem(lv, &it);
            std::wstring cells[5] = {
                m.hardwareMatch ? L"Hardware ID" : L"Compatible ID (generic)",
                InfDisplayPath(s, m.inf),
                m.forThisWindows ? L"Yes" : L"No",
                m.infVersion.empty() ? std::wstring(L"Unknown") : m.infVersion,
                CurrentDriverText(d)
            };
            for (int c = 0; c < 5; ++c) ListView_SetItemText(lv, (int)i, c + 1, (LPWSTR)cells[c].c_str());
        }
        std::wstring summary = L"Checked " + UIntToStr(s->checked) + L" .inf file(s). They match " +
                               UIntToStr(seenDevices.size()) + L" device(s) on this PC";
        summary += needing ? L", " + UIntToStr(needing) + L" of which need a driver (listed first)." : std::wstring(L".");
        summary += L" Hardware ID = made for that exact device; compatible ID = a generic match.";
        SetDlgItemTextW(dlg, IDC_IM_SUMMARY, summary.c_str());
        ListView_SetItemState(lv, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        return TRUE;
    }
    case WM_NOTIFY: {
        NMHDR* nh = (NMHDR*)lParam;
        if (nh->idFrom == IDC_IM_LIST && nh->code == LVN_ITEMCHANGED) {
            bool sel = MatchSelected(dlg) >= 0;
            EnableWindow(GetDlgItem(dlg, IDC_IM_INSTALL), sel && !g_installing);
            EnableWindow(GetDlgItem(dlg, IDC_IM_QUEUE), sel);
        }
        return FALSE;
    }
    case WM_COMMAND:
        if ((LOWORD(wParam) == IDC_IM_INSTALL || LOWORD(wParam) == IDC_IM_QUEUE) && MatchSelected(dlg) >= 0) {
            s->chosen = MatchSelected(dlg);
            EndDialog(dlg, LOWORD(wParam));
        } else if (LOWORD(wParam) == IDCANCEL) {
            EndDialog(dlg, IDCANCEL);
        }
        return TRUE;
    }
    return FALSE;
}

void MatchInf(HWND panel)
{
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, 1, L"Choose an .&inf file...");
    AppendMenuW(menu, MF_STRING, 2, L"Choose a &folder (subfolders are searched too)...");
    RECT r;
    GetWindowRect(g_match, &r);
    int cmd = (int)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_BOTTOMALIGN, r.left, r.top, 0, panel, NULL);
    DestroyMenu(menu);
    if (cmd == 0) return;

    std::wstring start = DirExists(DriversFolder()) ? DriversFolder() : GetAppRoot();
    std::wstring source;
    if (cmd == 1) {
        wchar_t file[MAX_PATH * 2] = L"";
        OPENFILENAMEW ofn;
        ZeroMemory(&ofn, sizeof(ofn));
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = panel;
        ofn.lpstrFilter = L"Driver setup information (*.inf)\0*.inf\0All files (*.*)\0*.*\0";
        ofn.lpstrFile = file;
        ofn.nMaxFile = MAX_PATH * 2;
        ofn.lpstrInitialDir = start.c_str();
        ofn.lpstrTitle = L"Which device is this driver for?";
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
        if (!GetOpenFileNameW(&ofn)) return;
        source = file;
    } else {
        BROWSEINFOW bi;
        ZeroMemory(&bi, sizeof(bi));
        bi.hwndOwner = panel;
        bi.lpszTitle = L"Choose a folder of drivers. Every .inf in it (and its subfolders) is checked against this PC's devices.";
        bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
        bi.lpfn = BrowseStartInDrivers;
        bi.lParam = DirExists(start) ? (LPARAM)start.c_str() : 0;
        LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
        if (!pidl) return;
        wchar_t folder[MAX_PATH];
        BOOL got = SHGetPathFromIDListW(pidl, folder);
        CoTaskMemFree(pidl);
        if (!got) return;
        source = folder;
        while (source.size() > 3 && source[source.size() - 1] == L'\\') source.erase(source.size() - 1);
    }

    MatchState s;
    s.source = source;
    s.chosen = -1;
    HCURSOR old = SetCursor(LoadCursor(NULL, IDC_WAIT));
    s.devices = EnumerateDevices();
    MatchInfsToDevices(source, s.devices, &s.matches, &s.checked);
    g_sortDevices = &s.devices;
    std::sort(s.matches.begin(), s.matches.end(), MatchLess);
    g_sortDevices = NULL;
    SetCursor(old);

    if (s.matches.empty()) {
        Gui_Message(panel, s.checked == 0 ? std::wstring(L"No .inf files were found there.")
                                          : L"None of the " + UIntToStr(s.checked) +
                                            L" .inf file(s) is for a device on this PC (no hardware or compatible IDs match).",
                    MB_ICONINFORMATION);
        return;
    }

    INT_PTR r2 = DialogBoxParamW(g_hInst, MAKEINTRESOURCEW(IDD_INF_MATCH), GetAncestor(panel, GA_ROOT), MatchDlgProc, (LPARAM)&s);
    if (s.chosen < 0 || s.chosen >= (int)s.matches.size()) return;
    const InfDeviceMatch& m = s.matches[s.chosen];
    const DriverDevice& d = s.devices[m.device];

    if (r2 == IDC_IM_QUEUE) {
        InstallQueue_AddDriver(GetAncestor(panel, GA_ROOT), d.name, d.hardwareIds, d.compatibleIds, m.inf);
    } else if (r2 == IDC_IM_INSTALL && !g_installing) {
        std::wstring msg = L"Install this driver for \"" + d.name + L"\"?\n\n" + m.inf + L"\n\nMatched " +
                           (m.hardwareMatch ? L"hardware ID: " : L"compatible ID (a generic match): ") + m.matchedId;
        if (!m.forThisWindows)
            msg += L"\n\nWarning: this .inf doesn't declare support for this version of Windows " +
                   std::wstring(Is64BitWindows() ? L"(64-bit)" : L"(32-bit)") + L", so Windows will probably refuse it.";
        if (Gui_Message(panel, msg, MB_YESNO | (m.forThisWindows ? MB_ICONQUESTION : MB_ICONWARNING)) == IDYES)
            BeginInstall(panel, d, m.matchedId, m.inf);
    }
}

void Layout(int w, int h)
{
    const int m = 8, bh = 25, treeW = 300, forceW = 175, queueW = 105;
    int rowY = h - m - bh;
    int contentH = rowY - 8 - m;
    MoveWindow(g_tree, m, m, treeW, contentH, TRUE);
    MoveWindow(g_list, m + treeW + 6, m, w - 2 * m - treeW - 6, contentH, TRUE);
    int x = w - m - 85;
    MoveWindow(g_refresh, x, rowY, 85, bh, TRUE);
    x -= 12 + forceW;
    MoveWindow(g_force, x, rowY + 3, forceW, 20, TRUE);
    x -= 12 + queueW;
    MoveWindow(g_queue, x, rowY, queueW, bh, TRUE);
    x -= 6 + 90;
    MoveWindow(g_match, x, rowY, 90, bh, TRUE);
    MoveWindow(g_summary, m, rowY + 5, x - 12 - m, 18, TRUE);
    SpecList_FitColumns(g_list);
}

LRESULT CALLBACK PanelProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE:
        g_tree = Gui_Create(WC_TREEVIEWW, L"",
                            WS_VISIBLE | WS_TABSTOP | TVS_HASLINES | TVS_LINESATROOT | TVS_HASBUTTONS | TVS_SHOWSELALWAYS,
                            WS_EX_CLIENTEDGE, hwnd, IDC_TREE);
        g_list = SpecList_Create(hwnd, IDC_LIST);
        g_summary = Gui_Create(L"STATIC", L"", WS_VISIBLE | SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS, 0, hwnd, IDC_SUMMARY);
        g_force = Gui_Create(L"BUTTON", L"Force install (even if older)", WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                             0, hwnd, IDC_FORCE);
        g_refresh = Gui_Create(L"BUTTON", L"Re&fresh", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, hwnd, IDC_REFRESH);
        g_queue = Gui_Create(L"BUTTON", L"Install &Queue...", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, hwnd, IDC_QUEUE);
        g_match = Gui_Create(L"BUTTON", L"Match &INF...", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, hwnd, IDC_MATCH);
        if (!g_tree || !g_list || !g_summary || !g_force || !g_refresh || !g_queue || !g_match) return -1;
        InitImages();
        return 0;

    case WM_CONTEXTMENU:
        if ((HWND)wParam == g_tree) {
            OnTreeContextMenu(hwnd, lParam);
            return 0;
        }
        break;

    case WM_APP_DRIVER_JOB_DONE:
        OnDriverJobDone(hwnd, (DWORD)wParam, (DriverJobKind)(lParam & 0xFF));
        return 0;

    case WM_SIZE:
        Layout(LOWORD(lParam), HIWORD(lParam));
        return 0;

    case WM_COMMAND:
        if (LOWORD(wParam) == IDC_REFRESH && !g_installing) Load(hwnd);
        else if (LOWORD(wParam) == IDC_QUEUE) InstallQueue_Show(GetAncestor(hwnd, GA_ROOT));
        else if (LOWORD(wParam) == IDC_MATCH) MatchInf(hwnd);
        return 0;

    case WM_NOTIFY: {
        NMHDR* nh = (NMHDR*)lParam;
        if (nh->hwndFrom == g_list && nh->code == NM_CUSTOMDRAW) return SpecList_CustomDraw(lParam);
        if (nh->hwndFrom == g_tree && nh->code == TVN_SELCHANGEDW && !g_rebuilding) ShowSelection();
        return 0;
    }

    case WM_DESTROY:
        TreeView_SetImageList(g_tree, NULL, TVSIL_NORMAL);
        if (g_haveImages) SetupDiDestroyClassImageList(&g_images);
        g_haveImages = false;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

bool DriversPanel_Register()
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

HWND DriversPanel_Create(HWND parent)
{
    return CreateWindowExW(WS_EX_CONTROLPARENT, kClass, L"", WS_CHILD | WS_CLIPCHILDREN, 0, 0, 0, 0,
                           parent, NULL, g_hInst, NULL);
}

void DriversPanel_OnShow(HWND panel)
{
    if (!g_loaded) Load(panel);
}
