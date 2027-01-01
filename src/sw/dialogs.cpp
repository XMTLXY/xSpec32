#include "dialogs.h"
#include "util.h"
#include "osinfo.h"
#include <commdlg.h>

namespace sw {

static const int kOsChecks[kOsCount] = { IDC_B_OS0, IDC_B_OS1, IDC_B_OS2, IDC_B_OS3, IDC_B_OS4, IDC_B_OS5, IDC_B_OS6 };

static HINSTANCE Inst() { return GetModuleHandleW(NULL); }

static void Warn(HWND dlg, const std::wstring& text, int focusId)
{
    MessageBoxW(dlg, text.c_str(), L"xSpec32", MB_OK | MB_ICONEXCLAMATION);
    if (focusId) SetFocus(GetDlgItem(dlg, focusId));
}

static void SetListViewText(HWND lv, int row, int col, const std::wstring& text)
{
    ListView_SetItemText(lv, row, col, (LPWSTR)text.c_str());
}

static void AddColumn(HWND lv, int index, const wchar_t* title, int width)
{
    LVCOLUMNW c;
    ZeroMemory(&c, sizeof c);
    c.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
    c.pszText = (LPWSTR)title;
    c.cx = width;
    c.iSubItem = index;
    SendMessageW(lv, LVM_INSERTCOLUMNW, index, (LPARAM)&c);
}

// ------------------------------------------------------------------ input box

struct InputData {
    const wchar_t* title;
    const wchar_t* prompt;
    std::wstring value;
};

static INT_PTR CALLBACK InputProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
    InputData* d = (InputData*)GetWindowLongPtrW(dlg, DWLP_USER);
    switch (msg) {
    case WM_INITDIALOG:
        d = (InputData*)lp;
        SetWindowLongPtrW(dlg, DWLP_USER, lp);
        SetWindowTextW(dlg, d->title);
        SetDlgItemTextW(dlg, IDC_I_PROMPT, d->prompt);
        SetDlgItemTextW(dlg, IDC_I_EDIT, d->value.c_str());
        SendDlgItemMessageW(dlg, IDC_I_EDIT, EM_SETSEL, 0, -1);
        SetFocus(GetDlgItem(dlg, IDC_I_EDIT));
        return FALSE;
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK) {
            d->value = Trim(GetDlgText(dlg, IDC_I_EDIT));
            EndDialog(dlg, IDOK);
            return TRUE;
        }
        if (LOWORD(wp) == IDCANCEL) {
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

bool InputDialog(HWND parent, const wchar_t* title, const wchar_t* prompt, std::wstring& value)
{
    InputData d = { title, prompt, value };
    if (DialogBoxParamW(Inst(), MAKEINTRESOURCEW(IDD_INPUT), parent, InputProc, (LPARAM)&d) != IDOK) return false;
    value = d.value;
    return true;
}

// ------------------------------------------------------------ download (build)

struct BuildData {
    Build b;
};

static void AutoFileName(HWND dlg)
{
    if (!Trim(GetDlgText(dlg, IDC_B_FILENAME)).empty()) return;
    std::vector<std::wstring> urls = SplitLines(GetDlgText(dlg, IDC_B_URLS));
    if (!urls.empty()) SetDlgItemTextW(dlg, IDC_B_FILENAME, FileNameFromUrl(urls[0]).c_str());
}

static void HashLocalFile(HWND dlg)
{
    wchar_t file[MAX_PATH * 2] = L"";
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = dlg;
    ofn.lpstrFilter = L"Programs and installers\0*.exe;*.msi;*.msu;*.zip;*.7z\0All files (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.lpstrTitle = L"Choose the file to calculate the SHA-256 of";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_EXPLORER;
    if (!GetOpenFileNameW(&ofn)) return;
    HCURSOR old = SetCursor(LoadCursor(NULL, IDC_WAIT));
    std::wstring hex;
    int r = HashFileSha256(file, hex, NULL, NULL);
    SetCursor(old);
    if (r != 1) {
        Warn(dlg, std::wstring(L"Could not read ") + file, 0);
        return;
    }
    SetDlgItemTextW(dlg, IDC_B_SHA, hex.c_str());
    SetDlgItemTextW(dlg, IDC_B_SIZE, I64ToWStr(GetFileSize64(file)).c_str());
    if (Trim(GetDlgText(dlg, IDC_B_FILENAME)).empty())
        SetDlgItemTextW(dlg, IDC_B_FILENAME, PathFileName(file).c_str());
}

// Without a direct download address there is no file, so the file-related fields are disabled.
static void UpdatePageState(HWND dlg)
{
    bool page = SplitLines(GetDlgText(dlg, IDC_B_URLS)).empty();
    static const int ids[] = { IDC_B_FILENAME, IDC_B_FROMURL, IDC_B_SIZE, IDC_B_SHA, IDC_B_HASHFILE, IDC_B_SILENT };
    for (size_t i = 0; i < sizeof ids / sizeof ids[0]; ++i) EnableWindow(GetDlgItem(dlg, ids[i]), !page);
}

static std::wstring NormalizeWebAddress(const std::wstring& in)
{
    std::wstring w = Trim(in);
    if (!w.empty() && w.find(L"://") == std::wstring::npos) w = L"https://" + w;
    return w;
}

static bool CollectBuild(HWND dlg, Build& b)
{
    std::vector<std::wstring> urls = SplitLines(GetDlgText(dlg, IDC_B_URLS));
    std::wstring pageUrl = NormalizeWebAddress(GetDlgText(dlg, IDC_B_PAGEURL));
    if (urls.empty() && pageUrl.empty()) {
        Warn(dlg, L"Enter a direct download address, a download page, or both.\n\n"
                  L"Direct download: the file itself, e.g. https://example.com/setup.exe\n"
                  L"Download page: a web page that is opened in your browser.", IDC_B_URLS);
        return false;
    }
    if (!pageUrl.empty() && !IsWebUrl(pageUrl)) {
        Warn(dlg, L"The download page must be a web address starting with http:// or https://", IDC_B_PAGEURL);
        return false;
    }
    bool page = urls.empty();
    for (size_t i = 0; i < urls.size(); ++i) {
        if (StartsWithI(urls[i], L"http://") || StartsWithI(urls[i], L"https://")) continue;
        if (urls[i].find(L"://") != std::wstring::npos) {
            Warn(dlg, L"Only http:// and https:// addresses are supported:\n" + urls[i], IDC_B_URLS);
            return false;
        }
        urls[i] = L"https://" + urls[i];
    }
    std::wstring sha = page ? std::wstring() : NormalizeHash(GetDlgText(dlg, IDC_B_SHA));
    if (!sha.empty() && !IsValidSha256(sha)) {
        Warn(dlg, L"A SHA-256 hash is 64 characters long (0-9 and a-f).\nLeave it empty and it is filled in after the first download.", IDC_B_SHA);
        return false;
    }
    std::wstring fn = Trim(GetDlgText(dlg, IDC_B_FILENAME));
    if (fn.empty() && !page) fn = FileNameFromUrl(urls[0]);
    std::wstring size = Trim(GetDlgText(dlg, IDC_B_SIZE));

    b.urls = urls;
    b.pageUrl = pageUrl;
    b.fileName = page ? std::wstring() : SanitizeFileName(fn);
    b.version = Trim(GetDlgText(dlg, IDC_B_VERSION));
    b.label = Trim(GetDlgText(dlg, IDC_B_LABEL));
    b.sha256 = sha;
    b.size = page || size.empty() ? 0 : _wtoi64(size.c_str());
    if (b.size < 0) b.size = 0;
    b.silentArgs = page ? std::wstring() : Trim(GetDlgText(dlg, IDC_B_SILENT));
    b.os.clear();
    for (int i = 0; i < kOsCount; ++i)
        if (IsDlgButtonChecked(dlg, kOsChecks[i]) == BST_CHECKED) b.os.push_back(kOsIds[i]);
    if ((int)b.os.size() == kOsCount) b.os.clear();  // all ticked = all
    b.arch.clear();
    bool x86 = IsDlgButtonChecked(dlg, IDC_B_X86) == BST_CHECKED;
    bool x64 = IsDlgButtonChecked(dlg, IDC_B_X64) == BST_CHECKED;
    if (x86 != x64) b.arch.push_back(x86 ? L"x86" : L"x64");
    return true;
}

static INT_PTR CALLBACK BuildProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
    BuildData* d = (BuildData*)GetWindowLongPtrW(dlg, DWLP_USER);
    switch (msg) {
    case WM_INITDIALOG: {
        d = (BuildData*)lp;
        SetWindowLongPtrW(dlg, DWLP_USER, lp);
        const Build& b = d->b;
        SetDlgItemTextW(dlg, IDC_B_URLS, JoinStrings(b.urls, L"\r\n").c_str());
        SetDlgItemTextW(dlg, IDC_B_FILENAME, b.fileName.c_str());
        SetDlgItemTextW(dlg, IDC_B_VERSION, b.version.c_str());
        SetDlgItemTextW(dlg, IDC_B_LABEL, b.label.c_str());
        for (int i = 0; i < kOsCount; ++i) {
            bool on = false;
            for (size_t j = 0; j < b.os.size(); ++j)
                if (b.os[j] == kOsIds[i]) on = true;
            CheckDlgButton(dlg, kOsChecks[i], on ? BST_CHECKED : BST_UNCHECKED);
        }
        bool x86 = false, x64 = false;
        for (size_t j = 0; j < b.arch.size(); ++j) {
            if (b.arch[j] == L"x86") x86 = true;
            if (b.arch[j] == L"x64") x64 = true;
        }
        CheckDlgButton(dlg, IDC_B_X86, x86 ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dlg, IDC_B_X64, x64 ? BST_CHECKED : BST_UNCHECKED);
        if (b.size > 0) SetDlgItemTextW(dlg, IDC_B_SIZE, I64ToWStr(b.size).c_str());
        SetDlgItemTextW(dlg, IDC_B_SHA, b.sha256.c_str());
        SetDlgItemTextW(dlg, IDC_B_SILENT, b.silentArgs.c_str());
        SetDlgItemTextW(dlg, IDC_B_PAGEURL, b.pageUrl.c_str());
        UpdatePageState(dlg);
        SetFocus(GetDlgItem(dlg, IDC_B_URLS));
        return FALSE;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_B_URLS:
            if (HIWORD(wp) == EN_KILLFOCUS) AutoFileName(dlg);
            if (HIWORD(wp) == EN_CHANGE) UpdatePageState(dlg);
            break;
        case IDC_B_OPENPAGE: {
            std::wstring p = NormalizeWebAddress(GetDlgText(dlg, IDC_B_PAGEURL));
            if (p.empty()) Warn(dlg, L"Enter the download page address first.", IDC_B_PAGEURL);
            else OpenWebUrl(dlg, p);
            return TRUE;
        }
        case IDC_B_FROMURL: {
            std::vector<std::wstring> urls = SplitLines(GetDlgText(dlg, IDC_B_URLS));
            if (urls.empty()) Warn(dlg, L"Enter the download address first.", IDC_B_URLS);
            else SetDlgItemTextW(dlg, IDC_B_FILENAME, FileNameFromUrl(urls[0]).c_str());
            return TRUE;
        }
        case IDC_B_HASHFILE:
            HashLocalFile(dlg);
            return TRUE;
        case IDOK:
            if (CollectBuild(dlg, d->b)) EndDialog(dlg, IDOK);
            return TRUE;
        case IDCANCEL:
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

bool EditBuildDialog(HWND parent, Build& build)
{
    BuildData d;
    d.b = build;
    if (DialogBoxParamW(Inst(), MAKEINTRESOURCEW(IDD_BUILD), parent, BuildProc, (LPARAM)&d) != IDOK) return false;
    build = d.b;
    return true;
}

// ------------------------------------------------------------ software (entry)

struct EntryData {
    const Library* lib;
    Entry e;
    bool isNew;
};

static void FillBuildList(HWND dlg, const std::vector<Build>& builds, int sel)
{
    HWND lv = GetDlgItem(dlg, IDC_E_BUILDS);
    ListView_DeleteAllItems(lv);
    for (size_t i = 0; i < builds.size(); ++i) {
        const Build& b = builds[i];
        std::wstring c0 = b.version.empty() ? (b.label.empty() ? std::wstring(L"(no version)") : b.label)
                                            : (b.label.empty() ? b.version : b.version + L" - " + b.label);
        LVITEMW it;
        ZeroMemory(&it, sizeof it);
        it.mask = LVIF_TEXT;
        it.iItem = (int)i;
        it.pszText = (LPWSTR)c0.c_str();
        int row = (int)SendMessageW(lv, LVM_INSERTITEMW, 0, (LPARAM)&it);
        SetListViewText(lv, row, 1, OsListSummary(b.os));
        SetListViewText(lv, row, 2, ArchListSummary(b.arch));
        std::wstring file = b.PageOnly() ? std::wstring(L"(web page only - opens in browser)")
                                         : (b.pageUrl.empty() ? b.fileName : b.fileName + L"  + page");
        SetListViewText(lv, row, 3, file);
    }
    if (sel >= 0 && sel < (int)builds.size()) {
        ListView_SetItemState(lv, sel, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(lv, sel, FALSE);
    }
    EnableWindow(GetDlgItem(dlg, IDC_E_EDITBUILD), !builds.empty());
    EnableWindow(GetDlgItem(dlg, IDC_E_REMOVEBUILD), !builds.empty());
    EnableWindow(GetDlgItem(dlg, IDC_E_UP), builds.size() > 1);
    EnableWindow(GetDlgItem(dlg, IDC_E_DOWN), builds.size() > 1);
}

static int SelectedRow(HWND lv) { return ListView_GetNextItem(lv, -1, LVNI_SELECTED); }

static INT_PTR CALLBACK EntryProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
    EntryData* d = (EntryData*)GetWindowLongPtrW(dlg, DWLP_USER);
    switch (msg) {
    case WM_INITDIALOG: {
        d = (EntryData*)lp;
        SetWindowLongPtrW(dlg, DWLP_USER, lp);
        SetWindowTextW(dlg, d->isNew ? L"Add software" : L"Edit software");
        SetDlgItemTextW(dlg, IDC_E_NAME, d->e.name.c_str());
        HWND combo = GetDlgItem(dlg, IDC_E_CATEGORY);
        for (size_t i = 0; i < d->lib->categories.size(); ++i)
            SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)d->lib->categories[i].c_str());
        SetWindowTextW(combo, d->e.category.c_str());
        SetDlgItemTextW(dlg, IDC_E_WEBSITE, d->e.website.c_str());
        SetDlgItemTextW(dlg, IDC_E_DESC, ToCrLf(d->e.description).c_str());
        SetDlgItemTextW(dlg, IDC_E_NOTES, ToCrLf(d->e.notes).c_str());
        if (d->e.step > 0) SetDlgItemTextW(dlg, IDC_E_STEP, I64ToWStr(d->e.step).c_str());
        HWND lv = GetDlgItem(dlg, IDC_E_BUILDS);
        ListView_SetExtendedListViewStyle(lv, LVS_EX_FULLROWSELECT);
        RECT rc;
        GetClientRect(lv, &rc);
        int w = rc.right - GetSystemMetrics(SM_CXVSCROLL) - 2;
        AddColumn(lv, 0, L"Version", w * 24 / 100);
        AddColumn(lv, 1, L"Windows", w * 26 / 100);
        AddColumn(lv, 2, L"Type", w * 14 / 100);
        AddColumn(lv, 3, L"File name", w * 36 / 100);
        FillBuildList(dlg, d->e.builds, 0);
        SetFocus(GetDlgItem(dlg, IDC_E_NAME));
        return FALSE;
    }
    case WM_NOTIFY: {
        NMHDR* nm = (NMHDR*)lp;
        if (nm->idFrom == IDC_E_BUILDS && (nm->code == NM_DBLCLK || nm->code == NM_RETURN)) {
            SendMessageW(dlg, WM_COMMAND, IDC_E_EDITBUILD, 0);
            return TRUE;
        }
        break;
    }
    case WM_COMMAND: {
        HWND lv = GetDlgItem(dlg, IDC_E_BUILDS);
        std::vector<Build>& builds = d->e.builds;
        switch (LOWORD(wp)) {
        case IDC_E_OPENWEB: {
            std::wstring w = Trim(GetDlgText(dlg, IDC_E_WEBSITE));
            if (w.empty()) Warn(dlg, L"Enter the website address first.", IDC_E_WEBSITE);
            else OpenWebUrl(dlg, w.find(L"://") == std::wstring::npos ? L"https://" + w : w);
            return TRUE;
        }
        case IDC_E_ADDBUILD: {
            Build b;
            if (EditBuildDialog(dlg, b)) {
                builds.push_back(b);
                FillBuildList(dlg, builds, (int)builds.size() - 1);
            }
            return TRUE;
        }
        case IDC_E_EDITBUILD: {
            int sel = SelectedRow(lv);
            if (sel < 0 && builds.size() == 1) sel = 0;
            if (sel >= 0 && sel < (int)builds.size() && EditBuildDialog(dlg, builds[sel])) FillBuildList(dlg, builds, sel);
            return TRUE;
        }
        case IDC_E_REMOVEBUILD: {
            int sel = SelectedRow(lv);
            if (sel >= 0 && sel < (int)builds.size()) {
                builds.erase(builds.begin() + sel);
                FillBuildList(dlg, builds, sel < (int)builds.size() ? sel : (int)builds.size() - 1);
            }
            return TRUE;
        }
        case IDC_E_UP:
        case IDC_E_DOWN: {
            int sel = SelectedRow(lv);
            int other = LOWORD(wp) == IDC_E_UP ? sel - 1 : sel + 1;
            if (sel >= 0 && other >= 0 && other < (int)builds.size()) {
                std::swap(builds[sel], builds[other]);
                FillBuildList(dlg, builds, other);
            }
            return TRUE;
        }
        case IDOK: {
            std::wstring name = Trim(GetDlgText(dlg, IDC_E_NAME));
            if (name.empty()) {
                Warn(dlg, L"Please enter a name for this software.", IDC_E_NAME);
                return TRUE;
            }
            std::wstring website = Trim(GetDlgText(dlg, IDC_E_WEBSITE));
            if (!website.empty() && website.find(L"://") == std::wstring::npos) website = L"https://" + website;
            if (!website.empty() && !IsWebUrl(website)) {
                Warn(dlg, L"The website must be a web address starting with http:// or https://", IDC_E_WEBSITE);
                return TRUE;
            }
            if (builds.empty()) {
                int r = MessageBoxW(dlg,
                                    L"This software has no download address yet, so it cannot be downloaded.\n\n"
                                    L"Click 'Add...' under Downloads to add one.\n\nSave it without a download anyway?",
                                    L"xSpec32", MB_YESNO | MB_ICONQUESTION);
                if (r != IDYES) return TRUE;
            }
            d->e.name = name;
            d->e.website = website;
            d->e.category = Trim(GetDlgText(dlg, IDC_E_CATEGORY));
            d->e.description = Trim(FromCrLf(GetDlgText(dlg, IDC_E_DESC)));
            d->e.notes = Trim(FromCrLf(GetDlgText(dlg, IDC_E_NOTES)));
            std::wstring step = Trim(GetDlgText(dlg, IDC_E_STEP));
            d->e.step = step.empty() ? 0 : _wtoi(step.c_str());
            if (d->e.step < 0) d->e.step = 0;
            EndDialog(dlg, IDOK);
            return TRUE;
        }
        case IDCANCEL:
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
        break;
    }
    }
    return FALSE;
}

bool EditEntryDialog(HWND parent, const Library& lib, Entry& entry, bool isNew)
{
    EntryData d;
    d.lib = &lib;
    d.e = entry;
    d.isNew = isNew;
    if (DialogBoxParamW(Inst(), MAKEINTRESOURCEW(IDD_ENTRY), parent, EntryProc, (LPARAM)&d) != IDOK) return false;
    entry = d.e;
    return true;
}

// ------------------------------------------------------------ version chooser

struct ChooseData {
    const Entry* e;
    const std::vector<int>* suitable;
    std::wstring targetLabel;
    bool offerRemember;
    std::vector<int> chosen;
    bool remember;
    std::vector<bool> ticked;  // per build index, kept while the list is refilled
};

static bool Contains(const std::vector<int>& v, int x)
{
    for (size_t i = 0; i < v.size(); ++i)
        if (v[i] == x) return true;
    return false;
}

static void SaveChooseTicks(HWND dlg, ChooseData* d)
{
    HWND lv = GetDlgItem(dlg, IDC_CH_LIST);
    int n = ListView_GetItemCount(lv);
    for (int row = 0; row < n; ++row) {
        LVITEMW it;
        ZeroMemory(&it, sizeof it);
        it.mask = LVIF_PARAM;
        it.iItem = row;
        SendMessageW(lv, LVM_GETITEMW, 0, (LPARAM)&it);
        if (it.lParam >= 0 && it.lParam < (LPARAM)d->ticked.size()) d->ticked[it.lParam] = ListView_GetCheckState(lv, row) != 0;
    }
}

static void FillChooseList(HWND dlg, ChooseData* d)
{
    HWND lv = GetDlgItem(dlg, IDC_CH_LIST);
    ListView_DeleteAllItems(lv);
    // Every version: the ones that suit this PC first (best first), then the rest.
    std::vector<int> order = *d->suitable;
    for (size_t i = 0; i < d->e->builds.size(); ++i)
        if (!Contains(order, (int)i)) order.push_back((int)i);
    for (size_t k = 0; k < order.size(); ++k) {
        int bi = order[k];
        const Build& b = d->e->builds[bi];
        std::wstring ver = b.version.empty() ? (b.label.empty() ? std::wstring(L"(no version)") : b.label) : b.version;
        std::wstring note;
        if (!d->suitable->empty() && bi == (*d->suitable)[0]) note = L"Best for this PC";
        else if (!Contains(*d->suitable, bi)) note = L"Not for this PC";
        if (b.PageOnly()) note += note.empty() ? L"Opens a web page" : L", opens a web page";
        else if (b.size > 0) note += (note.empty() ? L"" : L", ") + FormatSize(b.size);
        LVITEMW it;
        ZeroMemory(&it, sizeof it);
        it.mask = LVIF_TEXT | LVIF_PARAM;
        it.iItem = (int)k;
        it.pszText = (LPWSTR)ver.c_str();
        it.lParam = bi;
        int row = (int)SendMessageW(lv, LVM_INSERTITEMW, 0, (LPARAM)&it);
        SetListViewText(lv, row, 1, OsListSummary(b.os));
        SetListViewText(lv, row, 2, ArchListSummary(b.arch));
        SetListViewText(lv, row, 3, note);
        ListView_SetCheckState(lv, row, d->ticked[bi] ? TRUE : FALSE);
    }
}

static INT_PTR CALLBACK ChooseProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
    ChooseData* d = (ChooseData*)GetWindowLongPtrW(dlg, DWLP_USER);
    switch (msg) {
    case WM_INITDIALOG: {
        d = (ChooseData*)lp;
        SetWindowLongPtrW(dlg, DWLP_USER, lp);
        std::wstring prompt = Fmt(L"\"%ls\" has %d versions. The best one for %ls is ticked.\n",
                                  d->e->name.c_str(), (int)d->e->builds.size(), d->targetLabel.c_str()) +
                              L"Tick the version(s) you want, then click Download:";
        SetDlgItemTextW(dlg, IDC_CH_PROMPT, prompt.c_str());
        SetWindowTextW(dlg, (L"Choose version - " + d->e->name).c_str());
        HWND lv = GetDlgItem(dlg, IDC_CH_LIST);
        ListView_SetExtendedListViewStyle(lv, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT);
        RECT rc;
        GetClientRect(lv, &rc);
        int w = rc.right - GetSystemMetrics(SM_CXVSCROLL) - 2;
        AddColumn(lv, 0, L"Version", w * 30 / 100);
        AddColumn(lv, 1, L"Windows", w * 24 / 100);
        AddColumn(lv, 2, L"Type", w * 12 / 100);
        AddColumn(lv, 3, L"Note", w * 34 / 100);
        d->ticked.assign(d->e->builds.size(), false);
        if (!d->suitable->empty()) d->ticked[(*d->suitable)[0]] = true;
        if (!d->offerRemember) ShowWindow(GetDlgItem(dlg, IDC_CH_REMEMBER), SW_HIDE);
        FillChooseList(dlg, d);
        ListView_SetItemState(lv, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        SetFocus(lv);
        return FALSE;
    }
    case WM_NOTIFY: {
        NMHDR* nm = (NMHDR*)lp;
        if (nm->idFrom == IDC_CH_LIST && nm->code == NM_DBLCLK) {
            // Double-click = download just this version.
            NMITEMACTIVATE* ia = (NMITEMACTIVATE*)lp;
            if (ia->iItem >= 0) {
                HWND lv = GetDlgItem(dlg, IDC_CH_LIST);
                int n = ListView_GetItemCount(lv);
                for (int row = 0; row < n; ++row) ListView_SetCheckState(lv, row, row == ia->iItem ? TRUE : FALSE);
                SendMessageW(dlg, WM_COMMAND, IDOK, 0);
            }
            return TRUE;
        }
        break;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDOK: {
            SaveChooseTicks(dlg, d);
            d->chosen.clear();
            // Recommended order first, then the rest in library order.
            for (size_t k = 0; k < d->suitable->size(); ++k)
                if (d->ticked[(*d->suitable)[k]]) d->chosen.push_back((*d->suitable)[k]);
            for (size_t i = 0; i < d->ticked.size(); ++i)
                if (d->ticked[i] && !Contains(d->chosen, (int)i)) d->chosen.push_back((int)i);
            if (d->chosen.empty()) {
                Warn(dlg, L"Tick at least one version, or click Skip to leave this program out.", IDC_CH_LIST);
                return TRUE;
            }
            d->remember = IsDlgButtonChecked(dlg, IDC_CH_REMEMBER) == BST_CHECKED;
            EndDialog(dlg, IDOK);
            return TRUE;
        }
        case IDC_CH_SKIP:
            d->remember = IsDlgButtonChecked(dlg, IDC_CH_REMEMBER) == BST_CHECKED;
            EndDialog(dlg, IDC_CH_SKIP);
            return TRUE;
        case IDCANCEL:
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

ChooseResult ChooseVersionsDialog(HWND parent, const Entry& e, const std::vector<int>& suitable,
                                  const std::wstring& targetLabel, bool offerRemember,
                                  std::vector<int>& chosen, bool& rememberRest)
{
    ChooseData d;
    d.e = &e;
    d.suitable = &suitable;
    d.targetLabel = targetLabel;
    d.offerRemember = offerRemember;
    d.remember = false;
    INT_PTR r = DialogBoxParamW(Inst(), MAKEINTRESOURCEW(IDD_CHOOSE), parent, ChooseProc, (LPARAM)&d);
    rememberRest = d.remember;
    if (r == IDOK) {
        chosen = d.chosen;
        return CHOOSE_OK;
    }
    return r == IDC_CH_SKIP ? CHOOSE_SKIP : CHOOSE_CANCEL;
}

// ------------------------------------------------------------------ categories

struct CatData {
    Library* lib;
    bool changed;
};

static int CountInCategory(const Library& lib, const std::wstring& cat)
{
    int n = 0;
    for (size_t i = 0; i < lib.entries.size(); ++i)
        if (lstrcmpiW(lib.entries[i].category.c_str(), cat.c_str()) == 0) ++n;
    return n;
}

static void FillCategories(HWND dlg, const Library& lib, int sel)
{
    HWND lb = GetDlgItem(dlg, IDC_C_LIST);
    SendMessageW(lb, LB_RESETCONTENT, 0, 0);
    for (size_t i = 0; i < lib.categories.size(); ++i) {
        std::wstring t = lib.categories[i] + Fmt(L"   (%d)", CountInCategory(lib, lib.categories[i]));
        SendMessageW(lb, LB_ADDSTRING, 0, (LPARAM)t.c_str());
    }
    if (sel >= (int)lib.categories.size()) sel = (int)lib.categories.size() - 1;
    if (sel >= 0) SendMessageW(lb, LB_SETCURSEL, sel, 0);
}

static INT_PTR CALLBACK CategoriesProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
    CatData* d = (CatData*)GetWindowLongPtrW(dlg, DWLP_USER);
    switch (msg) {
    case WM_INITDIALOG:
        d = (CatData*)lp;
        SetWindowLongPtrW(dlg, DWLP_USER, lp);
        FillCategories(dlg, *d->lib, 0);
        return TRUE;
    case WM_COMMAND: {
        Library& lib = *d->lib;
        int sel = (int)SendDlgItemMessageW(dlg, IDC_C_LIST, LB_GETCURSEL, 0, 0);
        switch (LOWORD(wp)) {
        case IDC_C_ADD: {
            std::wstring name;
            if (!InputDialog(dlg, L"Add category", L"Name of the new category:", name) || name.empty()) return TRUE;
            if (lib.FindCategory(name) >= 0) {
                Warn(dlg, L"That category already exists.", 0);
                return TRUE;
            }
            lib.categories.push_back(name);
            d->changed = true;
            FillCategories(dlg, lib, (int)lib.categories.size() - 1);
            return TRUE;
        }
        case IDC_C_RENAME: {
            if (sel < 0) return TRUE;
            std::wstring old = lib.categories[sel], name = old;
            if (!InputDialog(dlg, L"Rename category", L"New name:", name) || name.empty() || name == old) return TRUE;
            int existing = lib.FindCategory(name);
            if (existing >= 0 && existing != sel) {
                Warn(dlg, L"A category with that name already exists.", 0);
                return TRUE;
            }
            for (size_t i = 0; i < lib.entries.size(); ++i)
                if (lstrcmpiW(lib.entries[i].category.c_str(), old.c_str()) == 0) lib.entries[i].category = name;
            lib.categories[sel] = name;
            d->changed = true;
            FillCategories(dlg, lib, sel);
            return TRUE;
        }
        case IDC_C_DELETE: {
            if (sel < 0) return TRUE;
            std::wstring cat = lib.categories[sel];
            int n = CountInCategory(lib, cat);
            if (n > 0) {
                if (lstrcmpiW(cat.c_str(), L"Uncategorized") == 0) {
                    Warn(dlg, L"This category still contains software. Move or remove that software first.", 0);
                    return TRUE;
                }
                std::wstring q = Fmt(L"%d program(s) are in \"%ls\".\n\nMove them to \"Uncategorized\" and delete the category?",
                                     n, cat.c_str());
                if (MessageBoxW(dlg, q.c_str(), L"Delete category", MB_YESNO | MB_ICONQUESTION) != IDYES) return TRUE;
                for (size_t i = 0; i < lib.entries.size(); ++i)
                    if (lstrcmpiW(lib.entries[i].category.c_str(), cat.c_str()) == 0) lib.entries[i].category = L"Uncategorized";
                lib.categories.erase(lib.categories.begin() + sel);
                lib.EnsureCategory(L"Uncategorized");
            } else {
                lib.categories.erase(lib.categories.begin() + sel);
            }
            d->changed = true;
            FillCategories(dlg, lib, sel);
            return TRUE;
        }
        case IDC_C_UP:
        case IDC_C_DOWN: {
            int other = LOWORD(wp) == IDC_C_UP ? sel - 1 : sel + 1;
            if (sel >= 0 && other >= 0 && other < (int)lib.categories.size()) {
                std::swap(lib.categories[sel], lib.categories[other]);
                d->changed = true;
                FillCategories(dlg, lib, other);
            }
            return TRUE;
        }
        case IDC_C_LIST:
            if (HIWORD(wp) == LBN_DBLCLK) SendMessageW(dlg, WM_COMMAND, IDC_C_RENAME, 0);
            return TRUE;
        case IDOK:
        case IDCANCEL:
            EndDialog(dlg, IDOK);
            return TRUE;
        }
        break;
    }
    }
    return FALSE;
}

bool CategoriesDialog(HWND parent, Library& lib)
{
    CatData d = { &lib, false };
    DialogBoxParamW(Inst(), MAKEINTRESOURCEW(IDD_CATEGORIES), parent, CategoriesProc, (LPARAM)&d);
    return d.changed;
}

} // namespace sw
