// gui_browse.cpp - "Saved Devices" view: Device List tree, spec viewer, folder/device management.
//
// Tree: "Device List" -> folders -> devices. Each node's lParam holds its kind;
// names come from the node text (a device's folder is its parent's text).

#include <windows.h>
#include <commctrl.h>
#include <algorithm>
#include "gui_browse.h"
#include "gui_common.h"
#include "storage.h"
#include "software.h"
#include "wmi_collect.h"
#include "resource.h"
#include "util.h"
#include <shellapi.h>

namespace {

const wchar_t kClass[] = L"xSpec32_BrowsePanel";

enum { IDC_TREE = 200, IDC_LIST, IDC_NEW_FOLDER, IDC_MOVE, IDC_RENAME, IDC_DELETE, IDC_REFRESH, IDC_SOFTWARE,
       IDC_GL_LABEL, IDC_GL_LIST, IDC_GL_NEW, IDC_GL_OPEN, IDC_GL_DELETE, IDC_GL_FOLDER, IDC_GL_NEW_FOLDER,
       IDC_GL_RENAME, IDC_UPDATE, IDC_INSTALL_LABEL, IDC_INSTALL };
enum { KIND_ROOT = 0, KIND_FOLDER = 1, KIND_DEVICE = 2 };
// A device node's lParam is KIND_DEVICE | (index into g_entries << 8); the entry holds the names,
// so the node text is free to show "(This PC)" or a PC entry's name.
const LPARAM KIND_MASK = 0xFF;
const int ENTRY_SHIFT = 8;
const wchar_t kThisPcSuffix[] = L"  (This PC)";   // shown after this PC's entry / install
enum { NOTE_KIND_FOLDER = 1, NOTE_KIND_NOTE = 2 };   // the notes tree's lParams
enum { IDM_MOVE_FIRST = 1000, IDM_RENAME_ENTRY = 1, IDM_RENAME_INSTALL = 2 };

HWND g_tree, g_list, g_newFolder, g_move, g_rename, g_delete, g_refresh, g_software, g_update;
HWND g_installLabel, g_install;   // "Windows install:" box, shown for a PC saved more than once
// This PC (from the startup scan): its saved device is marked "(This PC)" and selected once.
bool g_haveScan = false, g_thisPcFound = false, g_thisPcSelected = false;
DeviceInfo g_thisPc;
DeviceRef g_thisPcRef;

// One device entry of the tree: a saved device, or several saved devices of the same physical PC
// (same hardware ID: dual-boot Windows installs, dated copies) shown as one entry whose install
// is picked in the "Windows install" box. Everything else acts on the install shown.
struct Entry {
    std::wstring folder;
    std::vector<std::wstring> members;   // device names
    int thisInstall;                     // member that is this PC's Windows install, or -1
    int current;                         // member shown and acted on
    std::wstring title;                  // a group's shown name (its machine name, else the model)
    bool Group() const { return members.size() > 1; }
};
std::vector<Entry> g_entries;
std::vector<std::wstring> g_chosen;   // "<folder>\<device>" picked in the install box (kept across rebuilds)
bool g_renameInstall = false;         // Rename on a group: renaming the install shown, not the entry
int g_panelW = 0, g_panelH = 0;
// The device's notes: a tree of note folders and notes, and a column of buttons.
HWND g_notesLabel, g_notes, g_noteNew, g_noteNewFolder, g_noteOpen, g_noteRename, g_noteDelete, g_noteFolder;
bool g_rebuilding = false;
std::wstring g_pendingFolder, g_pendingDevice;   // selection to restore on WM_APP_REBUILD_TREE
std::wstring g_pendingNoteFolder, g_pendingNote;   // selection to restore on WM_APP_REFILL_NOTES
std::wstring g_notesShownFor;                      // "<folder>\<device>" the notes tree shows

struct Node {
    HTREEITEM item;
    int kind;              // -1 if nothing is selected
    int entry;             // a device's index in g_entries, else -1
    bool group;            // a PC saved more than once (device = the install shown)
    std::wstring folder;
    std::wstring device;
};

std::wstring ItemText(HTREEITEM item)
{
    wchar_t buf[MAX_PATH];
    buf[0] = 0;
    TVITEMW it;
    ZeroMemory(&it, sizeof(it));
    it.mask = TVIF_TEXT;
    it.hItem = item;
    it.pszText = buf;
    it.cchTextMax = MAX_PATH;
    TreeView_GetItem(g_tree, &it);
    return buf;
}

Node NodeFor(HTREEITEM item)
{
    Node n;
    n.item = item;
    n.kind = -1;
    n.entry = -1;
    n.group = false;
    if (!item) return n;

    TVITEMW it;
    ZeroMemory(&it, sizeof(it));
    it.mask = TVIF_PARAM;
    it.hItem = item;
    if (!TreeView_GetItem(g_tree, &it)) return n;
    n.kind = (int)(it.lParam & KIND_MASK);
    if (n.kind == KIND_FOLDER) {
        n.folder = ItemText(item);
    } else if (n.kind == KIND_DEVICE) {
        int e = (int)(it.lParam >> ENTRY_SHIFT);
        if (e < 0 || e >= (int)g_entries.size()) {
            n.kind = -1;
            return n;
        }
        n.entry = e;
        n.group = g_entries[e].Group();
        n.folder = g_entries[e].folder;
        n.device = g_entries[e].members[g_entries[e].current];
    }
    return n;
}

Node Selected()
{
    return NodeFor(TreeView_GetSelection(g_tree));
}

// A device node gets 'entry' (its index in g_entries); 'bold' marks this PC.
HTREEITEM Insert(HTREEITEM parent, const std::wstring& text, int kind, int entry = 0, bool bold = false)
{
    TVINSERTSTRUCTW ins;
    ZeroMemory(&ins, sizeof(ins));
    ins.hParent = parent;
    ins.hInsertAfter = TVI_LAST;
    ins.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_STATE;
    ins.item.pszText = (LPWSTR)text.c_str();
    ins.item.lParam = (LPARAM)kind | ((LPARAM)entry << ENTRY_SHIFT);
    ins.item.state = bold ? TVIS_BOLD : 0;
    ins.item.stateMask = TVIS_BOLD;
    return TreeView_InsertItem(g_tree, &ins);
}

// The text a device entry shows in the tree.
std::wstring EntryText(const Entry& e)
{
    std::wstring t = e.Group() ? e.title : e.members[0];
    return e.thisInstall >= 0 ? t + kThisPcSuffix : t;
}

bool IsChosen(const std::wstring& folder, const std::wstring& device)
{
    std::wstring key = folder + L"\\" + device;
    for (size_t i = 0; i < g_chosen.size(); ++i)
        if (EqualNoCase(g_chosen[i], key)) return true;
    return false;
}

// Remembers the install picked for a group, so it stays picked after a refresh.
void Choose(const Entry& e, int member)
{
    for (size_t m = 0; m < e.members.size(); ++m) {
        std::wstring key = e.folder + L"\\" + e.members[m];
        for (size_t i = g_chosen.size(); i-- > 0;)
            if (EqualNoCase(g_chosen[i], key)) g_chosen.erase(g_chosen.begin() + i);
    }
    g_chosen.push_back(e.folder + L"\\" + e.members[member]);
}

// The device entries of one folder: saved devices of the same PC (same hardware ID) grouped.
// 'selDevice' (if it is in the folder) becomes the install shown of its group.
void BuildEntries(const std::wstring& folder, const std::wstring& selDevice, std::vector<Entry>* out)
{
    std::vector<std::wstring> devices = ListDevices(folder);
    std::vector<DeviceInfo> infos(devices.size());
    std::vector<bool> loaded(devices.size(), false);
    for (size_t d = 0; d < devices.size(); ++d) {
        std::wstring err;
        loaded[d] = LoadDevice(folder, devices[d], &infos[d], &err);
    }

    std::vector<std::vector<size_t> > groups;   // indices into 'devices'
    for (size_t d = 0; d < devices.size(); ++d) {
        size_t g = groups.size();
        if (loaded[d]) {
            for (size_t k = 0; k < groups.size() && g == groups.size(); ++k) {
                size_t first = groups[k][0];
                if (loaded[first] && SameMachine(infos[first], infos[d])) g = k;
            }
        }
        if (g == groups.size()) groups.push_back(std::vector<size_t>());
        groups[g].push_back(d);
    }

    for (size_t k = 0; k < groups.size(); ++k) {
        Entry e;
        e.folder = folder;
        e.thisInstall = -1;
        e.current = -1;
        int latest = 0, sel = -1, chosen = -1;
        std::wstring machineName;
        for (size_t i = 0; i < groups[k].size(); ++i) {
            size_t d = groups[k][i];
            int m = (int)e.members.size();
            e.members.push_back(devices[d]);
            if (g_thisPcFound && EqualNoCase(folder, g_thisPcRef.folder) && EqualNoCase(devices[d], g_thisPcRef.name))
                e.thisInstall = m;
            if (!selDevice.empty() && EqualNoCase(devices[d], selDevice)) sel = m;
            if (IsChosen(folder, devices[d])) chosen = m;
            if (infos[d].scanDate > infos[groups[k][latest]].scanDate) latest = m;
            if (machineName.empty()) machineName = Trim(infos[d].machineName);
        }
        e.current = sel >= 0 ? sel : chosen >= 0 ? chosen : e.thisInstall >= 0 ? e.thisInstall : latest;
        if (e.Group()) {
            e.title = machineName;
            if (e.title.empty()) e.title = DefaultMachineName(infos[groups[k][latest]]);
            if (e.title.empty()) e.title = e.members[0];
        }
        out->push_back(e);
    }
}

bool EntryLess(const Entry& a, const Entry& b)
{
    return lstrcmpiW((a.Group() ? a.title : a.members[0]).c_str(), (b.Group() ? b.title : b.members[0]).c_str()) < 0;
}

// Works out which saved device is this PC (needs the startup scan).
void FindThisPcDevice()
{
    g_thisPcFound = g_haveScan && FindDeviceForPc(g_thisPc, &g_thisPcRef);
}

void UpdateButtons()
{
    Node n = Selected();
    bool device = n.kind == KIND_DEVICE;
    bool customFolder = n.kind == KIND_FOLDER && !IsDefaultFolder(n.folder);
    EnableWindow(g_move, device);
    EnableWindow(g_software, device);
    EnableWindow(g_update, device);
    EnableWindow(g_rename, device || customFolder);
    EnableWindow(g_delete, device || customFolder);
}

// ---- Notes: the selected device's .txt notes, sorted into note folders ---------------

struct NoteSel {
    int kind;                 // 0 if nothing is selected, else NOTE_KIND_*
    std::wstring noteFolder;  // the note folder (or the folder the note is in; "" = none)
    std::wstring title;       // the note's title ("" for a folder)
    std::wstring Note() const { return noteFolder.empty() ? title : noteFolder + L"\\" + title; }
};

std::wstring NoteItemText(HTREEITEM item)
{
    wchar_t buf[MAX_PATH];
    buf[0] = 0;
    TVITEMW it;
    ZeroMemory(&it, sizeof(it));
    it.mask = TVIF_TEXT;
    it.hItem = item;
    it.pszText = buf;
    it.cchTextMax = MAX_PATH;
    TreeView_GetItem(g_notes, &it);
    return buf;
}

int NoteItemKind(HTREEITEM item)
{
    TVITEMW it;
    ZeroMemory(&it, sizeof(it));
    it.mask = TVIF_PARAM;
    it.hItem = item;
    return item && TreeView_GetItem(g_notes, &it) ? (int)it.lParam : 0;
}

NoteSel NoteSelFor(HTREEITEM item)
{
    NoteSel s;
    s.kind = NoteItemKind(item);
    if (s.kind == NOTE_KIND_FOLDER) {
        s.noteFolder = NoteItemText(item);
    } else if (s.kind == NOTE_KIND_NOTE) {
        s.title = NoteItemText(item);
        HTREEITEM parent = TreeView_GetParent(g_notes, item);
        if (parent) s.noteFolder = NoteItemText(parent);
    }
    return s;
}

NoteSel SelectedNote()
{
    return NoteSelFor(TreeView_GetSelection(g_notes));
}

HTREEITEM InsertNoteItem(HTREEITEM parent, const std::wstring& text, int kind)
{
    TVINSERTSTRUCTW ins;
    ZeroMemory(&ins, sizeof(ins));
    ins.hParent = parent;
    ins.hInsertAfter = TVI_LAST;
    ins.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_CHILDREN;
    ins.item.pszText = (LPWSTR)text.c_str();
    ins.item.lParam = kind;
    ins.item.cChildren = kind == NOTE_KIND_FOLDER ? 1 : 0;   // a folder shows a +/- box even when empty
    return TreeView_InsertItem(g_notes, &ins);
}

void UpdateNoteButtons()
{
    bool device = Selected().kind == KIND_DEVICE;
    NoteSel s = SelectedNote();
    EnableWindow(g_notes, device);
    EnableWindow(g_noteNew, device);
    EnableWindow(g_noteNewFolder, device);
    EnableWindow(g_noteFolder, device);
    EnableWindow(g_noteOpen, device && s.kind == NOTE_KIND_NOTE);
    EnableWindow(g_noteRename, device && s.kind != 0);
    EnableWindow(g_noteDelete, device && s.kind != 0);
}

// Refills the notes tree for the selected device and selects 'selTitle' in 'selFolder' (or the
// folder itself when 'selTitle' is ""; the first item when both are ""). Folders collapsed by the
// user stay collapsed while the same device is shown.
void FillNotes(const std::wstring& selFolder, const std::wstring& selTitle)
{
    Node n = Selected();
    bool device = n.kind == KIND_DEVICE;
    std::wstring shownFor = device ? n.folder + L"\\" + n.device : std::wstring();

    std::vector<std::wstring> collapsed;
    if (shownFor == g_notesShownFor) {
        for (HTREEITEM it = TreeView_GetRoot(g_notes); it; it = TreeView_GetNextSibling(g_notes, it))
            if (NoteItemKind(it) == NOTE_KIND_FOLDER && !(TreeView_GetItemState(g_notes, it, TVIS_EXPANDED) & TVIS_EXPANDED))
                collapsed.push_back(NoteItemText(it));
    }
    g_notesShownFor = shownFor;

    SendMessageW(g_notes, WM_SETREDRAW, FALSE, 0);
    TreeView_DeleteAllItems(g_notes);
    HTREEITEM select = NULL;
    if (device) {
        std::vector<std::wstring> folders = ListNoteFolders(n.folder, n.device);
        for (size_t f = 0; f < folders.size(); ++f) {
            HTREEITEM fi = InsertNoteItem(TVI_ROOT, folders[f], NOTE_KIND_FOLDER);
            bool thisFolder = EqualNoCase(folders[f], selFolder);
            if (thisFolder && selTitle.empty()) select = fi;
            std::vector<std::wstring> notes = ListNotes(n.folder, n.device, folders[f]);
            for (size_t i = 0; i < notes.size(); ++i) {
                HTREEITEM ni = InsertNoteItem(fi, notes[i], NOTE_KIND_NOTE);
                if (thisFolder && EqualNoCase(notes[i], selTitle)) select = ni;
            }
            bool keepCollapsed = false;
            for (size_t c = 0; c < collapsed.size(); ++c)
                if (EqualNoCase(collapsed[c], folders[f])) keepCollapsed = true;
            if (!keepCollapsed || (thisFolder && !selTitle.empty())) TreeView_Expand(g_notes, fi, TVE_EXPAND);
        }
        std::vector<std::wstring> notes = ListNotes(n.folder, n.device, L"");
        for (size_t i = 0; i < notes.size(); ++i) {
            HTREEITEM ni = InsertNoteItem(TVI_ROOT, notes[i], NOTE_KIND_NOTE);
            if (selFolder.empty() && EqualNoCase(notes[i], selTitle)) select = ni;
        }
        if (!select) select = TreeView_GetRoot(g_notes);
        if (select) {
            TreeView_SelectItem(g_notes, select);
            TreeView_EnsureVisible(g_notes, select);
        }
        size_t count = CountNotes(n.folder, n.device);
        SetWindowTextW(g_notesLabel, (L"Notes for " + n.device + L" (" + UIntToStr(count) + L"):").c_str());
    } else {
        SetWindowTextW(g_notesLabel, L"Notes: select a device to see or write its notes.");
    }
    SendMessageW(g_notes, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_notes, NULL, TRUE);
    UpdateNoteButtons();
}

// The notes tree can't be refilled inside one of its own notifications, so post it.
void PostRefillNotes(HWND panel, const std::wstring& selFolder, const std::wstring& selTitle)
{
    g_pendingNoteFolder = selFolder;
    g_pendingNote = selTitle;
    PostMessageW(panel, WM_APP_REFILL_NOTES, 0, 0);
}

struct NoteEdit {
    std::wstring folder, device;
    std::wstring note;         // "" for a new note; the saved name afterwards ("<note folder>\<title>" or "<title>")
    std::wstring noteFolder;   // a new note's note folder ("" = none)
};

void LayoutNoteDialog(HWND dlg)
{
    RECT rc;
    GetClientRect(dlg, &rc);
    RECT u = { 8, 8, 50, 14 };   // margin, margin, button width, button/edit height in dialog units
    MapDialogRect(dlg, &u);
    int m = u.left, bw = u.right, bh = u.bottom, W = rc.right, H = rc.bottom;
    RECT lbl = { 0, 0, 26, 8 };
    MapDialogRect(dlg, &lbl);
    RECT fw = { 0, 0, 110, 120 };   // the Folder box's width and dropped-down height
    MapDialogRect(dlg, &fw);
    int folderX = W - m - fw.right;   // the Folder label + box sit at the right of the title
    MoveWindow(GetDlgItem(dlg, IDC_NOTE_TITLE_LBL), m, m + 2, lbl.right, lbl.bottom, TRUE);
    MoveWindow(GetDlgItem(dlg, IDC_NOTE_TITLE), m + lbl.right, m, folderX - m - lbl.right - m - lbl.right, bh, TRUE);
    MoveWindow(GetDlgItem(dlg, IDC_NOTE_FOLDER_LBL), folderX - lbl.right, m + 2, lbl.right, lbl.bottom, TRUE);
    MoveWindow(GetDlgItem(dlg, IDC_NOTE_FOLDER), folderX, m, fw.right, fw.bottom, TRUE);
    int textTop = m + bh + m / 2, btnTop = H - m - bh;
    MoveWindow(GetDlgItem(dlg, IDC_NOTE_TEXT), m, textTop, W - 2 * m, btnTop - m / 2 - textTop, TRUE);
    MoveWindow(GetDlgItem(dlg, IDCANCEL), W - m - bw, btnTop, bw, bh, TRUE);
    MoveWindow(GetDlgItem(dlg, IDOK), W - m - 2 * bw - m / 2, btnTop, bw, bh, TRUE);
    InvalidateRect(dlg, NULL, TRUE);
}

INT_PTR CALLBACK NoteDlgProc(HWND dlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    NoteEdit* ge = (NoteEdit*)GetWindowLongPtrW(dlg, DWLP_USER);
    switch (msg) {
    case WM_INITDIALOG: {
        ge = (NoteEdit*)lParam;
        SetWindowLongPtrW(dlg, DWLP_USER, (LONG_PTR)ge);
        SetWindowTextW(dlg, (L"Note - " + ge->device).c_str());
        HWND text = GetDlgItem(dlg, IDC_NOTE_TEXT);
        SendMessageW(text, EM_SETLIMITTEXT, 0, 0);   // no 32K limit
        SendDlgItemMessageW(dlg, IDC_NOTE_TITLE, EM_LIMITTEXT, 80, 0);

        // Folder box: "(No folder)" + the device's note folders; the note's own folder selected.
        HWND fbox = GetDlgItem(dlg, IDC_NOTE_FOLDER);
        std::wstring inFolder = ge->note.empty() ? ge->noteFolder : NoteFolderOf(ge->note);
        SendMessageW(fbox, CB_ADDSTRING, 0, (LPARAM)L"(No folder)");
        std::vector<std::wstring> folders = ListNoteFolders(ge->folder, ge->device);
        int fsel = 0;
        for (size_t i = 0; i < folders.size(); ++i) {
            SendMessageW(fbox, CB_ADDSTRING, 0, (LPARAM)folders[i].c_str());
            if (EqualNoCase(folders[i], inFolder)) fsel = (int)i + 1;
        }
        SendMessageW(fbox, CB_SETCURSEL, fsel, 0);
        SetWindowLongPtrW(fbox, GWLP_USERDATA, fsel);   // to tell on Cancel whether it was changed

        if (!ge->note.empty()) {
            std::wstring body, err;
            if (!ReadNote(ge->folder, ge->device, ge->note, &body, &err)) {
                Gui_Message(dlg, L"The note couldn't be read.\n\n" + err, MB_ICONERROR);
                EndDialog(dlg, IDCANCEL);
                return TRUE;
            }
            // The edit control needs CRLF line breaks.
            std::wstring crlf;
            for (size_t i = 0; i < body.size(); ++i) {
                if (body[i] == L'\r') continue;
                if (body[i] == L'\n') crlf += L'\r';
                crlf += body[i];
            }
            SetDlgItemTextW(dlg, IDC_NOTE_TITLE, NoteTitleOf(ge->note).c_str());
            SetWindowTextW(text, crlf.c_str());
        }
        SendDlgItemMessageW(dlg, IDC_NOTE_TITLE, EM_SETMODIFY, FALSE, 0);
        SendMessageW(text, EM_SETMODIFY, FALSE, 0);
        LayoutNoteDialog(dlg);
        SetFocus(ge->note.empty() ? GetDlgItem(dlg, IDC_NOTE_TITLE) : text);
        return FALSE;   // focus set above
    }
    case WM_SIZE:
        LayoutNoteDialog(dlg);
        return TRUE;
    case WM_GETMINMAXINFO: {
        MINMAXINFO* mmi = (MINMAXINFO*)lParam;
        mmi->ptMinTrackSize.x = 360;
        mmi->ptMinTrackSize.y = 240;
        return TRUE;
    }
    case WM_COMMAND:
        if (LOWORD(wParam) == IDOK) {
            std::wstring typed = Trim(Gui_GetText(GetDlgItem(dlg, IDC_NOTE_TITLE)));
            if (typed.empty()) {
                Gui_Message(dlg, L"Give the note a title first (it becomes its file name).", MB_ICONINFORMATION);
                SetFocus(GetDlgItem(dlg, IDC_NOTE_TITLE));
                return TRUE;
            }
            std::wstring title = SanitizeFileName(typed), err;
            std::wstring noteFolder;
            int fsel = (int)SendDlgItemMessageW(dlg, IDC_NOTE_FOLDER, CB_GETCURSEL, 0, 0);
            if (fsel > 0) {
                int len = (int)SendDlgItemMessageW(dlg, IDC_NOTE_FOLDER, CB_GETLBTEXTLEN, fsel, 0);
                if (len > 0) {
                    noteFolder.assign(len + 1, L'\0');
                    SendDlgItemMessageW(dlg, IDC_NOTE_FOLDER, CB_GETLBTEXT, fsel, (LPARAM)&noteFolder[0]);
                    noteFolder.resize(len);
                }
            }
            std::wstring note = noteFolder.empty() ? title : noteFolder + L"\\" + title;
            if (ge->note.empty()) {   // a new note must not replace an existing one
                std::vector<std::wstring> existing = ListNotes(ge->folder, ge->device, noteFolder);
                for (size_t i = 0; i < existing.size(); ++i)
                    if (EqualNoCase(existing[i], title)) {
                        Gui_Message(dlg,
                                    L"There is already a note called \"" + existing[i] + L"\"" +
                                        (noteFolder.empty() ? std::wstring() : L" in \"" + noteFolder + L"\"") + L".",
                                    MB_ICONINFORMATION);
                        return TRUE;
                    }
            }
            if (!WriteNote(ge->folder, ge->device, note, ge->note, Gui_GetText(GetDlgItem(dlg, IDC_NOTE_TEXT)), &err)) {
                Gui_Message(dlg,
                            L"The note couldn't be saved.\n\n" + err +
                                L"\n\nIf the program is running from a read-only or write-protected drive, copy it to "
                                L"a writable location and try again.",
                            MB_ICONERROR);
                return TRUE;
            }
            ge->note = note;
            EndDialog(dlg, IDOK);
            return TRUE;
        }
        if (LOWORD(wParam) == IDCANCEL) {
            HWND fbox = GetDlgItem(dlg, IDC_NOTE_FOLDER);
            bool changed = SendDlgItemMessageW(dlg, IDC_NOTE_TEXT, EM_GETMODIFY, 0, 0) ||
                           SendDlgItemMessageW(dlg, IDC_NOTE_TITLE, EM_GETMODIFY, 0, 0) ||
                           SendMessageW(fbox, CB_GETCURSEL, 0, 0) != GetWindowLongPtrW(fbox, GWLP_USERDATA);
            if (changed && Gui_Message(dlg, L"Close without saving your changes?", MB_YESNO | MB_ICONQUESTION) != IDYES)
                return TRUE;
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

// Opens the editor for a note ("" = a new one, put in the selected note folder) of the selected device.
void EditNote(HWND panel, const std::wstring& note)
{
    Node n = Selected();
    if (n.kind != KIND_DEVICE) return;
    NoteEdit ge;
    ge.folder = n.folder;
    ge.device = n.device;
    ge.note = note;
    ge.noteFolder = SelectedNote().noteFolder;
    if (DialogBoxParamW(g_hInst, MAKEINTRESOURCEW(IDD_NOTE), GetAncestor(panel, GA_ROOT), NoteDlgProc, (LPARAM)&ge) ==
        IDOK)
        FillNotes(NoteFolderOf(ge.note), NoteTitleOf(ge.note));
}

void OpenSelectedNote(HWND panel)
{
    NoteSel s = SelectedNote();
    if (s.kind == NOTE_KIND_NOTE) EditNote(panel, s.Note());
}

// Makes "New Folder" (or "New Folder (2)"...) and lets the user type its name.
void NewNoteFolder(HWND panel)
{
    Node n = Selected();
    if (n.kind != KIND_DEVICE) return;
    std::vector<std::wstring> existing = ListNoteFolders(n.folder, n.device);
    std::wstring name = L"New Folder";
    for (unsigned i = 2;; ++i) {
        bool taken = false;
        for (size_t k = 0; k < existing.size(); ++k)
            if (EqualNoCase(existing[k], name)) taken = true;
        if (!taken) break;
        name = L"New Folder (" + UIntToStr(i) + L")";
    }
    std::wstring err;
    if (!CreateNoteFolder(n.folder, n.device, name, &err)) {
        Gui_Message(panel, L"The folder couldn't be created.\n\n" + err, MB_ICONERROR);
        return;
    }
    FillNotes(name, L"");
    HTREEITEM item = TreeView_GetSelection(g_notes);
    if (item) {
        SetFocus(g_notes);
        TreeView_EditLabel(g_notes, item);
    }
}

void StartNoteRename()
{
    HTREEITEM item = TreeView_GetSelection(g_notes);
    if (Selected().kind != KIND_DEVICE || !NoteItemKind(item)) return;
    SetFocus(g_notes);
    TreeView_EditLabel(g_notes, item);
}

void DeleteSelectedNote(HWND panel)
{
    Node n = Selected();
    NoteSel s = SelectedNote();
    if (n.kind != KIND_DEVICE || !s.kind) return;
    std::wstring err;
    if (s.kind == NOTE_KIND_FOLDER) {
        size_t count = ListNotes(n.folder, n.device, s.noteFolder).size();
        std::wstring msg = L"Delete the folder \"" + s.noteFolder + L"\"";
        if (count) msg += L" and the " + UIntToStr(count) + (count == 1 ? L" note" : L" notes") + L" in it";
        msg += L"?\n\nThis can't be undone.";
        if (Gui_Message(panel, msg, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;
        if (!DeleteNoteFolder(n.folder, n.device, s.noteFolder, &err)) Gui_Message(panel, err, MB_ICONERROR);
        FillNotes(L"", L"");
        return;
    }
    if (Gui_Message(panel, L"Delete the note \"" + s.title + L"\" of " + n.device + L"?\n\nThis can't be undone.",
                    MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
        return;
    if (!DeleteNote(n.folder, n.device, s.Note(), &err)) Gui_Message(panel, err, MB_ICONERROR);
    FillNotes(s.noteFolder, L"");
}

// Renames a note folder or a note after the user typed its new name in the tree.
LRESULT OnEndNoteLabelEdit(HWND panel, NMTVDISPINFOW* di)
{
    if (!di->item.pszText) return FALSE;   // cancelled
    Node n = Selected();
    NoteSel s = NoteSelFor(di->item.hItem);
    std::wstring typed = Trim(di->item.pszText);
    if (n.kind != KIND_DEVICE || !s.kind || typed.empty()) return FALSE;
    std::wstring name = SanitizeFileName(typed), err;

    if (s.kind == NOTE_KIND_FOLDER) {
        if (name == s.noteFolder) return FALSE;
        if (!RenameNoteFolder(n.folder, n.device, s.noteFolder, name, &err)) {
            Gui_Message(panel, L"The folder couldn't be renamed.\n\n" + err, MB_ICONERROR);
            return FALSE;
        }
        PostRefillNotes(panel, name, L"");
        return FALSE;
    }

    if (name == s.title) return FALSE;
    std::wstring newNote = s.noteFolder.empty() ? name : s.noteFolder + L"\\" + name, text;
    if (!ReadNote(n.folder, n.device, s.Note(), &text, &err) ||
        !WriteNote(n.folder, n.device, newNote, s.Note(), text, &err)) {
        Gui_Message(panel, L"The note couldn't be renamed.\n\n" + err, MB_ICONERROR);
        return FALSE;
    }
    PostRefillNotes(panel, s.noteFolder, name);
    return FALSE;   // the posted refill shows the new name
}

// Opens the notes folder (or the selected note folder) in Explorer, created if needed so .txt
// files can be dropped in.
void OpenNotesFolder(HWND panel)
{
    Node n = Selected();
    if (n.kind != KIND_DEVICE) return;
    std::wstring dir = NotesFolder(n.folder, n.device);
    if (!DirExists(dir) && !CreateDirectoryW(dir.c_str(), NULL)) {
        Gui_Message(panel, L"The notes folder couldn't be created:\n" + dir + L"\n\n" + ErrorText(GetLastError()),
                    MB_ICONERROR);
        return;
    }
    std::wstring sub = SelectedNote().noteFolder;
    if (!sub.empty() && DirExists(dir + L"\\" + sub)) dir += L"\\" + sub;
    ShellExecuteW(GetAncestor(panel, GA_ROOT), L"open", dir.c_str(), NULL, NULL, SW_SHOWNORMAL);
}

void Layout(int w, int h);

// The "Windows install" box: shown for a PC saved more than once, listing its installs.
void FillInstallBox(const Node& n)
{
    SendMessageW(g_install, CB_RESETCONTENT, 0, 0);
    bool show = n.kind == KIND_DEVICE && n.group;
    if (show) {
        const Entry& e = g_entries[n.entry];
        for (size_t m = 0; m < e.members.size(); ++m) {
            std::wstring label = e.members[m];
            if ((int)m == e.thisInstall) label += kThisPcSuffix;
            SendMessageW(g_install, CB_ADDSTRING, 0, (LPARAM)label.c_str());
        }
        SendMessageW(g_install, CB_SETCURSEL, e.current, 0);
    }
    // (Not IsWindowVisible: that is false whenever this tab is hidden.)
    bool shown = (GetWindowLongPtrW(g_install, GWL_STYLE) & WS_VISIBLE) != 0;
    ShowWindow(g_installLabel, show ? SW_SHOW : SW_HIDE);
    ShowWindow(g_install, show ? SW_SHOW : SW_HIDE);
    if (show != shown && g_panelW) Layout(g_panelW, g_panelH);   // the specs list moves down / back up
}

void ShowSelection()
{
    Node n = Selected();
    FillInstallBox(n);
    FillNotes(L"", L"");
    if (n.kind == KIND_DEVICE) {
        DeviceInfo d;
        std::wstring err;
        if (LoadDevice(n.folder, n.device, &d, &err)) SpecList_Fill(g_list, d, true);
        else SpecList_Message(g_list, L"Couldn't read this device file: " + err);
    } else if (n.kind == KIND_FOLDER) {
        size_t count = ListDevices(n.folder).size();
        SpecList_Message(g_list, UIntToStr(count) + (count == 1 ? L" device" : L" devices") +
                                 L" in this folder. Select a device to see its specs.");
    } else {
        SpecList_Message(g_list, L"Select a device to see its specs.");
    }
    UpdateButtons();
}

void Rebuild(const std::wstring& selFolder, const std::wstring& selDevice)
{
    g_rebuilding = true;
    SendMessageW(g_tree, WM_SETREDRAW, FALSE, 0);
    TreeView_DeleteAllItems(g_tree);

    g_entries.clear();

    FindThisPcDevice();   // devices may have been saved, moved or updated since
    HTREEITEM root = Insert(TVI_ROOT, L"Device List", KIND_ROOT);
    HTREEITEM select = root;
    std::vector<std::wstring> folders = ListFolders();
    for (size_t f = 0; f < folders.size(); ++f) {
        HTREEITEM fi = Insert(root, folders[f], KIND_FOLDER);
        bool thisFolder = EqualNoCase(folders[f], selFolder);
        if (thisFolder && selDevice.empty()) select = fi;
        std::vector<Entry> entries;
        BuildEntries(folders[f], thisFolder ? selDevice : std::wstring(), &entries);
        std::sort(entries.begin(), entries.end(), EntryLess);
        for (size_t i = 0; i < entries.size(); ++i) {
            int index = (int)g_entries.size();
            g_entries.push_back(entries[i]);
            const Entry& e = g_entries[index];
            HTREEITEM di = Insert(fi, EntryText(e), KIND_DEVICE, index, e.thisInstall >= 0);
            if (thisFolder && !selDevice.empty())
                for (size_t m = 0; m < e.members.size(); ++m)
                    if (EqualNoCase(e.members[m], selDevice)) select = di;
        }
        TreeView_Expand(g_tree, fi, TVE_EXPAND);
    }
    TreeView_Expand(g_tree, root, TVE_EXPAND);

    TreeView_SelectItem(g_tree, select);
    TreeView_EnsureVisible(g_tree, select);
    SendMessageW(g_tree, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_tree, NULL, TRUE);
    g_rebuilding = false;
    ShowSelection();
}

// Rebuilding the tree inside a tree notification isn't safe, so post it.
void PostRebuild(HWND panel, const std::wstring& folder, const std::wstring& device)
{
    g_pendingFolder = folder;
    g_pendingDevice = device;
    PostMessageW(panel, WM_APP_REBUILD_TREE, 0, 0);
}

// F2 / Rename. On a PC saved more than once, F2 renames the entry; the Rename button ('ask')
// asks whether to rename the entry or the install shown.
void StartRename(bool ask)
{
    HTREEITEM item = TreeView_GetSelection(g_tree);
    Node n = NodeFor(item);
    if (!(n.kind == KIND_DEVICE || (n.kind == KIND_FOLDER && !IsDefaultFolder(n.folder)))) return;
    g_renameInstall = false;
    if (n.group && ask) {
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        AppendMenuW(menu, MF_STRING, IDM_RENAME_ENTRY, L"Rename this PC's entry...");
        std::wstring label;
        for (size_t c = 0; c < n.device.size(); ++c) {
            if (n.device[c] == L'&') label += L'&';   // don't turn '&' into a mnemonic
            label += n.device[c];
        }
        AppendMenuW(menu, MF_STRING, IDM_RENAME_INSTALL, (L"Rename the install \"" + label + L"\"...").c_str());
        RECT r;
        GetWindowRect(g_rename, &r);
        int cmd = (int)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_LEFTBUTTON,
                                      r.left, r.bottom, 0, GetParent(g_tree), NULL);
        DestroyMenu(menu);
        if (cmd != IDM_RENAME_ENTRY && cmd != IDM_RENAME_INSTALL) return;
        g_renameInstall = cmd == IDM_RENAME_INSTALL;
    }
    SetFocus(g_tree);
    TreeView_EditLabel(g_tree, item);
}

void NewFolder(HWND panel)
{
    std::wstring err;
    if (!EnsureDeviceList(&err)) {
        Gui_Message(panel, L"The folder couldn't be created.\n\n" + err, MB_ICONERROR);
        return;
    }
    std::wstring name = L"New Folder";
    for (unsigned i = 2; DirExists(FolderPath(name)); ++i) name = L"New Folder (" + UIntToStr(i) + L")";
    if (!CreateFolder(name, &err)) {
        Gui_Message(panel, L"The folder couldn't be created.\n\n" + err, MB_ICONERROR);
        return;
    }
    Rebuild(name, L"");
    StartRename(false);
}

void MoveSelected(HWND panel)
{
    Node n = Selected();
    if (n.kind != KIND_DEVICE) return;

    std::vector<std::wstring> folders = ListFolders();
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    for (size_t i = 0; i < folders.size(); ++i) {
        std::wstring label;
        for (size_t c = 0; c < folders[i].size(); ++c) {
            if (folders[i][c] == L'&') label += L'&';   // don't turn '&' into a mnemonic
            label += folders[i][c];
        }
        UINT flags = MF_STRING | (EqualNoCase(folders[i], n.folder) ? MF_GRAYED : 0);
        AppendMenuW(menu, flags, IDM_MOVE_FIRST + i, label.c_str());
    }
    RECT r;
    GetWindowRect(g_move, &r);
    int cmd = (int)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_LEFTBUTTON,
                                  r.left, r.bottom, 0, panel, NULL);
    DestroyMenu(menu);
    if (cmd < IDM_MOVE_FIRST || cmd >= IDM_MOVE_FIRST + (int)folders.size()) return;

    std::wstring dest = folders[cmd - IDM_MOVE_FIRST];
    std::wstring err;
    if (!EnsureFolder(dest, &err) || !MoveDevice(n.folder, n.device, dest, n.device, &err)) {
        Gui_Message(panel, L"The device couldn't be moved.\n\n" + err, MB_ICONERROR);
        Rebuild(n.folder, n.device);
        return;
    }
    SoftwarePanel_DeviceMoved(n.folder, n.device, dest, n.device);
    Rebuild(dest, n.device);
}

void DeleteSelected(HWND panel)
{
    Node n = Selected();
    std::wstring err;
    if (n.kind == KIND_DEVICE) {
        if (Gui_Message(panel, L"Delete \"" + n.device + L"\" from \"" + n.folder + L"\"?\n\nThis can't be undone.",
                        MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
            return;
        if (!DeleteDevice(n.folder, n.device, &err))
            Gui_Message(panel, L"The device couldn't be deleted.\n\n" + err, MB_ICONERROR);
        SoftwarePanel_DevicesChanged();
        Rebuild(n.folder, L"");
    } else if (n.kind == KIND_FOLDER && !IsDefaultFolder(n.folder)) {
        size_t count = ListDevices(n.folder).size();
        std::wstring msg = L"Delete the folder \"" + n.folder + L"\"";
        if (count) msg += L" and the " + UIntToStr(count) + (count == 1 ? L" device" : L" devices") + L" in it";
        msg += L"?\n\nThis can't be undone.";
        if (Gui_Message(panel, msg, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;
        if (!DeleteFolder(n.folder, &err)) {
            Gui_Message(panel, err, MB_ICONERROR);
            SoftwarePanel_DevicesChanged();
            Rebuild(n.folder, L"");
            return;
        }
        SoftwarePanel_DevicesChanged();
        Rebuild(L"", L"");
    }
}

// Refreshes the selected device's specs from this PC's latest scan (e.g. after a RAM upgrade, or
// to add the battery / hardware ID to a device saved by an older version). Its name, folder,
// nickname, software list and notes are kept.
void UpdateSelectedSpecs(HWND panel)
{
    Node n = Selected();
    if (n.kind != KIND_DEVICE) return;
    if (!g_haveScan) {
        Gui_Message(panel, L"This PC hasn't finished scanning yet. Wait for the scan (Scan This PC tab) and try again.",
                    MB_ICONINFORMATION);
        return;
    }

    DeviceInfo saved;
    std::wstring err;
    if (!LoadDevice(n.folder, n.device, &saved, &err)) {
        Gui_Message(panel, L"This device file couldn't be read, so it can't be updated.\n\n" + err, MB_ICONERROR);
        return;
    }
    std::wstring keep = L"Its name, folder, nickname, software list and notes are kept.";
    int score = PcMatchScore(g_thisPc, saved);
    if (score > 0 && SameInstall(g_thisPc, saved) == 0) {
        // Same PC, but another Windows install (the other system of a dual boot).
        if (Gui_Message(panel,
                        L"\"" + n.device + L"\" is this PC, but a different Windows install (e.g. the other "
                        L"system of a dual-boot PC).\n\nUpdate Specs should be run while booted into that "
                        L"install. Replace its specs with this install's anyway?\n" + keep,
                        MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
            return;
    } else if (score > 0) {
        std::wstring how = score >= 2 ? L"(same hardware ID)" : L"(same computer name)";
        if (Gui_Message(panel,
                        L"Update \"" + n.device + L"\" with this PC's latest scan " + how + L"?\n\n" + keep,
                        MB_YESNO | MB_ICONQUESTION) != IDYES)
            return;
    } else {
        std::wstring msg = L"\"" + n.device + L"\" doesn't look like this PC";
        msg += IsRealHardwareId(saved.systemUuid) || IsRealHardwareId(saved.biosSerial) ||
                       IsRealHardwareId(saved.boardSerial)
                   ? L": its hardware ID is different, so it was saved on another computer."
                   : L" (different computer name, and it was saved without a hardware ID).";
        msg += L"\n\nOnly continue if \"" + n.device + L"\" really is this computer. Its specs will be replaced by "
               L"this PC's.\n" + keep + L"\n\nReplace its specs anyway?";
        if (Gui_Message(panel, msg, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;
    }

    if (!UpdateDeviceSpecs(n.folder, n.device, g_thisPc, &err)) {
        Gui_Message(panel,
                    L"The device couldn't be updated.\n\n" + err +
                        L"\n\nIf the program is running from a read-only or write-protected drive, copy it to a "
                        L"writable location and try again.",
                    MB_ICONERROR);
        return;
    }
    SoftwarePanel_DevicesChanged();
    Rebuild(n.folder, n.device);
}

LRESULT OnEndLabelEdit(HWND panel, NMTVDISPINFOW* di)
{
    bool renameInstall = g_renameInstall;
    g_renameInstall = false;
    Node n = NodeFor(di->item.hItem);
    if (!di->item.pszText) return FALSE;   // cancelled
    std::wstring typed = Trim(di->item.pszText);
    std::wstring err;

    // A PC saved more than once: its entry's name is stored in every install's file
    // ("" = back to the model name). It isn't a file name, so it isn't sanitised.
    if (n.kind == KIND_DEVICE && n.group && !renameInstall) {
        const Entry& e = g_entries[n.entry];
        if (typed == e.title) return FALSE;
        for (size_t m = 0; m < e.members.size(); ++m) {
            if (!SetMachineName(e.folder, e.members[m], typed, &err)) {
                Gui_Message(panel, L"The name couldn't be saved in \"" + e.members[m] + L"\".\n\n" + err, MB_ICONERROR);
                break;
            }
        }
        PostRebuild(panel, n.folder, n.device);
        return FALSE;
    }

    if (typed.empty()) return FALSE;
    std::wstring name = SanitizeFileName(typed);
    if (n.kind == KIND_DEVICE) {
        if (name == n.device) return FALSE;
        if (!MoveDevice(n.folder, n.device, n.folder, name, &err)) {
            Gui_Message(panel, L"The device couldn't be renamed.\n\n" + err, MB_ICONERROR);
            return FALSE;
        }
        SoftwarePanel_DeviceMoved(n.folder, n.device, n.folder, name);
        if (IsChosen(n.folder, n.device)) g_chosen.push_back(n.folder + L"\\" + name);   // stays picked
        PostRebuild(panel, n.folder, name);
    } else if (n.kind == KIND_FOLDER && !IsDefaultFolder(n.folder)) {
        if (name == n.folder) return FALSE;
        if (IsDefaultFolder(name)) {
            Gui_Message(panel, L"\"" + name + L"\" is one of the built-in folders. Choose another name.", MB_ICONERROR);
            return FALSE;
        }
        if (!RenameFolder(n.folder, name, &err)) {
            Gui_Message(panel, L"The folder couldn't be renamed.\n\n" + err, MB_ICONERROR);
            return FALSE;
        }
        SoftwarePanel_FolderRenamed(n.folder, name);
        PostRebuild(panel, name, L"");
    }
    return FALSE;   // the posted rebuild shows the new name
}

LRESULT OnNotify(HWND panel, NMHDR* nh, LPARAM lParam)
{
    if (nh->hwndFrom == g_list && nh->code == NM_CUSTOMDRAW) return SpecList_CustomDraw(lParam);
    if (nh->hwndFrom == g_notes) {
        switch (nh->code) {
        case TVN_SELCHANGEDW:
            UpdateNoteButtons();
            return 0;
        case NM_DBLCLK:
        case NM_RETURN:
            if (SelectedNote().kind == NOTE_KIND_NOTE) {
                OpenSelectedNote(panel);
                return 1;   // don't also expand/collapse
            }
            return 0;
        case TVN_BEGINLABELEDITW: {
            NMTVDISPINFOW* di = (NMTVDISPINFOW*)lParam;
            if (!NoteItemKind(di->item.hItem)) return TRUE;
            HWND edit = TreeView_GetEditControl(g_notes);
            if (edit) SendMessageW(edit, EM_LIMITTEXT, 80, 0);
            return FALSE;
        }
        case TVN_ENDLABELEDITW:
            return OnEndNoteLabelEdit(panel, (NMTVDISPINFOW*)lParam);
        case TVN_KEYDOWN: {
            NMTVKEYDOWN* kd = (NMTVKEYDOWN*)lParam;
            if (kd->wVKey == VK_F2) StartNoteRename();
            else if (kd->wVKey == VK_DELETE) DeleteSelectedNote(panel);
            return 0;
        }
        }
        return 0;
    }
    if (nh->hwndFrom != g_tree) return 0;

    switch (nh->code) {
    case TVN_SELCHANGEDW:
        if (!g_rebuilding) ShowSelection();
        return 0;

    case TVN_BEGINLABELEDITW: {
        NMTVDISPINFOW* di = (NMTVDISPINFOW*)lParam;
        Node n = NodeFor(di->item.hItem);
        bool allowed = n.kind == KIND_DEVICE || (n.kind == KIND_FOLDER && !IsDefaultFolder(n.folder));
        if (!allowed) {
            g_renameInstall = false;
            return TRUE;
        }
        HWND edit = TreeView_GetEditControl(g_tree);
        if (edit) {
            SendMessageW(edit, EM_LIMITTEXT, 80, 0);
            // The bare name, without "(This PC)": a grouped PC's entry name, else the device's.
            if (n.kind == KIND_DEVICE) {
                bool entryName = n.group && !g_renameInstall;
                SetWindowTextW(edit, entryName ? g_entries[n.entry].title.c_str() : n.device.c_str());
                SendMessageW(edit, EM_SETSEL, 0, -1);
            }
        }
        return FALSE;
    }

    case TVN_ENDLABELEDITW:
        return OnEndLabelEdit(panel, (NMTVDISPINFOW*)lParam);

    case TVN_KEYDOWN: {
        NMTVKEYDOWN* kd = (NMTVKEYDOWN*)lParam;
        if (kd->wVKey == VK_F2) StartRename(false);
        else if (kd->wVKey == VK_DELETE) DeleteSelected(panel);
        return 0;
    }
    }
    return 0;
}

void Layout(int w, int h)
{
    g_panelW = w;
    g_panelH = h;
    const int m = 8, bh = 25, treeW = 230;
    int rowY = h - m - bh;
    int contentH = rowY - 8 - m;
    MoveWindow(g_tree, m, m, treeW, contentH, TRUE);

    // Right side: the "Windows install" box (only for a PC saved more than once), the specs,
    // and the device's notes below (list + a column of buttons).
    int rx = m + treeW + 6, rw = w - m - rx;
    int notesH = contentH * 35 / 100;
    if (notesH < 196) notesH = 196;   // room for the six buttons
    int specsTop = m;
    if (GetWindowLongPtrW(g_install, GWL_STYLE) & WS_VISIBLE) {
        MoveWindow(g_installLabel, rx, m + 4, 100, 16, TRUE);
        int cw = rw - 104;
        if (cw > 320) cw = 320;
        MoveWindow(g_install, rx + 104, m, cw, 240, TRUE);
        specsTop = m + 30;
    }
    int specsH = contentH - notesH - 6 - (specsTop - m);
    MoveWindow(g_list, rx, specsTop, rw, specsH, TRUE);
    int gy = specsTop + specsH + 6, gbw = 115;
    MoveWindow(g_notesLabel, rx, gy + 2, rw, 16, TRUE);
    int listY = gy + 20, listH = m + contentH - listY;
    MoveWindow(g_notes, rx, listY, rw - gbw - 6, listH, TRUE);
    int bx = rx + rw - gbw, by = listY;
    MoveWindow(g_noteNew, bx, by, gbw, bh, TRUE);       by += bh + 4;
    MoveWindow(g_noteNewFolder, bx, by, gbw, bh, TRUE); by += bh + 4;
    MoveWindow(g_noteOpen, bx, by, gbw, bh, TRUE);      by += bh + 4;
    MoveWindow(g_noteRename, bx, by, gbw, bh, TRUE);    by += bh + 4;
    MoveWindow(g_noteDelete, bx, by, gbw, bh, TRUE);    by += bh + 4;
    MoveWindow(g_noteFolder, bx, by, gbw, bh, TRUE);

    int x = m;
    MoveWindow(g_newFolder, x, rowY, 95, bh, TRUE); x += 95 + 6;
    MoveWindow(g_move, x, rowY, 95, bh, TRUE);      x += 95 + 6;
    MoveWindow(g_rename, x, rowY, 85, bh, TRUE);    x += 85 + 6;
    MoveWindow(g_delete, x, rowY, 85, bh, TRUE);    x += 85 + 18;
    MoveWindow(g_software, x, rowY, 110, bh, TRUE); x += 110 + 6;
    MoveWindow(g_update, x, rowY, 100, bh, TRUE);
    MoveWindow(g_refresh, w - m - 85, rowY, 85, bh, TRUE);
    SpecList_FitColumns(g_list);
}

LRESULT CALLBACK PanelProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE:
        g_tree = Gui_Create(WC_TREEVIEWW, L"",
                            WS_VISIBLE | WS_TABSTOP | TVS_HASLINES | TVS_LINESATROOT | TVS_HASBUTTONS |
                            TVS_SHOWSELALWAYS | TVS_EDITLABELS,
                            WS_EX_CLIENTEDGE, hwnd, IDC_TREE);
        // Hidden until a PC saved more than once is selected (see FillInstallBox).
        g_installLabel = Gui_Create(L"STATIC", L"&Windows install:", SS_LEFT, 0, hwnd, IDC_INSTALL_LABEL);
        g_install   = Gui_Create(L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, hwnd, IDC_INSTALL);
        g_list      = SpecList_Create(hwnd, IDC_LIST);
        g_newFolder = Gui_Create(L"BUTTON", L"&New Folder", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, hwnd, IDC_NEW_FOLDER);
        g_move      = Gui_Create(L"BUTTON", L"&Move To...", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, hwnd, IDC_MOVE);
        g_rename    = Gui_Create(L"BUTTON", L"Re&name", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, hwnd, IDC_RENAME);
        g_delete    = Gui_Create(L"BUTTON", L"&Delete", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, hwnd, IDC_DELETE);
        g_software  = Gui_Create(L"BUTTON", L"Edit &Software...", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, hwnd, IDC_SOFTWARE);
        g_update    = Gui_Create(L"BUTTON", L"&Update Specs...", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, hwnd, IDC_UPDATE);
        g_refresh   = Gui_Create(L"BUTTON", L"Re&fresh", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, hwnd, IDC_REFRESH);
        g_notesLabel = Gui_Create(L"STATIC", L"", WS_VISIBLE | SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS, 0, hwnd, IDC_GL_LABEL);
        g_notes      = Gui_Create(WC_TREEVIEWW, L"",
                                   WS_VISIBLE | WS_TABSTOP | TVS_HASLINES | TVS_LINESATROOT | TVS_HASBUTTONS |
                                       TVS_SHOWSELALWAYS | TVS_EDITLABELS,
                                   WS_EX_CLIENTEDGE, hwnd, IDC_GL_LIST);
        g_noteNew       = Gui_Create(L"BUTTON", L"New No&te...", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, hwnd, IDC_GL_NEW);
        g_noteNewFolder = Gui_Create(L"BUTTON", L"New Note Folde&r", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, hwnd,
                                     IDC_GL_NEW_FOLDER);
        g_noteOpen      = Gui_Create(L"BUTTON", L"&Open", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, hwnd, IDC_GL_OPEN);
        g_noteRename    = Gui_Create(L"BUTTON", L"Ren&ame", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, hwnd, IDC_GL_RENAME);
        g_noteDelete    = Gui_Create(L"BUTTON", L"De&lete", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, hwnd, IDC_GL_DELETE);
        g_noteFolder    = Gui_Create(L"BUTTON", L"Open in E&xplorer", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, hwnd,
                                     IDC_GL_FOLDER);
        if (!g_tree || !g_list || !g_newFolder || !g_move || !g_rename || !g_delete || !g_refresh || !g_software ||
            !g_update || !g_installLabel || !g_install ||
            !g_notesLabel || !g_notes || !g_noteNew || !g_noteNewFolder || !g_noteOpen || !g_noteRename ||
            !g_noteDelete || !g_noteFolder)
            return -1;
        FillNotes(L"", L"");
        UpdateButtons();
        return 0;

    case WM_SIZE:
        Layout(LOWORD(lParam), HIWORD(lParam));
        return 0;

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_NEW_FOLDER: NewFolder(hwnd); break;
        case IDC_MOVE:       MoveSelected(hwnd); break;
        case IDC_RENAME:     StartRename(true); break;
        case IDC_DELETE:     DeleteSelected(hwnd); break;
        case IDC_INSTALL:
            if (HIWORD(wParam) == CBN_SELCHANGE) {
                Node n = Selected();
                int sel = (int)SendMessageW(g_install, CB_GETCURSEL, 0, 0);
                if (n.entry >= 0 && sel >= 0 && sel < (int)g_entries[n.entry].members.size() &&
                    sel != g_entries[n.entry].current) {
                    g_entries[n.entry].current = sel;
                    Choose(g_entries[n.entry], sel);
                    ShowSelection();
                }
            }
            break;
        case IDC_REFRESH:    BrowsePanel_Refresh(hwnd); break;
        case IDC_UPDATE:     UpdateSelectedSpecs(hwnd); break;
        case IDC_GL_NEW:        EditNote(hwnd, L""); break;
        case IDC_GL_NEW_FOLDER: NewNoteFolder(hwnd); break;
        case IDC_GL_OPEN:       OpenSelectedNote(hwnd); break;
        case IDC_GL_RENAME:     StartNoteRename(); break;
        case IDC_GL_DELETE:     DeleteSelectedNote(hwnd); break;
        case IDC_GL_FOLDER:     OpenNotesFolder(hwnd); break;
        case IDC_SOFTWARE: {
            Node n = Selected();
            if (n.kind != KIND_DEVICE) break;
            DeviceRef* ref = new DeviceRef;
            ref->folder = n.folder;
            ref->name = n.device;
            if (!PostMessageW(GetParent(hwnd), WM_APP_EDIT_SOFTWARE, 0, (LPARAM)ref)) delete ref;
            break;
        }
        }
        return 0;

    case WM_NOTIFY:
        return OnNotify(hwnd, (NMHDR*)lParam, lParam);

    case WM_APP_REBUILD_TREE:
        Rebuild(g_pendingFolder, g_pendingDevice);
        return 0;

    case WM_APP_REFILL_NOTES:
        FillNotes(g_pendingNoteFolder, g_pendingNote);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

bool BrowsePanel_Register()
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

HWND BrowsePanel_Create(HWND parent)
{
    return CreateWindowExW(WS_EX_CONTROLPARENT, kClass, L"", WS_CHILD | WS_CLIPCHILDREN, 0, 0, 0, 0,
                           parent, NULL, g_hInst, NULL);
}

void BrowsePanel_Refresh(HWND)
{
    Node n = Selected();
    Rebuild(n.folder, n.device);
}

HWND BrowsePanel_LabelEdit()
{
    HWND edit = g_tree ? TreeView_GetEditControl(g_tree) : NULL;
    if (!edit && g_notes) edit = TreeView_GetEditControl(g_notes);   // renaming a note or note folder
    return edit;
}

void BrowsePanel_SetScan(HWND panel, const ScanResult& r)
{
    bool first = !g_haveScan;
    g_haveScan = true;
    g_thisPc = r.info;
    Node n = Selected();
    if (first && !g_thisPcSelected && (n.kind == KIND_ROOT || n.kind == -1)) {
        // Select this PC's device once, unless the user already picked something.
        FindThisPcDevice();
        if (g_thisPcFound) {
            g_thisPcSelected = true;
            Rebuild(g_thisPcRef.folder, g_thisPcRef.name);
            return;
        }
    }
    BrowsePanel_Refresh(panel);   // marks "(This PC)", keeping the selection
}
