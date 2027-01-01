// sw_panel.cpp - the Software tab.
//
// Shows the software list of one saved device: this PC's device (found after the scan by its
// hostname) or any other saved device picked in the "Device" box. The list is kept in the
// device's .json file ("software"); Save writes it back there. Programs can be ticked and
// downloaded (HTTPS through the bundled Mbed TLS, so it works on XP too) and installed.

#include "common.h"
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <algorithm>
#include "util.h"
#include "library.h"
#include "settings.h"
#include "osinfo.h"
#include "download.h"
#include "dialogs.h"
#include "http.h"
#include "cJSON.h"
#include "../app.h"
#include "../storage.h"
#include "../wmi_collect.h"
#include "../software.h"

#ifndef EM_SETCUEBANNER
#define EM_SETCUEBANNER 0x1501
#endif
#ifndef BIF_NEWDIALOGSTYLE
#define BIF_NEWDIALOGSTYLE 0x0040
#endif

namespace sw {

static const wchar_t kAppName[] = L"xSpec32";
static const wchar_t kWndClass[] = L"xSpec32_SoftwarePanel";
static const wchar_t kFileFilter[] = L"Saved devices (*.json)\0*.json\0";
static const UINT_PTR kTimerRefresh = 1;

enum { COL_NAME, COL_VERSION, COL_SIZE, COL_STATUS, COL_DESC, COL_NOTES };
enum { DCOL_NAME, DCOL_SIZE, DCOL_PROGRESS, DCOL_STATUS, DCOL_COUNT };

struct TargetOpt {
    std::wstring label, os, arch;
    bool any;
};

struct LearnInfo {
    std::wstring entryId, fileName, sha;
    int buildIndex;
    long long size;
};

static struct App {
    HINSTANCE inst = NULL;
    HWND hwnd = NULL, list = NULL, dlList = NULL, search = NULL, targetCombo = NULL, viewCombo = NULL;
    HWND folder = NULL, status = NULL, lblSearch = NULL, lblTarget = NULL, lblView = NULL, lblFolder = NULL;
    HWND lblDevice = NULL, deviceCombo = NULL, btnSave = NULL, btnImport = NULL, btnOptions = NULL;
    HWND btnAdd = NULL, btnEdit = NULL, btnRemove = NULL, btnDownload = NULL, btnFolder = NULL, btnOpenFolder = NULL;
    HWND btnPause = NULL, btnResume = NULL, btnCancel = NULL, btnClear = NULL, btnInstall = NULL;
    HACCEL accel = NULL;
    int target = 0;
    HFONT font = NULL;
    double scale = 1.0;
    int textH = 14;
    Library lib;
    Settings set;
    DownloadQueue queue;
    std::vector<TargetOpt> targets;
    std::wstring thisOs, thisArch, downloadFolder;
    bool populating = false;
    bool dlRebuild = false;
    LONG seenChanges = -1;
    int seenFinished = -1;
    std::vector<std::vector<std::wstring> > dlCache;

    // Whose list is shown: a saved device (hasDevice), or this PC before it has been saved.
    bool hasDevice = false;
    DeviceRef cur;
    bool scanned = false;               // this PC's scan has finished
    DeviceInfo thisPc;                  // this PC's latest scan (hostname + hardware ID are used)
    bool thisPcSaved = false;          // a saved device was found for this PC
    DeviceRef thisPcRef;
    std::vector<DeviceRef> comboRefs;   // device box entries (the "not saved yet" entry has none)
    int comboUnsaved = -1;              // index of the "This PC (not saved yet)" entry, or -1
    bool wsaOk = false;
} g;

static int S(int v) { return (int)(v * g.scale + 0.5); }
static void Layout();

// Message boxes and dialogs belong to the main window, not to this panel.
static HWND Owner()
{
    HWND top = g.hwnd ? GetAncestor(g.hwnd, GA_ROOT) : NULL;
    return top ? top : g.hwnd;
}

static void Message(const std::wstring& text, UINT icon = MB_ICONINFORMATION)
{
    MessageBoxW(Owner(), text.c_str(), kAppName, MB_OK | icon);
}

// ---------------------------------------------------------------- helpers

static const TargetOpt& CurTarget()
{
    int i = g.target;
    if (i < 0 || i >= (int)g.targets.size()) i = 0;
    return g.targets[i];
}

static int PickBuild(const Entry& e)
{
    const TargetOpt& t = CurTarget();
    if (t.any) return e.builds.empty() ? -1 : 0;
    return ChooseBuild(e, t.os, t.arch);
}

static bool OnlyCompatible() { return g.set.onlyCompatible; }

static bool EntryVisible(const Entry& e, const std::wstring& filterLower)
{
    if (!filterLower.empty()) {
        std::wstring hay = ToLower(e.name + L"\n" + e.category + L"\n" + e.description);
        if (hay.find(filterLower) == std::wstring::npos) return false;
    }
    if (OnlyCompatible() && !CurTarget().any && !e.builds.empty() && PickBuild(e) < 0) return false;
    return true;
}

static std::wstring DestPathFor(const Entry& e, const Build& b)
{
    std::wstring fn = b.fileName;
    if (fn.empty()) fn = FileNameFromUrl(b.urls.empty() ? std::wstring() : b.urls[0]);
    return PathJoin(PathJoin(g.downloadFolder, SanitizeFileName(e.category)), SanitizeFileName(fn));
}

static int RowParam(HWND lv, int row)
{
    LVITEMW it;
    ZeroMemory(&it, sizeof it);
    it.mask = LVIF_PARAM;
    it.iItem = row;
    if (!SendMessageW(lv, LVM_GETITEMW, 0, (LPARAM)&it)) return -1;
    return (int)it.lParam;
}

static int RowOfEntry(int ei)
{
    LVFINDINFOW fi;
    ZeroMemory(&fi, sizeof fi);
    fi.flags = LVFI_PARAM;
    fi.lParam = ei;
    return (int)SendMessageW(g.list, LVM_FINDITEMW, (WPARAM)-1, (LPARAM)&fi);
}

static int SelectedEntry()
{
    int row = ListView_GetNextItem(g.list, -1, LVNI_SELECTED);
    if (row < 0) row = ListView_GetNextItem(g.list, -1, LVNI_FOCUSED);
    if (row < 0) return -1;
    int ei = RowParam(g.list, row);
    return ei >= 0 && ei < (int)g.lib.entries.size() ? ei : -1;
}

static void SetText(HWND lv, int row, int col, const std::wstring& t)
{
    ListView_SetItemText(lv, row, col, (LPWSTR)t.c_str());
}

static void AddColumn(HWND lv, int index, const wchar_t* title, int width, int fmt = LVCFMT_LEFT)
{
    LVCOLUMNW c;
    ZeroMemory(&c, sizeof c);
    c.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM | LVCF_FMT;
    c.fmt = fmt;
    c.pszText = (LPWSTR)title;
    c.cx = width;
    c.iSubItem = index;
    SendMessageW(lv, LVM_INSERTCOLUMNW, index, (LPARAM)&c);
}

static bool SameRef(const DeviceRef& a, const DeviceRef& b)
{
    return lstrcmpiW(a.folder.c_str(), b.folder.c_str()) == 0 && lstrcmpiW(a.name.c_str(), b.name.c_str()) == 0;
}

static std::wstring CurrentLabel()
{
    return g.hasDevice ? L"\"" + g.cur.name + L"\"" : std::wstring(L"this PC");
}

// ---------------------------------------------------------------- title / status

static void UpdateTitle()
{
    EnableWindow(g.btnSave, g.lib.dirty);
}

static void UpdateStatus();

static void MarkDirty()
{
    g.lib.dirty = true;
    UpdateTitle();
    UpdateStatus();
}

static void UpdateStatus()
{
    int ticked = 0;
    for (size_t i = 0; i < g.lib.entries.size(); ++i)
        if (g.lib.entries[i].checked) ++ticked;
    std::wstring left;
    if (g.lib.entries.empty())
        left = L"No software in this list yet - click \"Add software...\" to add the first program.";
    else
        left = Fmt(L"%d program(s), %d shown, %d ticked for download", (int)g.lib.entries.size(),
                   ListView_GetItemCount(g.list), ticked);
    if (g.lib.dirty) left += L"  -  changes not saved yet";

    int active = 0, queued = 0, done = 0, failed = 0;
    long long speed = 0;
    g.queue.Lock();
    for (size_t i = 0; i < g.queue.items.size(); ++i) {
        DlItem* it = g.queue.items[i];
        switch (it->state) {
        case DL_CHECKING:
        case DL_DOWNLOADING:
        case DL_VERIFYING: ++active; speed += it->speed; break;
        case DL_QUEUED: ++queued; break;
        case DL_DONE:
        case DL_CACHED: ++done; break;
        case DL_FAILED:
        case DL_MISMATCH: ++failed; break;
        default: break;
        }
    }
    g.queue.Unlock();
    std::wstring right;
    if (active || queued) {
        right = Fmt(L"Downloading: %d active, %d waiting", active, queued);
        if (speed > 0) right += L"  -  " + FormatSize(speed) + L"/s";
    } else if (done || failed) {
        right = Fmt(L"Downloads finished: %d OK, %d with problems", done, failed);
    } else {
        right = L"Showing versions for: " + CurTarget().label;
    }
    SendMessageW(g.status, SB_SETTEXTW, 0, (LPARAM)left.c_str());
    SendMessageW(g.status, SB_SETTEXTW, 1, (LPARAM)right.c_str());
}

// ---------------------------------------------------------------- main list

static void FillMainRow(int row, int ei)
{
    const Entry& e = g.lib.entries[ei];
    const TargetOpt& t = CurTarget();
    int bi = PickBuild(e);
    std::wstring version, size, status;
    if (e.builds.empty()) {
        status = L"No download added";
    } else if (t.any) {
        int present = 0;
        for (size_t i = 0; i < e.builds.size(); ++i)
            if (e.builds[i].HasDirect() && FileExists(DestPathFor(e, e.builds[i]))) ++present;
        version = e.builds.size() == 1 ? e.builds[0].version : Fmt(L"%d downloads", (int)e.builds.size());
        if (e.builds.size() == 1 && e.builds[0].size > 0) size = FormatSize(e.builds[0].size);
        if (present) status = e.builds.size() == 1 ? std::wstring(L"In folder") : Fmt(L"%d of %d in folder", present, (int)e.builds.size());
    } else if (bi < 0) {
        status = g.target == 0 ? std::wstring(L"Not for this PC") : L"Not for " + t.label;
    } else {
        const Build& b = e.builds[bi];
        version = b.version;
        if (e.builds.size() > 1) version += Fmt(L"  (%d versions)", (int)e.builds.size());
        if (b.size > 0) size = FormatSize(b.size);
        if (b.PageOnly()) status = L"Download page only";
        else if (!b.HasDirect()) status = L"No download address";
        else if (FileExists(DestPathFor(e, b))) status = L"In folder";
    }
    std::wstring desc = e.description;
    size_t nl = desc.find(L'\n');
    if (nl != std::wstring::npos) desc = desc.substr(0, nl) + L" ...";
    std::wstring notes = e.notes;
    nl = notes.find(L'\n');
    if (nl != std::wstring::npos) notes = notes.substr(0, nl) + L" ...";

    SetText(g.list, row, COL_VERSION, version);
    SetText(g.list, row, COL_SIZE, size);
    SetText(g.list, row, COL_STATUS, status);
    SetText(g.list, row, COL_DESC, desc);
    SetText(g.list, row, COL_NOTES, notes);
}

static void RefreshMainRows()
{
    int n = ListView_GetItemCount(g.list);
    for (int row = 0; row < n; ++row) {
        int ei = RowParam(g.list, row);
        if (ei >= 0 && ei < (int)g.lib.entries.size()) FillMainRow(row, ei);
    }
}

static void RefreshList(int selectEntry = -1)
{
    g.populating = true;
    SendMessageW(g.list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(g.list);
    ListView_RemoveAllGroups(g.list);
    ListView_EnableGroupView(g.list, TRUE);
    std::wstring filter = ToLower(Trim(GetWndText(g.search)));
    auto byName = [](int a, int b) {
        return lstrcmpiW(g.lib.entries[a].name.c_str(), g.lib.entries[b].name.c_str()) < 0;
    };
    // Build the groups: one per category, or one per step ("Step 1", "Step 2", ..., "No step yet").
    std::vector<std::wstring> headers;
    std::vector<std::vector<int> > groups;
    if (g.set.viewMode == 1) {
        int maxStep = g.lib.MaxStep();
        for (int s = 1; s <= maxStep + 1; ++s) {
            bool noStep = s == maxStep + 1;
            std::vector<int> idx;
            for (size_t ei = 0; ei < g.lib.entries.size(); ++ei) {
                int es = g.lib.entries[ei].step;
                if ((noStep ? es <= 0 : es == s) && EntryVisible(g.lib.entries[ei], filter)) idx.push_back((int)ei);
            }
            std::sort(idx.begin(), idx.end(), byName);
            if (noStep)
                headers.push_back(Fmt(L"No step yet - right-click > Set step  (%d)", (int)idx.size()));
            else if (s == 1)
                headers.push_back(Fmt(L"Step 1 - get these first  (%d)", (int)idx.size()));
            else
                headers.push_back(Fmt(L"Step %d  (%d)", s, (int)idx.size()));
            groups.push_back(idx);
        }
    } else {
        for (size_t ci = 0; ci < g.lib.categories.size(); ++ci) {
            std::vector<int> idx;
            for (size_t ei = 0; ei < g.lib.entries.size(); ++ei) {
                const Entry& e = g.lib.entries[ei];
                if (lstrcmpiW(e.category.c_str(), g.lib.categories[ci].c_str()) == 0 && EntryVisible(e, filter))
                    idx.push_back((int)ei);
            }
            std::sort(idx.begin(), idx.end(), byName);
            headers.push_back(g.lib.categories[ci] + Fmt(L"  (%d)", (int)idx.size()));
            groups.push_back(idx);
        }
    }
    int row = 0;
    for (size_t ci = 0; ci < groups.size(); ++ci) {
        const std::vector<int>& idx = groups[ci];
        if (idx.empty()) continue;
        std::wstring header = headers[ci];
        LVGROUP grp;
        ZeroMemory(&grp, sizeof grp);
        grp.cbSize = sizeof grp;
        grp.mask = LVGF_HEADER | LVGF_GROUPID;
        grp.pszHeader = &header[0];
        grp.iGroupId = (int)ci + 1;
        // Not collapsible on purpose: collapsible headers take keyboard focus on Vista+, and
        // landing on a header selects every program in that group.
        ListView_InsertGroup(g.list, -1, &grp);
        for (size_t k = 0; k < idx.size(); ++k) {
            int ei = idx[k];
            LVITEMW it;
            ZeroMemory(&it, sizeof it);
            it.mask = LVIF_TEXT | LVIF_PARAM | LVIF_GROUPID;
            it.iItem = row;
            it.pszText = (LPWSTR)g.lib.entries[ei].name.c_str();
            it.lParam = ei;
            it.iGroupId = (int)ci + 1;
            int r = (int)SendMessageW(g.list, LVM_INSERTITEMW, 0, (LPARAM)&it);
            ListView_SetCheckState(g.list, r, g.lib.entries[ei].checked ? TRUE : FALSE);
            FillMainRow(r, ei);
            ++row;
        }
    }
    g.populating = false;
    SendMessageW(g.list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g.list, NULL, TRUE);
    // Always leave one program selected: otherwise the first arrow key lands on a group
    // header, and selecting a header selects every program in that group.
    int r = selectEntry >= 0 ? RowOfEntry(selectEntry) : -1;
    if (r < 0 && ListView_GetItemCount(g.list) > 0) r = 0;
    if (r >= 0) {
        ListView_SetItemState(g.list, -1, 0, LVIS_SELECTED);
        ListView_SetItemState(g.list, r, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(g.list, r, FALSE);
    }
    UpdateStatus();
}

// ---------------------------------------------------------------- download list

static std::wstring DlStatusText(const DlItem* it)
{
    if (it->inst != INST_NONE) return it->instMsg;
    switch (it->state) {
    case DL_QUEUED: return L"Waiting";
    case DL_CHECKING: return L"Starting...";
    case DL_DOWNLOADING: {
        std::wstring s = it->message.empty() ? L"Downloading" + (it->speed > 0 ? L"  " + FormatSize(it->speed) + L"/s" : std::wstring())
                                             : it->message;
        if (it->urlIndex > 0) s += Fmt(L"  (mirror %d)", it->urlIndex + 1);
        if (it->attempt > 1) s += Fmt(L"  (try %d of 3)", it->attempt);
        return s;
    }
    case DL_FAILED:
        return L"Failed: " + it->message + (it->pageUrl.empty() ? std::wstring() : L"  (right-click > Open download page)");
    default: return it->message;
    }
}

static std::wstring DlProgressText(const DlItem* it)
{
    if (it->state == DL_DONE || it->state == DL_CACHED) return L"100%";
    if (it->total > 0) return Fmt(L"%d%%", (int)(it->done * 100 / it->total));
    if (it->done > 0) return FormatSize(it->done);
    return std::wstring();
}

static void ApplyLearned(const std::vector<LearnInfo>& learn)
{
    bool changed = false;
    for (size_t i = 0; i < learn.size(); ++i) {
        const LearnInfo& l = learn[i];
        int ei = g.lib.FindEntry(l.entryId);
        if (ei < 0 || l.buildIndex < 0 || l.buildIndex >= (int)g.lib.entries[ei].builds.size()) continue;
        Build& b = g.lib.entries[ei].builds[l.buildIndex];
        if (lstrcmpiW(SanitizeFileName(b.fileName).c_str(), l.fileName.c_str()) != 0) continue;
        if (b.sha256.empty() && IsValidSha256(l.sha)) { b.sha256 = l.sha; changed = true; }
        if (b.size <= 0 && l.size > 0) { b.size = l.size; changed = true; }
    }
    if (changed) MarkDirty();
}

static void RefreshDownloads(bool force)
{
    LONG ch = g.queue.changes;
    if (!force && ch == g.seenChanges && !g.dlRebuild) return;
    g.seenChanges = ch;
    std::vector<LearnInfo> learn;
    int finished = 0;
    g.queue.Lock();
    int n = (int)g.queue.items.size();
    if (g.dlRebuild || ListView_GetItemCount(g.dlList) > n) {
        ListView_DeleteAllItems(g.dlList);
        g.dlCache.clear();
        g.dlRebuild = false;
    }
    for (int i = 0; i < n; ++i) {
        DlItem* it = g.queue.items[i];
        std::wstring texts[DCOL_COUNT];
        texts[DCOL_NAME] = it->name;
        texts[DCOL_SIZE] = it->total > 0 ? FormatSize(it->total) : (it->expectedSize > 0 ? FormatSize(it->expectedSize) : std::wstring());
        texts[DCOL_PROGRESS] = DlProgressText(it);
        texts[DCOL_STATUS] = DlStatusText(it);
        if (i >= (int)g.dlCache.size()) {
            LVITEMW lvi;
            ZeroMemory(&lvi, sizeof lvi);
            lvi.mask = LVIF_TEXT;
            lvi.iItem = i;
            lvi.pszText = (LPWSTR)texts[0].c_str();
            SendMessageW(g.dlList, LVM_INSERTITEMW, 0, (LPARAM)&lvi);
            g.dlCache.push_back(std::vector<std::wstring>(DCOL_COUNT));
            g.dlCache.back()[0] = texts[0];
        }
        for (int c = 0; c < DCOL_COUNT; ++c) {
            if (g.dlCache[i][c] != texts[c]) {
                SetText(g.dlList, i, c, texts[c]);
                g.dlCache[i][c] = texts[c];
            }
        }
        if (it->state == DL_DONE || it->state == DL_CACHED) ++finished;
        if (it->learned && !it->learnedApplied) {
            it->learnedApplied = true;
            LearnInfo l = { it->entryId, it->fileName, it->actualSha, it->buildIndex, it->done };
            learn.push_back(l);
        }
    }
    g.queue.Unlock();
    if (!learn.empty()) ApplyLearned(learn);
    if (finished != g.seenFinished) {
        g.seenFinished = finished;
        RefreshMainRows();  // "In folder" column
    }
    UpdateStatus();
}

static std::vector<DlItem*> SelectedDownloads(bool allIfNone)
{
    std::vector<DlItem*> v;
    g.queue.Lock();
    int row = -1;
    while ((row = ListView_GetNextItem(g.dlList, row, LVNI_SELECTED)) >= 0)
        if (row < (int)g.queue.items.size()) v.push_back(g.queue.items[row]);
    if (v.empty() && allIfNone) v = g.queue.items;
    g.queue.Unlock();
    return v;
}

static bool IsAlreadyQueued(const std::wstring& dest)
{
    bool found = false;
    g.queue.Lock();
    for (size_t i = 0; i < g.queue.items.size() && !found; ++i) {
        DlItem* it = g.queue.items[i];
        DlState s = it->state;
        bool pending = s == DL_QUEUED || s == DL_CHECKING || s == DL_DOWNLOADING || s == DL_VERIFYING || s == DL_PAUSED;
        if (pending && lstrcmpiW(it->destPath.c_str(), dest.c_str()) == 0) found = true;
    }
    g.queue.Unlock();
    return found;
}

// ---------------------------------------------------------------- folder

static void UpdateFolderLabel()
{
    SetWindowTextW(g.folder, g.downloadFolder.c_str());
}

static std::wstring DefaultDownloadFolder() { return PathJoin(GetExeDir(), L"Downloads"); }

static void ResolveDownloadFolder()
{
    std::wstring f = ResolveFromExe(g.set.downloadFolder);
    if (f.empty()) f = DefaultDownloadFolder();
    g.downloadFolder = f;
}

static int CALLBACK BrowseCallback(HWND hwnd, UINT msg, LPARAM, LPARAM data)
{
    if (msg == BFFM_INITIALIZED) SendMessageW(hwnd, BFFM_SETSELECTIONW, TRUE, data);
    return 0;
}

// Folder picker; 'path' is the starting folder and receives the choice.
static bool BrowseForFolder(HWND owner, std::wstring& path)
{
    EnsureDir(path);
    BROWSEINFOW bi;
    ZeroMemory(&bi, sizeof bi);
    bi.hwndOwner = owner;
    bi.lpszTitle = L"Choose where downloads are saved. A folder on a USB stick works as an offline cache: "
                   L"files that are already there are not downloaded again.";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    bi.lpfn = BrowseCallback;
    bi.lParam = (LPARAM)path.c_str();
    LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return false;
    wchar_t buf[MAX_PATH * 2] = L"";
    BOOL ok = SHGetPathFromIDListW(pidl, buf);
    CoTaskMemFree(pidl);
    if (!ok || !buf[0]) return false;
    path = buf;
    return true;
}

static void SetDownloadFolder(const std::wstring& path)
{
    g.downloadFolder = path;
    g.set.downloadFolder = MakeRelativeToExe(path);
    g.set.Save();
    UpdateFolderLabel();
    RefreshMainRows();
}

static void ChooseFolder()
{
    std::wstring path = g.downloadFolder;
    if (BrowseForFolder(Owner(), path)) SetDownloadFolder(path);
}

static void OpenFolder(const std::wstring& folder)
{
    EnsureDir(folder);
    ShellExecuteW(Owner(), L"open", folder.c_str(), NULL, NULL, SW_SHOWNORMAL);
}

// ---------------------------------------------------------------- devices

// This PC's saved device: matched by hardware ID, else computer name (the most recently scanned
// one if there are several, e.g. dated copies). Shared with Saved Devices (storage.cpp).
static bool FindThisPc(DeviceRef* out)
{
    if (!g.scanned) return false;
    return ::FindDeviceForPc(g.thisPc, out);
}

static void FillDeviceCombo()
{
    SendMessageW(g.deviceCombo, CB_RESETCONTENT, 0, 0);
    g.comboRefs.clear();
    g.comboUnsaved = -1;
    int select = -1;
    if (g.scanned && !g.thisPcSaved) {
        g.comboUnsaved = (int)SendMessageW(g.deviceCombo, CB_ADDSTRING, 0, (LPARAM)L"This PC (not saved yet)");
        g.comboRefs.push_back(DeviceRef());
        if (!g.hasDevice) select = g.comboUnsaved;
    }
    std::vector<std::wstring> folders = ListFolders();
    for (size_t f = 0; f < folders.size(); ++f) {
        std::vector<std::wstring> names = ListDevices(folders[f]);
        for (size_t n = 0; n < names.size(); ++n) {
            DeviceRef r;
            r.folder = folders[f];
            r.name = names[n];
            std::wstring label = r.folder + L"\\" + r.name;
            if (g.thisPcSaved && SameRef(r, g.thisPcRef)) label += L"   (this PC)";
            int idx = (int)SendMessageW(g.deviceCombo, CB_ADDSTRING, 0, (LPARAM)label.c_str());
            g.comboRefs.push_back(r);
            if (g.hasDevice && SameRef(r, g.cur)) select = idx;
        }
    }
    SendMessageW(g.deviceCombo, CB_SETCURSEL, select, 0);
}

// Loads a device's software list (an empty list if it has none yet).
static bool LoadDeviceList(const DeviceRef& r, bool showErrors)
{
    DeviceInfo d;
    std::wstring err;
    if (!LoadDevice(r.folder, r.name, &d, &err)) {
        if (showErrors) Message(L"The device \"" + r.name + L"\" couldn't be read.\n\n" + err, MB_ICONERROR);
        return false;
    }
    Library lib;
    if (!Trim(d.software).empty() && !lib.FromJson(WideToUtf8(d.software), r.name + L".json", err)) {
        if (showErrors)
            Message(L"The software list of \"" + r.name + L"\" couldn't be read.\n\n" + err, MB_ICONERROR);
        return false;
    }
    lib.dirty = false;
    g.lib = lib;
    g.hasDevice = true;
    g.cur = r;
    UpdateTitle();
    FillDeviceCombo();
    RefreshList();
    return true;
}

// This PC before it is saved: an empty list that goes into the device once it's saved.
static void ShowUnsavedThisPc()
{
    g.lib.Clear();
    g.hasDevice = false;
    g.cur = DeviceRef();
    UpdateTitle();
    FillDeviceCombo();
    RefreshList();
}

static bool DeviceFileExists(const DeviceRef& r)
{
    DWORD a = GetFileAttributesW(DeviceJsonPath(r.folder, r.name).c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static bool DoSave()
{
    if (!g.hasDevice) {
        Message(L"This PC isn't saved yet, so its software list has nowhere to go.\n\n"
                L"Save this PC on the \"Scan This PC\" tab: the list you made here is saved into it.");
        return false;
    }
    DeviceInfo d;
    std::wstring err;
    if (!LoadDevice(g.cur.folder, g.cur.name, &d, &err)) {
        Message(L"The software list couldn't be saved: the device \"" + g.cur.name + L"\" couldn't be read.\n\n" + err,
                MB_ICONERROR);
        return false;
    }
    std::string json = g.lib.ToJson();
    if (json.empty()) {
        Message(L"Out of memory while saving.", MB_ICONERROR);
        return false;
    }
    d.software = Utf8ToWide(json);
    std::wstring jsonPath = DeviceJsonPath(g.cur.folder, g.cur.name);
    std::wstring txtPath = jsonPath.substr(0, jsonPath.size() - 5) + L".txt";
    DWORD a = GetFileAttributesW(txtPath.c_str());
    bool hasTxt = a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
    if (!WriteDevice(g.cur.folder, g.cur.name, d, hasTxt, &err)) {
        Message(L"The software list couldn't be saved.\n\n" + err +
                    L"\n\nIf xSpec32 is running from a read-only or write-protected drive, copy it to a "
                    L"writable location and try again.",
                MB_ICONERROR);
        return false;
    }
    g.lib.dirty = false;
    UpdateTitle();
    UpdateStatus();
    return true;
}

static bool ConfirmDiscard()
{
    if (!g.lib.dirty) return true;
    std::wstring q = L"Save the changes to the software list of " + CurrentLabel() + L"?";
    int r = MessageBoxW(Owner(), q.c_str(), kAppName, MB_YESNOCANCEL | MB_ICONQUESTION);
    if (r == IDCANCEL) return false;
    if (r == IDYES) return DoSave();
    return true;
}

static void OnDeviceComboChange()
{
    int sel = (int)SendMessageW(g.deviceCombo, CB_GETCURSEL, 0, 0);
    if (sel < 0 || sel >= (int)g.comboRefs.size()) return;
    bool unsaved = sel == g.comboUnsaved;
    if (unsaved ? !g.hasDevice : (g.hasDevice && SameRef(g.comboRefs[sel], g.cur))) return;
    if (!ConfirmDiscard()) {
        FillDeviceCombo();   // back to the device that is still shown
        return;
    }
    if (unsaved) ShowUnsavedThisPc();
    else if (!LoadDeviceList(g.comboRefs[sel], true)) FillDeviceCombo();
}

// Import... : copies the software list of another saved device (its .json file).
static void ImportList()
{
    wchar_t buf[MAX_PATH * 2] = L"";
    std::wstring startDir = DeviceListRoot();
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = Owner();
    ofn.lpstrFilter = kFileFilter;
    ofn.lpstrFile = buf;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.lpstrInitialDir = startDir.c_str();
    ofn.lpstrTitle = L"Import the software list of another device";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_EXPLORER;
    if (!GetOpenFileNameW(&ofn)) return;
    std::wstring path = buf;

    std::string data;
    std::wstring err;
    if (!ReadWholeFile(path, data, err)) {
        Message(err, MB_ICONERROR);
        return;
    }
    cJSON* root = cJSON_ParseWithLength(data.c_str(), data.size());
    cJSON* soft = root ? cJSON_GetObjectItemCaseSensitive(root, "software") : NULL;
    bool isDevice = root && cJSON_HasObjectItem(root, "specs");
    bool hasList = false;
    char* t = cJSON_IsObject(soft) ? cJSON_PrintUnformatted(soft) : NULL;
    if (t) {
        data = t;
        hasList = true;
        cJSON_free(t);
    }
    cJSON_Delete(root);
    if (!isDevice) {
        Message(PathFileName(path) + L" isn't a saved device.\n\nChoose a device's .json file in the Device List folder.",
                MB_ICONINFORMATION);
        return;
    }
    if (!hasList) {
        Message(PathFileName(path) + L" has no software list yet.");
        return;
    }
    Library in;
    if (!in.FromJson(data, path, err)) {
        Message(err, MB_ICONERROR);
        return;
    }
    if (in.entries.empty()) {
        Message(PathFileName(path) + L" has no programs in it.");
        return;
    }

    bool replace = true;
    if (!g.lib.entries.empty()) {
        std::wstring q = Fmt(L"Import %d program(s) from %ls.\n\n", (int)in.entries.size(), PathFileName(path).c_str()) +
                         L"Yes:\tReplace the current list\nNo:\tAdd them to the current list (programs "
                         L"already in it are skipped)\nCancel:\tDon't import";
        int r = MessageBoxW(Owner(), q.c_str(), kAppName, MB_YESNOCANCEL | MB_ICONQUESTION);
        if (r == IDCANCEL) return;
        replace = r == IDYES;
    }
    int added = 0;
    if (replace) {
        g.lib.categories = in.categories;
        g.lib.entries = in.entries;
        g.lib.extra = in.extra;
        added = (int)in.entries.size();
    } else {
        for (size_t i = 0; i < in.entries.size(); ++i) {
            Entry e = in.entries[i];
            bool exists = g.lib.FindEntry(e.id) >= 0;
            for (size_t k = 0; k < g.lib.entries.size() && !exists; ++k)
                if (lstrcmpiW(g.lib.entries[k].name.c_str(), e.name.c_str()) == 0) exists = true;
            if (exists) continue;
            e.category = g.lib.EnsureCategory(e.category);
            g.lib.entries.push_back(e);
            ++added;
        }
    }
    MarkDirty();
    RefreshList();
    if (!replace) Message(Fmt(L"%d program(s) added.", added));
}

// ---------------------------------------------------------------- entry commands

static void AddEntry()
{
    Entry e;
    e.id = NewId();
    int sel = SelectedEntry();
    if (sel >= 0) e.category = g.lib.entries[sel].category;
    else if (!g.lib.categories.empty()) e.category = g.lib.categories[0];
    if (!EditEntryDialog(Owner(), g.lib, e, true)) return;
    e.category = g.lib.EnsureCategory(e.category);
    g.lib.entries.push_back(e);
    MarkDirty();
    RefreshList((int)g.lib.entries.size() - 1);
}

static void EditEntry()
{
    int ei = SelectedEntry();
    if (ei < 0) {
        Message(L"Select the software you want to edit first.");
        return;
    }
    Entry e = g.lib.entries[ei];
    if (!EditEntryDialog(Owner(), g.lib, e, false)) return;
    e.category = g.lib.EnsureCategory(e.category);
    g.lib.entries[ei] = e;
    MarkDirty();
    RefreshList(ei);
}

// ---------------------------------------------------------------- steps

static const int kStepMenuBase = 43000;  // + step number (0 = no step)

static std::vector<int> SelectedEntries()
{
    std::vector<int> sel;
    int row = -1;
    while ((row = ListView_GetNextItem(g.list, row, LVNI_SELECTED)) >= 0) {
        int ei = RowParam(g.list, row);
        if (ei >= 0 && ei < (int)g.lib.entries.size()) sel.push_back(ei);
    }
    return sel;
}

// Puts the selected programs in a step (0 = no step) or moves them a step earlier/later.
static void ApplyStep(int setTo, int delta)
{
    std::vector<int> sel = SelectedEntries();
    if (sel.empty()) {
        Message(L"Select one or more programs first.");
        return;
    }
    for (size_t i = 0; i < sel.size(); ++i) {
        Entry& e = g.lib.entries[sel[i]];
        if (delta == 0) e.step = setTo;
        else if (e.step <= 0) e.step = 1;
        else {
            e.step += delta;
            if (e.step < 1) e.step = 1;
        }
    }
    MarkDirty();
    if (g.set.viewMode == 1) RefreshList(sel[0]);
    else RefreshMainRows();
}

static void AskStep()
{
    std::vector<int> sel = SelectedEntries();
    if (sel.empty()) {
        Message(L"Select one or more programs first.");
        return;
    }
    int cur = g.lib.entries[sel[0]].step;
    std::wstring value = cur > 0 ? I64ToWStr(cur) : std::wstring();
    if (!InputDialog(Owner(), L"Set step", L"Step number (1 = get first). Leave empty for no step:", value)) return;
    int step = value.empty() ? 0 : _wtoi(value.c_str());
    ApplyStep(step < 0 ? 0 : step, 0);
}

// Ticked programs by step (step 1, 2, ...), then the ones without a step.
static std::vector<int> EntriesForDownload()
{
    return g.lib.StepOrder();
}

static void RemoveEntries()
{
    std::vector<int> sel = SelectedEntries();
    if (sel.empty()) {
        Message(L"Select the software you want to remove first.");
        return;
    }
    std::wstring q = sel.size() == 1 ? L"Remove \"" + g.lib.entries[sel[0]].name + L"\" from the list?"
                                     : Fmt(L"Remove the %d selected programs from the list?", (int)sel.size());
    q += L"\n\nDownloaded files are not deleted.";
    if (MessageBoxW(Owner(), q.c_str(), kAppName, MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    std::sort(sel.begin(), sel.end());
    for (size_t i = sel.size(); i-- > 0;) g.lib.entries.erase(g.lib.entries.begin() + sel[i]);
    MarkDirty();
    RefreshList();
}

static void SetChecks(bool on, const std::wstring* category)
{
    int n = ListView_GetItemCount(g.list);
    for (int row = 0; row < n; ++row) {
        int ei = RowParam(g.list, row);
        if (ei < 0 || ei >= (int)g.lib.entries.size()) continue;
        if (category && lstrcmpiW(g.lib.entries[ei].category.c_str(), category->c_str()) != 0) continue;
        ListView_SetCheckState(g.list, row, on ? TRUE : FALSE);
    }
}

static void CheckCategory(bool on)
{
    int ei = SelectedEntry();
    if (ei < 0) return;
    std::wstring cat = g.lib.entries[ei].category;
    SetChecks(on, &cat);
}

// ---------------------------------------------------------------- download commands

static DlItem* MakeItem(const Entry& e, int bi)
{
    const Build& b = e.builds[bi];
    std::wstring dest = DestPathFor(e, b);
    DlItem* it = new DlItem;
    it->entryId = e.id;
    it->buildIndex = bi;
    it->name = e.name + (b.label.empty() ? std::wstring() : L" (" + b.label + L")");
    it->category = e.category;
    it->version = b.version;
    it->fileName = PathFileName(dest);
    it->destPath = dest;
    it->silentArgs = b.silentArgs;
    it->expectedSha = NormalizeHash(b.sha256);
    it->expectedSize = b.size;
    it->urls = b.urls;
    it->pageUrl = b.pageUrl;
    it->total = b.size > 0 ? b.size : -1;
    return it;
}

// Right-click > "Download a specific version": download one chosen file, or open its page.
static const int kBuildMenuBase = 41000;   // + index: download the file
static const int kPageMenuBase = 41300;    // + index: open the download page
static const int kMenuMax = 250;

static void DownloadSpecific(int bi, bool openPage)
{
    int ei = SelectedEntry();
    if (ei < 0 || bi < 0 || bi >= (int)g.lib.entries[ei].builds.size()) return;
    const Entry& e = g.lib.entries[ei];
    const Build& b = e.builds[bi];
    if (openPage || !b.HasDirect()) {
        if (b.pageUrl.empty()) Message(L"This download has no download page.");
        else OpenWebUrl(Owner(), b.pageUrl);
        return;
    }
    if (!EnsureDir(g.downloadFolder)) {
        Message(L"The download folder cannot be created:\n" + g.downloadFolder, MB_ICONERROR);
        return;
    }
    if (IsAlreadyQueued(DestPathFor(e, b))) {
        Message(L"That download is already in the download list.");
        return;
    }
    g.queue.Add(MakeItem(e, bi));
    RefreshDownloads(true);
}

static void StartDownloads()
{
    if (!EnsureDir(g.downloadFolder)) {
        Message(L"The download folder cannot be created:\n" + g.downloadFolder + L"\n\nChoose another folder.", MB_ICONERROR);
        return;
    }
    const TargetOpt t = CurTarget();
    std::vector<std::wstring> noBuild, noUrl, pageNames, pageUrls;
    int added = 0, already = 0, ticked = 0;

    // First decide what to get for every ticked program (asking when several versions fit),
    // so that Cancel in the version chooser leaves the download list untouched.
    std::vector<int> ticks;
    int multi = 0;
    std::vector<int> order = EntriesForDownload();
    for (size_t k = 0; k < order.size(); ++k) {
        int ei = order[k];
        if (!g.lib.entries[ei].checked) continue;
        ticks.push_back(ei);
        if (!t.any && g.lib.entries[ei].builds.size() > 1) ++multi;
    }
    std::vector<std::pair<int, std::vector<int> > > plan;
    bool useRecommended = !g.set.askVersion;  // Options > "Ask which version"
    for (size_t k = 0; k < ticks.size(); ++k) {
        const Entry& e = g.lib.entries[ticks[k]];
        ++ticked;
        std::vector<int> builds;
        if (t.any) {
            for (size_t i = 0; i < e.builds.size(); ++i) builds.push_back((int)i);
        } else {
            // Programs with more than one version always ask which one(s) to get.
            std::vector<int> fit = CompatibleBuilds(e, t.os, t.arch);
            if (e.builds.size() > 1 && !useRecommended) {
                --multi;
                bool remember = false;
                ChooseResult r = ChooseVersionsDialog(Owner(), e, fit, t.label, multi > 0, builds, remember);
                if (r == CHOOSE_CANCEL) return;
                if (remember) useRecommended = true;
                if (r == CHOOSE_SKIP) continue;
            } else if (!fit.empty()) {
                builds.push_back(fit[0]);
            }
        }
        if (builds.empty()) {
            (e.builds.empty() ? noUrl : noBuild).push_back(e.name);
            continue;
        }
        plan.push_back(std::make_pair(ticks[k], builds));
    }

    for (size_t p = 0; p < plan.size(); ++p) {
        const Entry& e = g.lib.entries[plan[p].first];
        const std::vector<int>& builds = plan[p].second;
        for (size_t k = 0; k < builds.size(); ++k) {
            const Build& b = e.builds[builds[k]];
            if (!b.HasDirect()) {
                if (b.pageUrl.empty()) {
                    noUrl.push_back(e.name);
                } else {
                    pageNames.push_back(e.name + (b.label.empty() ? std::wstring() : L" (" + b.label + L")"));
                    pageUrls.push_back(b.pageUrl);
                }
                continue;
            }
            if (IsAlreadyQueued(DestPathFor(e, b))) {
                ++already;
                continue;
            }
            g.queue.Add(MakeItem(e, builds[k]));
            ++added;
        }
    }
    RefreshDownloads(true);
    if (ticked == 0) {
        Message(L"Tick the box next to each program you want, then click \"Download ticked\".");
        return;
    }
    std::wstring problems;
    if (!noBuild.empty())
        problems += L"No download for " + t.label + L":\n    " + JoinStrings(noBuild, L"\n    ") + L"\n\n";
    if (!noUrl.empty())
        problems += L"No download address entered yet:\n    " + JoinStrings(noUrl, L"\n    ") + L"\n\n";
    if (already) problems += Fmt(L"%d item(s) were already in the download list.\n", already);
    if (!problems.empty()) Message(Fmt(L"%d download(s) added.\n\n", added) + problems, MB_ICONINFORMATION);
    if (!pageUrls.empty()) {
        std::wstring q = L"These only have a download page, no direct download:\n\n    " + JoinStrings(pageNames, L"\n    ") +
                         L"\n\nOpen them in your web browser now?";
        if (MessageBoxW(Owner(), q.c_str(), kAppName, MB_YESNO | MB_ICONQUESTION) == IDYES)
            for (size_t i = 0; i < pageUrls.size(); ++i) OpenWebUrl(Owner(), pageUrls[i]);
    }
}

// Download page of the download chosen for the current target (or the first one that has a page).
static std::wstring ChosenPageUrl(const Entry& e)
{
    int bi = PickBuild(e);
    if (bi >= 0 && !e.builds[bi].pageUrl.empty()) return e.builds[bi].pageUrl;
    for (size_t i = 0; i < e.builds.size(); ++i)
        if (!e.builds[i].pageUrl.empty()) return e.builds[i].pageUrl;
    return std::wstring();
}

// Opens the program's website, falling back to its download page.
static void OpenWebsite(bool downloadPage)
{
    int ei = SelectedEntry();
    if (ei < 0) {
        Message(L"Select a program first.");
        return;
    }
    const Entry& e = g.lib.entries[ei];
    std::wstring page = ChosenPageUrl(e);
    std::wstring first = downloadPage ? page : e.website;
    std::wstring second = downloadPage ? e.website : page;
    if (!first.empty()) OpenWebUrl(Owner(), first);
    else if (!second.empty()) OpenWebUrl(Owner(), second);
    else Message(L"No website or download page has been added for " + e.name + L".\n\nEdit the program to add one.");
}

static void OpenItemPage()
{
    std::vector<DlItem*> sel = SelectedDownloads(false);
    if (sel.empty()) {
        Message(L"Select a download in the list first.");
        return;
    }
    if (sel[0]->pageUrl.empty()) Message(L"No download page has been added for " + sel[0]->name + L".");
    else OpenWebUrl(Owner(), sel[0]->pageUrl);
}

static void AcceptNewHash()
{
    std::vector<DlItem*> sel = SelectedDownloads(false);
    int accepted = 0;
    for (size_t i = 0; i < sel.size(); ++i) {
        DlItem* it = sel[i];
        g.queue.Lock();
        bool mismatch = it->state == DL_MISMATCH;
        std::wstring sha = it->actualSha;
        long long size = it->done;
        g.queue.Unlock();
        if (!mismatch || !IsValidSha256(sha)) continue;
        int ei = g.lib.FindEntry(it->entryId);
        if (ei >= 0 && it->buildIndex < (int)g.lib.entries[ei].builds.size()) {
            Build& b = g.lib.entries[ei].builds[it->buildIndex];
            b.sha256 = sha;
            if (size > 0) b.size = size;
            MarkDirty();
        }
        g.queue.Lock();
        it->expectedSha = sha;
        it->state = DL_DONE;
        it->message = L"New SHA-256 accepted (save the list to keep it)";
        g.queue.Unlock();
        g.queue.Touch();
        ++accepted;
    }
    if (!accepted)
        Message(L"Select a download marked as a SHA-256 or size mismatch first.\n\n"
                L"Only accept the new file if you trust where it came from (for example, the publisher released an update).");
    RefreshDownloads(true);
    RefreshMainRows();
}

static void RunInstallers()
{
    if (g.queue.IsInstalling()) {
        Message(L"Installers are already running. Wait for them to finish.");
        return;
    }
    std::vector<DlItem*> sel = SelectedDownloads(true);
    // Install by step (step 1 first); within a step, and without a step, they keep their list order.
    std::stable_sort(sel.begin(), sel.end(), [](DlItem* a, DlItem* b) {
        int ea = g.lib.FindEntry(a->entryId), eb = g.lib.FindEntry(b->entryId);
        int sa = ea >= 0 && g.lib.entries[ea].step > 0 ? g.lib.entries[ea].step : 1000000;
        int sb = eb >= 0 && g.lib.entries[eb].step > 0 ? g.lib.entries[eb].step : 1000000;
        return sa < sb;
    });
    std::vector<DlItem*> list;
    std::wstring names;
    g.queue.Lock();
    for (size_t i = 0; i < sel.size(); ++i) {
        DlItem* it = sel[i];
        if (it->state != DL_DONE && it->state != DL_CACHED) continue;
        list.push_back(it);
        names += L"    " + it->name + (it->silentArgs.empty() ? L"   (normal setup window)" : L"   (silent: " + it->silentArgs + L")") + L"\n";
    }
    g.queue.Unlock();
    if (list.empty()) {
        Message(L"There is nothing to install yet.\n\nDownload software first. Finished downloads can then be installed - "
                L"select some rows in the download list to install only those.");
        return;
    }
    std::wstring q = Fmt(L"Run these %d installer(s) one after another?\n\n", (int)list.size()) + names +
                     L"\nPrograms without silent switches show their normal setup window. Windows may ask for "
                     L"administrator permission.";
    if (MessageBoxW(Owner(), q.c_str(), kAppName, MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    g.queue.StartInstall(list);
    RefreshDownloads(true);
}

static void ShowDownloadInFolder()
{
    std::vector<DlItem*> sel = SelectedDownloads(false);
    if (sel.empty()) {
        OpenFolder(g.downloadFolder);
        return;
    }
    std::wstring path = sel[0]->destPath;
    if (FileExists(path)) {
        std::wstring args = L"/select,\"" + path + L"\"";
        ShellExecuteW(Owner(), L"open", L"explorer.exe", args.c_str(), NULL, SW_SHOWNORMAL);
    } else {
        OpenFolder(PathDir(path));
    }
}

static void ForSelectedDownloads(int cmd)
{
    std::vector<DlItem*> sel = SelectedDownloads(true);
    for (size_t i = 0; i < sel.size(); ++i) {
        switch (cmd) {
        case ID_DL_PAUSE: g.queue.Pause(sel[i]); break;
        case ID_DL_RESUME:  // continues paused downloads and retries failed/cancelled ones
            g.queue.Resume(sel[i]);
            g.queue.Retry(sel[i]);
            break;
        case ID_DL_CANCEL: g.queue.Cancel(sel[i]); break;
        }
    }
    RefreshDownloads(true);
}

// ---------------------------------------------------------------- options window

static INT_PTR CALLBACK OptionsProc(HWND dlg, UINT msg, WPARAM wp, LPARAM)
{
    switch (msg) {
    case WM_INITDIALOG: {
        SetDlgItemTextW(dlg, IDC_O_FOLDER, g.downloadFolder.c_str());
        HWND combo = GetDlgItem(dlg, IDC_O_TARGET);
        for (size_t i = 0; i < g.targets.size(); ++i)
            SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)g.targets[i].label.c_str());
        SendMessageW(combo, CB_SETCURSEL, g.target, 0);
        CheckDlgButton(dlg, IDC_O_ONLYCOMPAT, g.set.onlyCompatible ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dlg, IDC_O_ASKVER, g.set.askVersion ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dlg, IDC_O_INSECURE, g.set.insecure ? BST_CHECKED : BST_UNCHECKED);
        return TRUE;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_O_BROWSE: {
            std::wstring path = Trim(GetDlgText(dlg, IDC_O_FOLDER));
            if (path.empty()) path = g.downloadFolder;
            if (BrowseForFolder(dlg, path)) SetDlgItemTextW(dlg, IDC_O_FOLDER, path.c_str());
            return TRUE;
        }
        case IDC_O_RESET:
            SetDlgItemTextW(dlg, IDC_O_FOLDER, DefaultDownloadFolder().c_str());
            return TRUE;
        case IDC_O_INSECURE:
            if (IsDlgButtonChecked(dlg, IDC_O_INSECURE) == BST_CHECKED && !g.set.insecure) {
                int r = MessageBoxW(dlg,
                                    L"Allow downloads from servers whose HTTPS certificate cannot be checked?\n\n"
                                    L"Only use this if a download fails with a certificate error and you trust the site. "
                                    L"SHA-256 checks still protect downloads that have a hash in the list.",
                                    kAppName, MB_YESNO | MB_ICONWARNING);
                if (r != IDYES) CheckDlgButton(dlg, IDC_O_INSECURE, BST_UNCHECKED);
            }
            return TRUE;
        case IDOK: {
            std::wstring folder = ResolveFromExe(Trim(GetDlgText(dlg, IDC_O_FOLDER)));
            if (folder.empty()) folder = DefaultDownloadFolder();
            if (!EnsureDir(folder)) {
                MessageBoxW(dlg, (L"This folder cannot be used:\n" + folder).c_str(), kAppName, MB_OK | MB_ICONEXCLAMATION);
                SetFocus(GetDlgItem(dlg, IDC_O_FOLDER));
                return TRUE;
            }
            int t = (int)SendDlgItemMessageW(dlg, IDC_O_TARGET, CB_GETCURSEL, 0, 0);
            if (t >= 0 && t < (int)g.targets.size()) g.target = t;
            g.set.target = g.target;
            g.set.onlyCompatible = IsDlgButtonChecked(dlg, IDC_O_ONLYCOMPAT) == BST_CHECKED;
            g.set.askVersion = IsDlgButtonChecked(dlg, IDC_O_ASKVER) == BST_CHECKED;
            g.set.insecure = IsDlgButtonChecked(dlg, IDC_O_INSECURE) == BST_CHECKED;
            HttpSetInsecure(g.set.insecure);
            SetDownloadFolder(folder);  // also saves the settings
            EndDialog(dlg, IDOK);
            return TRUE;
        }
        case IDCANCEL:
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

static void ShowOptions()
{
    if (DialogBoxParamW(g.inst, MAKEINTRESOURCEW(IDD_OPTIONS), Owner(), OptionsProc, 0) != IDOK) return;
    SendMessageW(g.targetCombo, CB_SETCURSEL, g.target, 0);
    RefreshList();
}

static void OnCommand(int id, int code);

static void ShowContextMenu(HWND from, int x, int y)
{
    HMENU m = CreatePopupMenu();
    if (from == g.list) {
        bool sel = SelectedEntry() >= 0;
        UINT f = sel ? MF_STRING : MF_STRING | MF_GRAYED;
        AppendMenuW(m, MF_STRING, ID_ENTRY_ADD, L"&Add software...");
        AppendMenuW(m, f, ID_ENTRY_EDIT, L"&Edit...");
        AppendMenuW(m, f, ID_ENTRY_REMOVE, L"&Remove");
        AppendMenuW(m, f, ID_OPEN_WEBSITE, L"Open &website");
        AppendMenuW(m, f, ID_OPEN_DLPAGE, L"Open download &page");
        AppendMenuW(m, MF_SEPARATOR, 0, NULL);
        if (sel) {
            // Set step > Step 1 ... (one past the highest used step), No step, Other number...
            int sei = SelectedEntry();
            int cur = g.lib.entries[sei].step;
            int top = g.lib.MaxStep() + 1;
            if (top < 5) top = 5;
            if (top > 30) top = 30;
            HMENU steps = CreatePopupMenu();
            for (int s = 1; s <= top; ++s)
                AppendMenuW(steps, MF_STRING | (s == cur ? MF_CHECKED : 0), kStepMenuBase + s,
                            s == 1 ? L"Step 1 (get first)" : Fmt(L"Step %d", s).c_str());
            AppendMenuW(steps, MF_SEPARATOR, 0, NULL);
            AppendMenuW(steps, MF_STRING | (cur <= 0 ? MF_CHECKED : 0), kStepMenuBase, L"No step");
            AppendMenuW(steps, MF_STRING, ID_ORDER_ADD, L"Other number...");
            AppendMenuW(m, MF_POPUP, (UINT_PTR)steps, L"Set &step");
        }
        int ei = SelectedEntry();
        if (ei >= 0 && !g.lib.entries[ei].builds.empty()) {
            // One line per action: "Download ..." for the file, "Open page ..." for its web page.
            HMENU sub = CreatePopupMenu();
            const Entry& e = g.lib.entries[ei];
            for (size_t i = 0; i < e.builds.size() && (int)i < kMenuMax; ++i) {
                const Build& b = e.builds[i];
                std::wstring t = b.version.empty() ? std::wstring(L"(no version)") : b.version;
                if (!b.label.empty() && b.label != b.version) t += L"  -  " + b.label;
                t += L"   [" + OsListSummary(b.os) + L", " + ArchListSummary(b.arch) + L"]";
                if (i > 0) AppendMenuW(sub, MF_SEPARATOR, 0, NULL);
                if (b.HasDirect()) AppendMenuW(sub, MF_STRING, kBuildMenuBase + (UINT)i, (L"Download:  " + t).c_str());
                if (!b.pageUrl.empty()) AppendMenuW(sub, MF_STRING, kPageMenuBase + (UINT)i, (L"Open page:  " + t).c_str());
            }
            AppendMenuW(m, MF_POPUP, (UINT_PTR)sub, L"Download a specific &version");
        }
        AppendMenuW(m, MF_SEPARATOR, 0, NULL);
        AppendMenuW(m, f, ID_CHECK_CAT, L"&Tick everything in this category");
        AppendMenuW(m, f, ID_UNCHECK_CAT, L"&Untick everything in this category");
        AppendMenuW(m, MF_STRING, ID_CHECK_ALL, L"Tick all &shown");
        AppendMenuW(m, MF_STRING, ID_UNCHECK_ALL, L"Untick a&ll");
        AppendMenuW(m, MF_SEPARATOR, 0, NULL);
        AppendMenuW(m, MF_STRING, ID_CATEGORIES, L"&Categories...");
        AppendMenuW(m, MF_STRING, ID_DOWNLOAD, L"&Download ticked");
    } else {
        AppendMenuW(m, MF_STRING, ID_DL_PAUSE, L"&Pause");
        AppendMenuW(m, MF_STRING, ID_DL_RESUME, L"&Resume / Retry");
        AppendMenuW(m, MF_STRING, ID_DL_CANCEL, L"&Cancel");
        AppendMenuW(m, MF_SEPARATOR, 0, NULL);
        AppendMenuW(m, MF_STRING, ID_DL_SHOW, L"&Show in folder");
        AppendMenuW(m, MF_STRING, ID_OPEN_DLPAGE, L"Open &download page");
        AppendMenuW(m, MF_STRING, ID_DL_ACCEPT, L"&Accept new SHA-256 (publisher updated the file)");
        AppendMenuW(m, MF_SEPARATOR, 0, NULL);
        AppendMenuW(m, MF_STRING, ID_INSTALL, L"&Install...");
        AppendMenuW(m, MF_STRING, ID_DL_CLEAR, L"C&lear finished");
    }
    if (x == -1 && y == -1) {
        RECT rc;
        GetWindowRect(from, &rc);
        x = rc.left + S(20);
        y = rc.top + S(20);
    }
    int cmd = (int)TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_RETURNCMD, x, y, 0, g.hwnd, NULL);
    DestroyMenu(m);
    if (cmd == ID_OPEN_DLPAGE && from == g.dlList) OpenItemPage();
    else if (cmd) OnCommand(cmd, 0);
}

// ---------------------------------------------------------------- custom draw

static LRESULT DrawDownloadList(NMLVCUSTOMDRAW* cd)
{
    switch (cd->nmcd.dwDrawStage) {
    case CDDS_PREPAINT:
        return CDRF_NOTIFYITEMDRAW;
    case CDDS_ITEMPREPAINT:
        return CDRF_NOTIFYSUBITEMDRAW;
    case CDDS_ITEMPREPAINT | CDDS_SUBITEM: {
        int row = (int)cd->nmcd.dwItemSpec;
        DlState state = DL_QUEUED;
        InstState inst = INST_NONE;
        long long done = 0, total = -1;
        bool valid = false;
        g.queue.Lock();
        if (row >= 0 && row < (int)g.queue.items.size()) {
            DlItem* it = g.queue.items[row];
            state = it->state;
            inst = it->inst;
            done = it->done;
            total = it->total;
            valid = true;
        }
        g.queue.Unlock();
        if (!valid) return CDRF_DODEFAULT;
        if (cd->iSubItem == DCOL_PROGRESS) {
            RECT rc;
            ListView_GetSubItemRect(g.dlList, row, DCOL_PROGRESS, LVIR_BOUNDS, &rc);
            HDC dc = cd->nmcd.hdc;
            bool selected = (ListView_GetItemState(g.dlList, row, LVIS_SELECTED) & LVIS_SELECTED) != 0;
            FillRect(dc, &rc, GetSysColorBrush(selected && GetFocus() == g.dlList ? COLOR_HIGHLIGHT : COLOR_WINDOW));
            RECT bar = rc;
            InflateRect(&bar, -S(3), -S(2));
            FrameRect(dc, &bar, GetSysColorBrush(COLOR_BTNSHADOW));
            InflateRect(&bar, -1, -1);
            FillRect(dc, &bar, GetSysColorBrush(COLOR_WINDOW));
            double frac = 0;
            if (state == DL_DONE || state == DL_CACHED) frac = 1;
            else if (total > 0) frac = (double)done / (double)total;
            if (frac > 1) frac = 1;
            COLORREF color = RGB(6, 176, 37);
            if (state == DL_FAILED || state == DL_MISMATCH) color = RGB(218, 38, 38);
            else if (state == DL_PAUSED || state == DL_CANCELLED) color = RGB(218, 165, 32);
            else if (state == DL_VERIFYING) color = RGB(51, 153, 255);
            RECT fill = bar;
            fill.right = fill.left + (int)((bar.right - bar.left) * frac);
            if (fill.right > fill.left) {
                HBRUSH br = CreateSolidBrush(color);
                FillRect(dc, &fill, br);
                DeleteObject(br);
            }
            wchar_t text[64] = L"";
            ListView_GetItemText(g.dlList, row, DCOL_PROGRESS, text, 64);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(0, 0, 0));
            HGDIOBJ oldFont = SelectObject(dc, g.font);
            DrawTextW(dc, text, -1, &bar, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            SelectObject(dc, oldFont);
            return CDRF_SKIPDEFAULT;
        }
        cd->clrText = GetSysColor(COLOR_WINDOWTEXT);
        if (cd->iSubItem == DCOL_STATUS) {
            if (inst == INST_FAILED || state == DL_FAILED || state == DL_MISMATCH) cd->clrText = RGB(200, 0, 0);
            else if (inst == INST_DONE || state == DL_DONE || state == DL_CACHED) cd->clrText = RGB(0, 128, 0);
        }
        return CDRF_NEWFONT;
    }
    }
    return CDRF_DODEFAULT;
}

static LRESULT DrawMainList(NMLVCUSTOMDRAW* cd)
{
    switch (cd->nmcd.dwDrawStage) {
    case CDDS_PREPAINT:
        return CDRF_NOTIFYITEMDRAW;
    case CDDS_ITEMPREPAINT: {
        int ei = (int)cd->nmcd.lItemlParam;
        if (ei >= 0 && ei < (int)g.lib.entries.size()) {
            const Entry& e = g.lib.entries[ei];
            if (!e.builds.empty() && PickBuild(e) < 0) {
                cd->clrText = GetSysColor(COLOR_GRAYTEXT);
                return CDRF_NEWFONT;
            }
        }
        return CDRF_DODEFAULT;
    }
    }
    return CDRF_DODEFAULT;
}

// ---------------------------------------------------------------- layout

// The program list handles Up/Down/Home/End itself. In group view, Windows otherwise moves
// the keyboard focus onto group headers, and a focused header selects its whole group.
// Rows are inserted in display order, so the next program is simply the next row.
static WNDPROC g_listProc = NULL;

static LRESULT CALLBACK ListKeyProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_KEYDOWN && (wp == VK_UP || wp == VK_DOWN || wp == VK_HOME || wp == VK_END) &&
        !(GetKeyState(VK_SHIFT) & 0x8000) && !(GetKeyState(VK_CONTROL) & 0x8000)) {
        int count = ListView_GetItemCount(hwnd);
        if (count > 0) {
            int cur = ListView_GetNextItem(hwnd, -1, LVNI_FOCUSED);
            if (cur < 0) cur = ListView_GetNextItem(hwnd, -1, LVNI_SELECTED);
            int next;
            if (wp == VK_HOME) next = 0;
            else if (wp == VK_END) next = count - 1;
            else if (cur < 0) next = 0;
            else next = cur + (wp == VK_DOWN ? 1 : -1);
            if (next < 0) next = 0;
            if (next >= count) next = count - 1;
            ListView_SetItemState(hwnd, -1, 0, LVIS_SELECTED);
            ListView_SetItemState(hwnd, next, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_EnsureVisible(hwnd, next, FALSE);
        }
        return 0;
    }
    return CallWindowProcW(g_listProc, hwnd, msg, wp, lp);
}

static HWND MakeCtl(const wchar_t* cls, const wchar_t* text, DWORD style, DWORD ex, int id)
{
    HWND h = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, g.hwnd,
                             (HMENU)(INT_PTR)id, g.inst, NULL);
    SendMessageW(h, WM_SETFONT, (WPARAM)g.font, FALSE);
    return h;
}

static HWND MakeButton(const wchar_t* text, int id)
{
    return MakeCtl(L"BUTTON", text, BS_PUSHBUTTON | WS_TABSTOP, 0, id);
}

static void Place(HWND h, int x, int y, int w, int hgt)
{
    SetWindowPos(h, NULL, x, y, w > 0 ? w : 0, hgt > 0 ? hgt : 0, SWP_NOZORDER | SWP_NOACTIVATE);
}

static void Layout()
{
    RECT rc;
    GetClientRect(g.hwnd, &rc);
    int W = rc.right, H = rc.bottom;
    SendMessageW(g.status, WM_SIZE, 0, 0);
    RECT sr;
    GetWindowRect(g.status, &sr);
    int sh = sr.bottom - sr.top;
    int parts[2] = { W * 52 / 100, -1 };
    SendMessageW(g.status, SB_SETPARTS, 2, (LPARAM)parts);
    UpdateStatus();   // the second part only exists from here on

    int m = S(8), bh = S(25), gap = S(6);
    int labelY = (bh - g.textH) / 2;
    int editH = g.textH + S(9);
    int editY = (bh - editH) / 2;

    // Row 0: whose list this is, Save, Import, Options
    int x = m, y = m;
    Place(g.lblDevice, x, y + labelY, S(44), g.textH + 2); x += S(46);
    int rightBtns = S(70) + gap + S(80) + gap + S(80);
    int comboW = W - m - rightBtns - S(16) - x;
    if (comboW > S(420)) comboW = S(420);
    if (comboW < S(150)) comboW = S(150);
    Place(g.deviceCombo, x, y + editY, comboW, S(400)); x += comboW + S(16);
    Place(g.btnSave, x, y, S(70), bh); x += S(70) + gap;
    Place(g.btnImport, x, y, S(80), bh); x += S(80) + gap;
    Place(g.btnOptions, x, y, S(80), bh);
    y += bh + m;

    // Row 1: Add / Edit / Remove, view, "show for", search box on the right
    x = m;
    Place(g.btnAdd, x, y, S(115), bh); x += S(115) + gap;
    Place(g.btnEdit, x, y, S(70), bh); x += S(70) + gap;
    Place(g.btnRemove, x, y, S(75), bh); x += S(75) + S(16);
    Place(g.lblView, x, y + labelY, S(32), g.textH + 2); x += S(34);
    Place(g.viewCombo, x, y + editY, S(115), S(200)); x += S(115) + S(12);
    Place(g.lblTarget, x, y + labelY, S(52), g.textH + 2); x += S(54);
    // The "Show for" box and the search box share whatever width is left, so nothing overlaps.
    int avail = W - m - x - S(12) - S(48);
    int targetW = avail - S(170);
    if (targetW > S(215)) targetW = S(215);
    if (targetW < S(120)) targetW = S(120);
    int searchW = avail - targetW;
    if (searchW > S(260)) searchW = S(260);
    if (searchW < S(60)) searchW = S(60);
    Place(g.targetCombo, x, y + editY, targetW, S(400)); x += targetW + S(12);
    Place(g.search, W - m - searchW, y + editY, searchW, editH);
    Place(g.lblSearch, W - m - searchW - S(48), y + labelY, S(44), g.textH + 2);
    y += bh + m;

    int fixed = bh + m + bh + m / 2 + bh + m;
    int rest = H - sh - y - fixed;
    if (rest < S(120)) rest = S(120);
    int listH = rest * 60 / 100, dlH = rest - listH;
    Place(g.list, m, y, W - 2 * m, listH);
    y += listH + m;

    // Row 2: download button, folder
    x = m;
    Place(g.btnDownload, x, y, S(150), bh); x += S(150) + S(14);
    Place(g.lblFolder, x, y + labelY, S(50), g.textH + 2); x += S(52);
    int folderBtns = S(90) + gap + S(95);
    Place(g.folder, x, y + labelY, W - m - folderBtns - gap - x, g.textH + 2);
    Place(g.btnFolder, W - m - folderBtns, y, S(90), bh);
    Place(g.btnOpenFolder, W - m - S(95), y, S(95), bh);
    y += bh + m / 2;

    Place(g.dlList, m, y, W - 2 * m, dlH);
    y += dlH + m / 2;

    // Row 3: queue controls
    x = m;
    Place(g.btnPause, x, y, S(70), bh); x += S(70) + gap;
    Place(g.btnResume, x, y, S(110), bh); x += S(110) + gap;
    Place(g.btnCancel, x, y, S(70), bh); x += S(70) + gap;
    Place(g.btnClear, x, y, S(100), bh);
    Place(g.btnInstall, W - m - S(150), y, S(150), bh);
}

static void CreateControls()
{
    NONCLIENTMETRICSW ncm;
    ZeroMemory(&ncm, sizeof ncm);
    ncm.cbSize = sizeof ncm;
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0);
    g.font = CreateFontIndirectW(&ncm.lfMessageFont);
    HDC dc = GetDC(g.hwnd);
    g.scale = GetDeviceCaps(dc, LOGPIXELSY) / 96.0;
    HGDIOBJ old = SelectObject(dc, g.font);
    TEXTMETRICW tm;
    GetTextMetricsW(dc, &tm);
    g.textH = tm.tmHeight;
    SelectObject(dc, old);
    ReleaseDC(g.hwnd, dc);

    g.lblDevice = MakeCtl(L"STATIC", L"Device:", SS_LEFT | SS_NOPREFIX, 0, IDC_LBL_DEVICE);
    g.deviceCombo = MakeCtl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 0, IDC_DEVICE);
    g.btnSave = MakeButton(L"&Save", ID_FILE_SAVE);
    g.btnImport = MakeButton(L"&Import...", ID_IMPORT);
    g.btnOptions = MakeButton(L"O&ptions...", ID_OPTIONS);

    g.btnAdd = MakeButton(L"&Add software...", ID_ENTRY_ADD);
    g.btnEdit = MakeButton(L"&Edit...", ID_ENTRY_EDIT);
    g.btnRemove = MakeButton(L"&Remove", ID_ENTRY_REMOVE);
    g.lblView = MakeCtl(L"STATIC", L"View:", SS_LEFT | SS_NOPREFIX, 0, IDC_LBL_VIEW);
    g.viewCombo = MakeCtl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 0, IDC_VIEW);
    SendMessageW(g.viewCombo, CB_ADDSTRING, 0, (LPARAM)L"By category");
    SendMessageW(g.viewCombo, CB_ADDSTRING, 0, (LPARAM)L"By step");
    SendMessageW(g.viewCombo, CB_SETCURSEL, g.set.viewMode, 0);
    g.lblTarget = MakeCtl(L"STATIC", L"Show for:", SS_LEFT | SS_NOPREFIX, 0, IDC_LBL_TARGET);
    g.targetCombo = MakeCtl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 0, IDC_TARGET);
    g.lblSearch = MakeCtl(L"STATIC", L"Search:", SS_RIGHT | SS_NOPREFIX, 0, IDC_LBL_SEARCH);
    g.search = MakeCtl(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, WS_EX_CLIENTEDGE, IDC_SEARCH);
    SendMessageW(g.search, EM_SETCUEBANNER, TRUE, (LPARAM)L"Type to find a program");

    g.list = MakeCtl(WC_LISTVIEWW, L"", LVS_REPORT | LVS_SHOWSELALWAYS | WS_TABSTOP, WS_EX_CLIENTEDGE, IDC_LIST);
    ListView_SetExtendedListViewStyle(g.list, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    g_listProc = (WNDPROC)SetWindowLongPtrW(g.list, GWLP_WNDPROC, (LONG_PTR)ListKeyProc);
    AddColumn(g.list, COL_NAME, L"Name", S(200));
    AddColumn(g.list, COL_VERSION, L"Version", S(170));
    AddColumn(g.list, COL_SIZE, L"Size", S(70), LVCFMT_RIGHT);
    AddColumn(g.list, COL_STATUS, L"Status", S(120));
    AddColumn(g.list, COL_DESC, L"Description", S(300));
    AddColumn(g.list, COL_NOTES, L"Notes", S(220));

    g.btnDownload = MakeButton(L"&Download ticked (F5)", ID_DOWNLOAD);
    g.lblFolder = MakeCtl(L"STATIC", L"Save to:", SS_LEFT | SS_NOPREFIX, 0, IDC_LBL_FOLDER);
    g.folder = MakeCtl(L"STATIC", L"", SS_LEFT | SS_NOPREFIX | SS_PATHELLIPSIS, 0, IDC_FOLDER);
    g.btnFolder = MakeButton(L"C&hange...", ID_FOLDER_CHANGE);
    g.btnOpenFolder = MakeButton(L"&Open folder", ID_FOLDER_OPEN);

    g.dlList = MakeCtl(WC_LISTVIEWW, L"", LVS_REPORT | LVS_SHOWSELALWAYS | WS_TABSTOP, WS_EX_CLIENTEDGE, IDC_DLLIST);
    ListView_SetExtendedListViewStyle(g.dlList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    AddColumn(g.dlList, DCOL_NAME, L"Download", S(260));
    AddColumn(g.dlList, DCOL_SIZE, L"Size", S(70), LVCFMT_RIGHT);
    AddColumn(g.dlList, DCOL_PROGRESS, L"Progress", S(130));
    AddColumn(g.dlList, DCOL_STATUS, L"Status", S(380));

    g.btnPause = MakeButton(L"P&ause", ID_DL_PAUSE);
    g.btnResume = MakeButton(L"Res&ume / Retry", ID_DL_RESUME);
    g.btnCancel = MakeButton(L"Ca&ncel", ID_DL_CANCEL);
    g.btnClear = MakeButton(L"C&lear finished", ID_DL_CLEAR);
    g.btnInstall = MakeButton(L"&Install downloaded...", ID_INSTALL);

    // No size grip: this is a tab page, not the window's own status bar.
    g.status = CreateWindowExW(0, STATUSCLASSNAMEW, NULL, WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, g.hwnd,
                               (HMENU)(INT_PTR)IDC_STATUSBAR, g.inst, NULL);
    SendMessageW(g.status, WM_SETFONT, (WPARAM)g.font, FALSE);

    // Explorer-style list look on Vista and later (uxtheme loaded dynamically; XP keeps its own look)
    if (IsVistaOrLater()) {
        typedef HRESULT (WINAPI *SetWindowThemeFn)(HWND, LPCWSTR, LPCWSTR);
        HMODULE ux = LoadLibraryW(L"uxtheme.dll");
        SetWindowThemeFn fn = ux ? (SetWindowThemeFn)(void*)GetProcAddress(ux, "SetWindowTheme") : NULL;
        if (fn) {
            fn(g.list, L"Explorer", NULL);
            fn(g.dlList, L"Explorer", NULL);
        }
    }

    // "Show for" choices
    TargetOpt here;
    here.label = L"This PC (" + OsDisplayName(g.thisOs) + L" " + ArchDisplayName(g.thisArch) + L")";
    here.os = g.thisOs;
    here.arch = g.thisArch;
    here.any = false;
    g.targets.push_back(here);
    for (int i = 0; i < kOsCount; ++i) {
        for (int a = 0; a < 2; ++a) {
            TargetOpt t;
            t.os = kOsIds[i];
            t.arch = a == 0 ? L"x86" : L"x64";
            t.label = OsDisplayName(t.os) + L" " + ArchDisplayName(t.arch);
            t.any = false;
            g.targets.push_back(t);
        }
    }
    TargetOpt every;
    every.label = L"Every Windows version (all downloads)";
    every.any = true;
    g.targets.push_back(every);
    g.target = g.set.target >= 0 && g.set.target < (int)g.targets.size() ? g.set.target : 0;

    for (size_t i = 0; i < g.targets.size(); ++i)
        SendMessageW(g.targetCombo, CB_ADDSTRING, 0, (LPARAM)g.targets[i].label.c_str());
    SendMessageW(g.targetCombo, CB_SETCURSEL, g.target, 0);

    UpdateFolderLabel();
    UpdateTitle();
    FillDeviceCombo();
    RefreshList();
    RefreshDownloads(true);
    Layout();
    SetTimer(g.hwnd, kTimerRefresh, 300, NULL);
}

// ---------------------------------------------------------------- window procedure

static void OnCommand(int id, int code)
{
    switch (id) {
    case ID_FILE_SAVE: DoSave(); break;
    case ID_IMPORT: ImportList(); break;
    case ID_ENTRY_ADD: AddEntry(); break;
    case ID_ENTRY_EDIT: EditEntry(); break;
    case ID_ENTRY_REMOVE: RemoveEntries(); break;
    case ID_OPEN_WEBSITE: OpenWebsite(false); break;
    case ID_OPEN_DLPAGE:
        if (GetFocus() == g.dlList) OpenItemPage();
        else OpenWebsite(true);
        break;
    case ID_CATEGORIES:
        if (CategoriesDialog(Owner(), g.lib)) {
            MarkDirty();
            RefreshList();
        }
        break;
    case ID_CHECK_ALL: SetChecks(true, NULL); break;
    case ID_UNCHECK_ALL: SetChecks(false, NULL); break;
    case ID_CHECK_CAT: CheckCategory(true); break;
    case ID_UNCHECK_CAT: CheckCategory(false); break;
    case ID_FOCUS_SEARCH:
        SetFocus(g.search);
        SendMessageW(g.search, EM_SETSEL, 0, -1);
        break;
    case ID_DOWNLOAD: StartDownloads(); break;
    case ID_DL_PAUSE:
    case ID_DL_RESUME:
    case ID_DL_CANCEL: ForSelectedDownloads(id); break;
    case ID_DL_CLEAR:
        g.queue.ClearFinished();
        g.dlRebuild = true;
        RefreshDownloads(true);
        break;
    case ID_DL_ACCEPT: AcceptNewHash(); break;
    case ID_DL_SHOW: ShowDownloadInFolder(); break;
    case ID_FOLDER_CHANGE: ChooseFolder(); break;
    case ID_FOLDER_OPEN: OpenFolder(g.downloadFolder); break;
    case ID_INSTALL: RunInstallers(); break;
    case ID_OPTIONS: ShowOptions(); break;
    case ID_ORDER_ADD: AskStep(); break;            // Set step...
    case ID_ORDER_UP: ApplyStep(0, -1); break;      // Earlier step
    case ID_ORDER_DOWN: ApplyStep(0, +1); break;    // Later step
    case IDC_DEVICE:
        if (code == CBN_SELCHANGE) OnDeviceComboChange();
        break;
    case IDC_VIEW:
        if (code == CBN_SELCHANGE) {
            g.set.viewMode = (int)SendMessageW(g.viewCombo, CB_GETCURSEL, 0, 0) == 1 ? 1 : 0;
            g.set.Save();
            RefreshList(SelectedEntry());
        }
        break;
    case IDC_TARGET:
        if (code == CBN_SELCHANGE) {
            int sel = (int)SendMessageW(g.targetCombo, CB_GETCURSEL, 0, 0);
            if (sel >= 0 && sel < (int)g.targets.size()) g.target = sel;
            g.set.target = g.target;
            g.set.Save();
            RefreshList();
        }
        break;
    case IDC_SEARCH:
        if (code == EN_CHANGE) RefreshList();
        break;
    case IDOK:  // Enter key (forwarded by the main window)
        if (GetFocus() == g.list) EditEntry();
        else if (GetFocus() == g.search) SetFocus(g.list);
        break;
    case IDCANCEL:  // Esc key
        if (GetFocus() == g.search) SetWindowTextW(g.search, L"");
        break;
    default:
        if (id >= kBuildMenuBase && id < kBuildMenuBase + kMenuMax) DownloadSpecific(id - kBuildMenuBase, false);
        else if (id >= kPageMenuBase && id < kPageMenuBase + kMenuMax) DownloadSpecific(id - kPageMenuBase, true);
        else if (id >= kStepMenuBase && id <= kStepMenuBase + 30) ApplyStep(id - kStepMenuBase, 0);
        break;
    }
}

static LRESULT OnNotify(NMHDR* nm)
{
    if (nm->idFrom == IDC_LIST) {
        switch (nm->code) {
        case LVN_ITEMCHANGED: {
            NMLISTVIEW* lv = (NMLISTVIEW*)nm;
            if (!g.populating && (lv->uChanged & LVIF_STATE) &&
                ((lv->uNewState ^ lv->uOldState) & LVIS_STATEIMAGEMASK)) {
                int ei = (int)lv->lParam;
                if (ei >= 0 && ei < (int)g.lib.entries.size()) {
                    g.lib.entries[ei].checked = ((lv->uNewState & LVIS_STATEIMAGEMASK) >> 12) == 2;
                    UpdateStatus();
                }
            }
            break;
        }
        case NM_DBLCLK: {
            NMITEMACTIVATE* ia = (NMITEMACTIVATE*)nm;
            if (ia->iItem >= 0) EditEntry();
            break;
        }
        case NM_RETURN: EditEntry(); break;
        case LVN_KEYDOWN:
            if (((NMLVKEYDOWN*)nm)->wVKey == VK_DELETE) RemoveEntries();
            break;
        case NM_CUSTOMDRAW: return DrawMainList((NMLVCUSTOMDRAW*)nm);
        }
    } else if (nm->idFrom == IDC_DLLIST) {
        if (nm->code == NM_CUSTOMDRAW) return DrawDownloadList((NMLVCUSTOMDRAW*)nm);
        if (nm->code == NM_DBLCLK) ShowDownloadInFolder();
    }
    return 0;
}

static LRESULT CALLBACK PanelProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        g.hwnd = hwnd;
        CreateControls();
        return 0;
    case WM_SIZE:
        if (wp != SIZE_MINIMIZED) Layout();
        return 0;
    case WM_COMMAND:
        OnCommand(LOWORD(wp), HIWORD(wp));
        return 0;
    case WM_NOTIFY:
        return OnNotify((NMHDR*)lp);
    case WM_CONTEXTMENU:
        if ((HWND)wp == g.list || (HWND)wp == g.dlList) {
            ShowContextMenu((HWND)wp, (short)LOWORD(lp), (short)HIWORD(lp));
            return 0;
        }
        break;
    case WM_TIMER:
        if (wp == kTimerRefresh) RefreshDownloads(false);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, kTimerRefresh);
        if (g.font) DeleteObject(g.font);
        g.font = NULL;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// Picks the device to show after this PC's scan or a change on disk.
static void Reconcile()
{
    DeviceRef found;
    g.thisPcSaved = FindThisPc(&found);
    if (g.thisPcSaved) g.thisPcRef = found;
    // A device that is gone (deleted, or its folder deleted): fall back to this PC.
    if (g.hasDevice && !DeviceFileExists(g.cur)) {
        if (g.thisPcSaved && LoadDeviceList(g.thisPcRef, false)) return;
        ShowUnsavedThisPc();
        return;
    }
    // This PC's list: switch to its saved device once there is one (if nothing unsaved is lost).
    if (!g.hasDevice && g.thisPcSaved && !g.lib.dirty && LoadDeviceList(g.thisPcRef, false)) return;
    FillDeviceCombo();
}

} // namespace sw

// ================================================================ outside view (software.h)

using namespace sw;

bool Software_List(const std::wstring& json, std::vector<SoftwareLine>* out)
{
    out->clear();
    if (sw::Trim(json).empty()) return false;
    Library lib;
    std::wstring err;
    if (!lib.FromJson(sw::WideToUtf8(json), L"software", err)) return false;
    for (size_t c = 0; c < lib.categories.size(); ++c) {
        std::vector<SoftwareLine> lines;
        for (size_t i = 0; i < lib.entries.size(); ++i) {
            const Entry& e = lib.entries[i];
            if (lstrcmpiW(e.category.c_str(), lib.categories[c].c_str()) != 0) continue;
            SoftwareLine l;
            l.category = lib.categories[c];
            l.name = e.name;
            for (size_t b = 0; b < e.builds.size(); ++b) {
                if (e.builds[b].version.empty()) continue;
                if (!l.version.empty()) l.version += L", ";
                l.version += e.builds[b].version;
            }
            lines.push_back(l);
        }
        std::sort(lines.begin(), lines.end(), [](const SoftwareLine& a, const SoftwareLine& b) {
            return lstrcmpiW(a.name.c_str(), b.name.c_str()) < 0;
        });
        out->insert(out->end(), lines.begin(), lines.end());
    }
    return true;
}

bool SoftwarePanel_Register()
{
    g.inst = GetModuleHandleW(NULL);
    WSADATA wsa;
    g.wsaOk = WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    g.set.Load();
    g.thisOs = DetectOsId();
    g.thisArch = DetectArch();
    HttpSetInsecure(g.set.insecure);
    ResolveDownloadFolder();
    g.accel = LoadAcceleratorsW(g.inst, MAKEINTRESOURCEW(IDR_SW_ACCEL));

    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = PanelProc;
    wc.hInstance = g.inst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = kWndClass;
    return RegisterClassExW(&wc) != 0;
}

HWND SoftwarePanel_Create(HWND parent)
{
    return CreateWindowExW(WS_EX_CONTROLPARENT, kWndClass, L"", WS_CHILD | WS_CLIPCHILDREN, 0, 0, 0, 0, parent, NULL,
                           g.inst, NULL);
}

HWND SoftwarePanel_Window()
{
    return g.hwnd;
}

HACCEL SoftwarePanel_Accel()
{
    return g.accel;
}

void SoftwarePanel_OnShow()
{
    Reconcile();   // devices may have been saved, moved or deleted on the other tabs
    RefreshMainRows();
    SetFocus(g.list);
}

void SoftwarePanel_SetScan(const ScanResult& scan)
{
    bool first = !g.scanned;
    g.scanned = true;
    g.thisPc = scan.info;
    if (!first) {
        FillDeviceCombo();
        return;
    }
    DeviceRef found;
    g.thisPcSaved = FindThisPc(&found);
    if (g.thisPcSaved) g.thisPcRef = found;
    if (!g.hasDevice && !g.lib.dirty && g.thisPcSaved) LoadDeviceList(g.thisPcRef, false);
    else FillDeviceCombo();
}

void SoftwarePanel_OpenDevice(const std::wstring& folder, const std::wstring& name)
{
    DeviceRef r;
    r.folder = folder;
    r.name = name;
    if (g.hasDevice && SameRef(r, g.cur)) {
        FillDeviceCombo();
        return;
    }
    if (!ConfirmDiscard()) return;
    LoadDeviceList(r, true);
}

void SoftwarePanel_DeviceMoved(const std::wstring& fromFolder, const std::wstring& fromName,
                               const std::wstring& toFolder, const std::wstring& toName)
{
    DeviceRef from;
    from.folder = fromFolder;
    from.name = fromName;
    if (g.hasDevice && SameRef(g.cur, from)) {
        g.cur.folder = toFolder;
        g.cur.name = toName;
    }
    if (g.thisPcSaved && SameRef(g.thisPcRef, from)) {
        g.thisPcRef.folder = toFolder;
        g.thisPcRef.name = toName;
    }
    if (g.hwnd) FillDeviceCombo();
}

void SoftwarePanel_FolderRenamed(const std::wstring& from, const std::wstring& to)
{
    if (g.hasDevice && lstrcmpiW(g.cur.folder.c_str(), from.c_str()) == 0) g.cur.folder = to;
    if (g.thisPcSaved && lstrcmpiW(g.thisPcRef.folder.c_str(), from.c_str()) == 0) g.thisPcRef.folder = to;
    if (g.hwnd) FillDeviceCombo();
}

void SoftwarePanel_DevicesChanged()
{
    if (g.hwnd) Reconcile();
}

std::wstring SoftwarePanel_ListForNewDevice(const std::wstring& folder, const std::wstring& name)
{
    if (g.hasDevice || g.lib.entries.empty()) return std::wstring();
    std::string json = g.lib.ToJson();
    if (json.empty()) return std::wstring();
    // The list now belongs to the new device (Scan This PC writes it there).
    g.hasDevice = true;
    g.cur.folder = folder;
    g.cur.name = name;
    g.lib.dirty = false;
    UpdateTitle();
    UpdateStatus();
    return sw::Utf8ToWide(json);
}

bool SoftwarePanel_CanClose(HWND owner)
{
    if (g.queue.AnyActive()) {
        int r = MessageBoxW(owner, L"Downloads are still running. Stop them and exit?\n\n"
                                   L"Unfinished downloads continue where they stopped next time you download them.",
                            kAppName, MB_YESNO | MB_ICONQUESTION);
        if (r != IDYES) return false;
    }
    return ConfirmDiscard();
}

void SoftwarePanel_Shutdown()
{
    g.set.target = g.target;
    g.set.Save();
    g.queue.Shutdown();
    if (g.wsaOk) WSACleanup();
    g.wsaOk = false;
}
