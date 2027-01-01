// install_queue.cpp - EXPERIMENTAL (phase D2): the Install Queue window.
//
// Flow: Start -> item 1 is launched -> the user goes through its setup -> when the installer
// (and anything it spawned) has exited, the item shows its result and the queue waits for
// the user to click Next -> item 2 ... -> summary (+ "Restart now?" if any item needed it).
//
// Items: installers (.exe/.msi), batch files (.bat/.cmd, run through cmd.exe) and drivers.
// Installers and batch files can be set to run as administrator (on by default for batch
// files). Match INF... checks an .inf or a folder against this PC's devices and adds the
// ticked ones as driver items.
//
// Installers run inside a Job Object so helper processes they spawn are waited for too
// (falls back to the main process when the job can't be used, e.g. an elevated installer
// started from a non-elevated xSpec32). Waiting happens on a worker thread; results come
// back as WM_APP_QUEUE_ITEM_DONE, so the window never freezes. xSpec32 never kills an
// installer: Stop and early Next only stop *waiting* for it.

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <setupapi.h>
#include <process.h>
#include <algorithm>
#include "install_queue.h"
#include "gui_common.h"
#include "json_writer.h"
#include "drivers.h"
#include "driver_install.h"
#include "driver_install_core.h"
#include "storage.h"
#include "resource.h"
#include "util.h"

#ifndef ERROR_ELEVATION_REQUIRED
#define ERROR_ELEVATION_REQUIRED 740
#endif

namespace {

const wchar_t kClass[] = L"xSpec32_InstallQueue";

enum {
    IDC_Q_LIST = 400, IDC_Q_ADD, IDC_Q_ADD_INF, IDC_Q_REMOVE, IDC_Q_UP, IDC_Q_DOWN, IDC_Q_OPTIONS, IDC_Q_LOAD,
    IDC_Q_SAVE, IDC_Q_STATUS, IDC_Q_START, IDC_Q_NEXT, IDC_Q_STOP, IDC_Q_MATCH
};

enum ItemState {
    ST_WAITING, ST_RUNNING, ST_DONE, ST_REBOOT, ST_KEPT, ST_FAILED, ST_SKIPPED, ST_LEFT_RUNNING, ST_NOT_STARTED
};

// Either an installer (.exe/.msi/.bat/.cmd) or a driver: an .inf file or a folder to search,
// for one device identified by its hardware IDs (so a saved pack works on another PC with the
// same hardware).
struct QueueItem {
    bool driver;
    std::wstring path;      // installer, .inf or folder (absolute)
    std::wstring args;      // installers only
    bool runAsAdmin;        // installers only: start elevated
    bool stopOnFail;
    std::wstring device;    // drivers: device name
    std::vector<std::wstring> ids;        // drivers: hardware IDs (find the device on this PC)
    std::vector<std::wstring> compatIds;  // drivers: compatible IDs (fallback when choosing the .inf)
    bool force;             // drivers: install even if not newer
    ItemState state;
    bool haveExit;
    DWORD exitCode;
    std::wstring note;      // why it couldn't start / failed, or which .inf was used

    QueueItem()
        : driver(false), runAsAdmin(false), stopOnFail(false), force(false), state(ST_WAITING), haveExit(false),
          exitCode(0) {}
};

std::vector<QueueItem> g_items;   // survives closing the window
HWND g_wnd, g_list, g_status, g_add, g_addInf, g_match, g_remove, g_up, g_down, g_options, g_load, g_save, g_start,
    g_next, g_stop;

bool g_running = false;      // a queue run is in progress
int g_current = -1;          // item being run / just finished
bool g_finished = false;     // g_current's installer has exited; waiting for Next
unsigned g_runId = 0;        // ignores results from installers we stopped waiting for
std::wstring g_logPath;

// ---- Helpers --------------------------------------------------------------------------

std::wstring FileName(const std::wstring& p)
{
    size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? p : p.substr(s + 1);
}

std::wstring FolderOf(const std::wstring& p)
{
    size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? std::wstring() : p.substr(0, s);
}

bool IsMsi(const std::wstring& p)
{
    return p.size() > 4 && lstrcmpiW(p.c_str() + p.size() - 4, L".msi") == 0;
}

std::wstring CodeText(DWORD code)
{
    if (code < 0x80000000) return UIntToStr(code);
    static const wchar_t kHex[] = L"0123456789ABCDEF";
    std::wstring s = L"0x";
    for (int i = 7; i >= 0; --i) s += kHex[(code >> (i * 4)) & 0xF];
    return s;
}

// Paths inside the xSpec32 folder are stored relative to it, so packs work on any drive letter.
std::wstring ToPackPath(const std::wstring& abs)
{
    std::wstring root = GetAppRoot() + L"\\";
    if (abs.size() > root.size() && StartsWithNoCase(abs, root.c_str())) return abs.substr(root.size());
    return abs;
}

std::wstring FromPackPath(const std::wstring& p)
{
    bool absolute = (p.size() >= 2 && p[1] == L':') || (p.size() >= 2 && p[0] == L'\\' && p[1] == L'\\');
    return absolute ? p : GetAppRoot() + L"\\" + p;
}

// ---- Log: Device List\_logs\<HOST>_install_<date>.txt (best effort) -------------------

void Log(const std::wstring& line)
{
    if (g_logPath.empty()) return;
    HANDLE f = CreateFileW(g_logPath.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    std::string text;
    if (GetFileSize(f, NULL) == 0) text = "\xEF\xBB\xBF";   // UTF-8 BOM for Notepad
    text += WideToUtf8(NowDateTime() + L"  " + line + L"\r\n");
    DWORD written = 0;
    WriteFile(f, text.data(), (DWORD)text.size(), &written, NULL);
    CloseHandle(f);
}

void OpenLog()
{
    wchar_t host[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD n = MAX_COMPUTERNAME_LENGTH + 1;
    std::wstring hostName = GetComputerNameW(host, &n) ? std::wstring(host, n) : std::wstring(L"PC");
    std::wstring dir = DeviceListRoot() + L"\\_logs";
    std::wstring err;
    g_logPath.clear();
    if (EnsureDeviceList(&err) && (DirExists(dir) || CreateDirectoryW(dir.c_str(), NULL)))
        g_logPath = dir + L"\\" + SanitizeFileName(hostName) + L"_install_" + TodayDate() + L".txt";
}

// ---- List view ------------------------------------------------------------------------

std::wstring StateText(const QueueItem& it)
{
    switch (it.state) {
    case ST_WAITING:      return L"Waiting";
    case ST_RUNNING:      return it.driver ? L"Installing the driver..." : L"Running: go through the setup";
    case ST_DONE:         return it.driver ? L"Driver installed (" + it.note + L")" : L"Done";
    case ST_REBOOT:       return it.driver ? L"Driver installed, restart needed (" + it.note + L")" : L"Done, restart needed";
    case ST_KEPT:         return L"Current driver kept (the chosen one isn't newer)";
    case ST_FAILED:
        if (it.driver) return L"Failed: " + it.note;
        if (it.exitCode == 1602) return L"Cancelled";
        if (it.exitCode == 1618) return L"Failed: another install was running";
        return L"Failed";
    case ST_SKIPPED:      return L"Moved on while it was running";
    case ST_LEFT_RUNNING: return L"Queue stopped (installer left running)";
    case ST_NOT_STARTED:  return L"Couldn't start: " + it.note;
    }
    return L"";
}

void SetCell(int row, int col, const std::wstring& text)
{
    ListView_SetItemText(g_list, row, col, (LPWSTR)text.c_str());
}

void FillRow(int i)
{
    const QueueItem& it = g_items[i];
    SetCell(i, 0, UIntToStr(i + 1));
    if (it.driver) {
        bool folder = !(it.path.size() > 4 && lstrcmpiW(it.path.c_str() + it.path.size() - 4, L".inf") == 0);
        SetCell(i, 1, (folder ? L"Driver folder: " + FileName(it.path) + L"\\" : L"Driver: " + FileName(it.path)));
        SetCell(i, 2, L"For: " + it.device + (it.force ? L" (force)" : L""));
    } else {
        SetCell(i, 1, FileName(it.path) + (it.runAsAdmin ? L"  (as administrator)" : L""));
        SetCell(i, 2, it.args);
    }
    SetCell(i, 3, it.stopOnFail ? L"Yes" : L"No");
    SetCell(i, 4, StateText(it));
    SetCell(i, 5, it.haveExit ? CodeText(it.exitCode) : std::wstring());
}

void FillList(int select)
{
    SendMessageW(g_list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(g_list);
    for (size_t i = 0; i < g_items.size(); ++i) {
        LVITEMW lv;
        ZeroMemory(&lv, sizeof(lv));
        lv.mask = LVIF_TEXT;
        lv.iItem = (int)i;
        lv.pszText = (LPWSTR)L"";
        ListView_InsertItem(g_list, &lv);
        FillRow((int)i);
    }
    if (select >= 0 && select < (int)g_items.size()) {
        ListView_SetItemState(g_list, select, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(g_list, select, FALSE);
    }
    SendMessageW(g_list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_list, NULL, TRUE);
}

int SelectedRow()
{
    return ListView_GetNextItem(g_list, -1, LVNI_SELECTED);
}

void SetStatus(const std::wstring& s)
{
    SetWindowTextW(g_status, s.c_str());
}

void UpdateButtons()
{
    int sel = SelectedRow();
    bool editable = !g_running;
    EnableWindow(g_add, editable);
    EnableWindow(g_addInf, editable);
    EnableWindow(g_match, editable);
    EnableWindow(g_remove, editable && sel >= 0);
    EnableWindow(g_up, editable && sel > 0);
    EnableWindow(g_down, editable && sel >= 0 && sel + 1 < (int)g_items.size());
    EnableWindow(g_options, editable && sel >= 0);
    EnableWindow(g_load, editable);
    EnableWindow(g_save, !g_items.empty());
    EnableWindow(g_start, !g_running && !g_items.empty());
    EnableWindow(g_next, g_running);
    EnableWindow(g_stop, g_running);
    bool last = g_current + 1 >= (int)g_items.size();
    SetWindowTextW(g_next, (g_running && g_finished && last) ? L"&Finish" : L"&Next >");
}

// ---- Running ---------------------------------------------------------------------------

struct Waiter {
    HANDLE process;
    HANDLE job;     // NULL -> wait for the main process only
    HWND notify;
    unsigned runId;
};

unsigned __stdcall WaitThread(void* p)
{
    Waiter* w = (Waiter*)p;
    if (w->job) {
        // Wait until the installer AND everything it started have exited.
        for (;;) {
            JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info;
            ZeroMemory(&info, sizeof(info));
            if (!QueryInformationJobObject(w->job, JobObjectBasicAccountingInformation, &info, sizeof(info), NULL)) {
                WaitForSingleObject(w->process, INFINITE);
                break;
            }
            if (info.ActiveProcesses == 0) break;
            Sleep(500);
        }
        CloseHandle(w->job);
    } else {
        WaitForSingleObject(w->process, INFINITE);
    }
    DWORD code = 0;
    if (!GetExitCodeProcess(w->process, &code)) code = 0;
    CloseHandle(w->process);
    PostMessageW(w->notify, WM_APP_QUEUE_ITEM_DONE, (WPARAM)w->runId, (LPARAM)code);
    delete w;
    return 0;
}

std::wstring SystemFile(const wchar_t* name)
{
    wchar_t sys[MAX_PATH];
    UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    return (n > 0 && n < MAX_PATH) ? std::wstring(sys) + L"\\" + name : std::wstring(name);
}

// Starts one installer or batch file. Returns false with *err if it couldn't be started.
bool Launch(const QueueItem& it, std::wstring* err)
{
    if (!FileExists(it.path)) {
        *err = L"file not found";
        return false;
    }
    // "Run as administrator": ask for it (UAC / Run As) unless xSpec32 already has it.
    bool elevate = it.runAsAdmin && !IsProcessElevated();
    std::wstring dir = FolderOf(it.path);
    std::wstring exe, params;
    if (IsMsi(it.path)) {
        exe = SystemFile(L"msiexec.exe");
        params = L"/i \"" + it.path + L"\"";
        if (!it.args.empty()) params += L" " + it.args;
    } else if (IsBatchFile(it.path)) {
        // cmd /s /c "<command line>": /s makes cmd strip just the outer quotes. The 64-bit cmd.exe
        // on 64-bit Windows (Sysnative): the 32-bit one can't see 64-bit-only tools like
        // pnputil.exe. An elevated cmd starts in System32, so it changes to the batch file's
        // folder first.
        exe = NativeCmdPath();
        std::wstring line = L"cd /d \"" + dir + L"\" && \"" + it.path + L"\"" + (it.args.empty() ? L"" : L" " + it.args);
        params = L"/s /c \"" + line + L"\"";
    } else {
        exe = it.path;
        params = it.args;
    }
    std::wstring cmd = L"\"" + exe + L"\"" + (params.empty() ? L"" : L" " + params);

    BOOL ok = FALSE;
    DWORD e = ERROR_ELEVATION_REQUIRED;
    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof(pi));
    if (!elevate) {
        STARTUPINFOW si;
        ZeroMemory(&si, sizeof(si));
        si.cb = sizeof(si);
        // Suspended, so it's in the job before it can start anything else. Breakaway in case
        // xSpec32 itself is in a job that allows it (nested jobs need Windows 8+).
        std::wstring c1 = cmd;
        ok = CreateProcessW(exe.c_str(), &c1[0], NULL, NULL, FALSE, CREATE_SUSPENDED | CREATE_BREAKAWAY_FROM_JOB,
                            NULL, dir.empty() ? NULL : dir.c_str(), &si, &pi);
        e = ok ? 0 : GetLastError();
        if (!ok && e == ERROR_ACCESS_DENIED) {
            std::wstring c2 = cmd;
            ok = CreateProcessW(exe.c_str(), &c2[0], NULL, NULL, FALSE, CREATE_SUSPENDED, NULL,
                                dir.empty() ? NULL : dir.c_str(), &si, &pi);
            e = ok ? 0 : GetLastError();
        }
    }

    HANDLE process = NULL, job = NULL;
    if (ok) {
        job = CreateJobObjectW(NULL, NULL);
        if (job && !AssignProcessToJobObject(job, pi.hProcess)) {
            CloseHandle(job);
            job = NULL;
        }
        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);
        process = pi.hProcess;
    } else if (e == ERROR_ELEVATION_REQUIRED) {
        // Set to run as administrator, or the installer itself needs admin: ask (UAC / Run As).
        // A batch file is started by an elevated xSpec32 (--run-batch), which runs the native
        // cmd.exe: elevating cmd.exe directly from a 32-bit program can give the 32-bit one.
        std::wstring runExe = exe, runParams = params;
        if (IsBatchFile(it.path)) {
            wchar_t self[MAX_PATH * 2];
            DWORD n = GetModuleFileNameW(NULL, self, MAX_PATH * 2);
            if (n > 0 && n < MAX_PATH * 2) {
                runExe.assign(self, n);
                runParams = L"--run-batch " + params;
            }
        }
        SHELLEXECUTEINFOW sei;
        ZeroMemory(&sei, sizeof(sei));
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
        sei.hwnd = g_wnd;
        sei.lpVerb = L"runas";
        sei.lpFile = runExe.c_str();
        sei.lpParameters = runParams.empty() ? NULL : runParams.c_str();
        sei.lpDirectory = dir.empty() ? NULL : dir.c_str();
        sei.nShow = SW_SHOWNORMAL;
        if (!ShellExecuteExW(&sei) || !sei.hProcess) {
            DWORD se = GetLastError();
            *err = se == ERROR_CANCELLED ? std::wstring(L"administrator permission wasn't given") : ErrorText(se);
            return false;
        }
        process = sei.hProcess;   // an elevated process can't join our job: wait for it alone
    } else {
        *err = ErrorText(e);
        return false;
    }

    Waiter* w = new Waiter();
    w->process = process;
    w->job = job;
    w->notify = g_wnd;
    w->runId = g_runId;
    HANDLE th = (HANDLE)_beginthreadex(NULL, 0, WaitThread, w, 0, NULL);
    if (!th) {
        if (job) CloseHandle(job);
        CloseHandle(process);
        delete w;
        *err = L"couldn't start waiting for it";
        return false;
    }
    CloseHandle(th);
    return true;
}

// Driver item: find the device on THIS PC by its hardware IDs, choose the .inf (searching the
// folder if it's a folder), then start the install job (tagged with the run id).
bool LaunchDriver(QueueItem& it, std::wstring* err)
{
    if (!FileExists(it.path) && !DirExists(it.path)) {
        *err = L"the driver file or folder wasn't found";
        return false;
    }
    std::vector<DriverDevice> devices = EnumerateDevices();
    const DriverDevice* dev = NULL;
    for (size_t k = 0; k < it.ids.size() && !dev; ++k)
        for (size_t d = 0; d < devices.size() && !dev; ++d)
            for (size_t h = 0; h < devices[d].hardwareIds.size(); ++h)
                if (EqualNoCase(devices[d].hardwareIds[h], it.ids[k])) {
                    dev = &devices[d];
                    break;
                }
    if (!dev) {
        *err = L"\"" + it.device + L"\" isn't connected to this PC";
        return false;
    }

    std::vector<std::wstring> ids = dev->hardwareIds;
    ids.insert(ids.end(), dev->compatibleIds.begin(), dev->compatibleIds.end());
    HCURSOR old = SetCursor(LoadCursor(NULL, IDC_WAIT));
    InfChoice choice;
    bool found = ChooseInf(it.path, ids, &choice);
    SetCursor(old);
    if (!found) {
        *err = InfChoiceProblem(choice);
        return false;
    }
    it.note = FileName(choice.inf);
    Log(L"  Using " + choice.inf + L" (matched " + choice.matchedId + L")");
    return StartDriverInstall(g_wnd, choice.matchedId, choice.inf, it.force, err, g_runId & 0xFFFFFF);
}

void FinishQueue(const std::wstring& reason);
int NextWaiting(int after);

void RunItem(int i)
{
    g_current = i;
    g_finished = false;
    ++g_runId;
    QueueItem& it = g_items[i];
    it.state = ST_RUNNING;
    it.haveExit = false;
    it.note.clear();
    FillRow(i);
    ListView_EnsureVisible(g_list, i, FALSE);
    if (it.driver)
        Log(L"Starting " + UIntToStr(i + 1) + L"/" + UIntToStr(g_items.size()) + L": driver for " + it.device +
            L" from " + it.path + (it.force ? L"  [force]" : L""));
    else
        Log(L"Starting " + UIntToStr(i + 1) + L"/" + UIntToStr(g_items.size()) + L": " + it.path +
            (it.args.empty() ? L"" : L"  [args: " + it.args + L"]"));

    std::wstring err;
    if (it.driver ? LaunchDriver(it, &err) : Launch(it, &err)) {
        FillRow(i);
        if (it.driver)
            SetStatus(L"Installing " + UIntToStr(i + 1) + L" of " + UIntToStr(g_items.size()) + L": the driver for " +
                      it.device + L" (" + it.note + L"). Windows may ask for administrator permission.");
        else
            SetStatus(L"Installing " + UIntToStr(i + 1) + L" of " + UIntToStr(g_items.size()) + L": " + FileName(it.path) +
                      L". Go through its setup; xSpec32 will show when it has closed.");
    } else {
        it.state = ST_NOT_STARTED;
        it.note = err;
        FillRow(i);
        Log(L"  Couldn't start: " + err);
        if (it.stopOnFail) {
            FinishQueue(FileName(it.path) + L" couldn't start, and it's set to stop the queue if it fails.");
            return;
        }
        g_finished = true;
        bool last = NextWaiting(i) < 0;
        SetStatus(FileName(it.path) + L" couldn't start (" + err + L"). Click " +
                  (last ? L"Finish to end the queue." : L"Next to continue."));
    }
    UpdateButtons();
}

int NextWaiting(int after)
{
    for (int i = after + 1; i < (int)g_items.size(); ++i)
        if (g_items[i].state == ST_WAITING) return i;
    return -1;
}

void Start()
{
    if (g_running || g_items.empty()) return;
    int first = NextWaiting(-1);
    if (first < 0) {
        if (Gui_Message(g_wnd, L"Every installer in the queue has already run. Run them all again?",
                        MB_YESNO | MB_ICONQUESTION) != IDYES)
            return;
        for (size_t i = 0; i < g_items.size(); ++i) {
            g_items[i].state = ST_WAITING;
            g_items[i].haveExit = false;
        }
        FillList(SelectedRow());
        first = 0;
    }
    g_running = true;
    OpenLog();
    Log(L"=== Install queue started (" + UIntToStr(g_items.size()) + L" items) ===");
    RunItem(first);
}

// Shared end of an item: flash, stop-on-fail, then wait for Next.
void ItemFinished(QueueItem& it, DWORD code);

void OnItemDone(unsigned runId, DWORD code)
{
    if (!g_running || runId != g_runId || g_current < 0) return;   // we'd stopped waiting for it
    QueueItem& it = g_items[g_current];
    it.haveExit = true;
    it.exitCode = code;
    if (code == 0) it.state = ST_DONE;
    else if (code == 3010 || code == 1641) it.state = ST_REBOOT;
    else it.state = ST_FAILED;
    ItemFinished(it, code);
}

// A driver item's install job ended (tag = the run id it was started for).
void OnDriverItemDone(DWORD code, DriverJobKind kind, unsigned tag)
{
    if (!g_running || tag != (g_runId & 0xFFFFFF) || g_current < 0) return;
    QueueItem& it = g_items[g_current];
    if (!it.driver) return;
    it.haveExit = true;
    it.exitCode = code;
    if (code == 0) it.state = ST_DONE;
    else if (code == 3010 || code == 1641) it.state = ST_REBOOT;
    else if (code == ERROR_NO_MORE_ITEMS) it.state = ST_KEPT;
    else {
        it.state = ST_FAILED;
        it.note = DriverJobResultText(code, kind) + L" (" + it.note + L")";
    }
    ItemFinished(it, code);
}

void ItemFinished(QueueItem& it, DWORD code)
{
    FillRow(g_current);
    Log(L"  Finished: " + StateText(it) + L" (exit code " + CodeText(code) + L")");

    FLASHWINFO fw;
    ZeroMemory(&fw, sizeof(fw));
    fw.cbSize = sizeof(fw);
    fw.hwnd = g_wnd;
    fw.dwFlags = FLASHW_ALL | FLASHW_TIMERNOFG;
    FlashWindowEx(&fw);

    std::wstring what = it.driver ? L"The driver for " + it.device : FileName(it.path);
    if (it.state == ST_FAILED && it.stopOnFail) {
        FinishQueue(what + L" failed (exit code " + CodeText(code) + L"), and it's set to stop the queue if it fails.");
        return;
    }
    g_finished = true;
    bool last = NextWaiting(g_current) < 0;
    SetStatus(what + L": " + StateText(it) + L". Click " + (last ? L"Finish" : L"Next") +
              (last ? L" to end the queue." : L" when you're ready for the next item."));
    UpdateButtons();
    SetFocus(g_next);
}

void Next()
{
    if (!g_running || g_current < 0) return;
    if (!g_finished) {
        if (Gui_Message(g_wnd, FileName(g_items[g_current].path) +
                               L" (or something it started) still seems to be running.\n\n"
                               L"Move on to the next installer anyway? It won't be closed.",
                        MB_YESNO | MB_ICONQUESTION) != IDYES)
            return;
        g_items[g_current].state = ST_SKIPPED;
        FillRow(g_current);
        Log(L"  Moved on while it was still running");
        ++g_runId;   // ignore its result when it does finish
    }
    int next = NextWaiting(g_current);
    if (next < 0) FinishQueue(L"");
    else RunItem(next);
}

void Stop()
{
    if (!g_running) return;
    bool stillRunning = !g_finished;
    if (Gui_Message(g_wnd, stillRunning ? L"Stop the queue? The installer that's running now won't be closed."
                                        : L"Stop the queue? The remaining installers won't be started.",
                    MB_YESNO | MB_ICONQUESTION) != IDYES)
        return;
    if (stillRunning && g_current >= 0) {
        g_items[g_current].state = ST_LEFT_RUNNING;
        FillRow(g_current);
    }
    ++g_runId;
    FinishQueue(L"You stopped the queue.");
}

void Reboot()
{
    HANDLE token;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) {
        TOKEN_PRIVILEGES tp;
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        if (LookupPrivilegeValueW(NULL, SE_SHUTDOWN_NAME, &tp.Privileges[0].Luid))
            AdjustTokenPrivileges(token, FALSE, &tp, 0, NULL, NULL);
        CloseHandle(token);
    }
    // SHTDN_REASON_MAJOR_APPLICATION | SHTDN_REASON_MINOR_INSTALLATION | SHTDN_REASON_FLAG_PLANNED
    if (!ExitWindowsEx(EWX_REBOOT, 0x00040000 | 0x00000002 | 0x80000000))
        Gui_Message(g_wnd, L"Windows couldn't be restarted automatically. Please restart it yourself.\n\n" +
                           ErrorText(GetLastError()), MB_ICONWARNING);
}

void FinishQueue(const std::wstring& reason)
{
    g_running = false;
    g_finished = false;
    int done = 0, reboot = 0, failed = 0, other = 0;
    for (size_t i = 0; i < g_items.size(); ++i) {
        switch (g_items[i].state) {
        case ST_DONE: ++done; break;
        case ST_REBOOT: ++reboot; break;
        case ST_FAILED: case ST_NOT_STARTED: ++failed; break;
        case ST_WAITING: break;
        default: ++other; break;
        }
    }
    std::wstring summary = L"Done: " + UIntToStr(done) + L"    Done, restart needed: " + UIntToStr(reboot) +
                           L"    Failed: " + UIntToStr(failed) + L"    Other: " + UIntToStr(other);
    Log(L"=== Queue " + std::wstring(reason.empty() ? L"finished" : L"stopped: " + reason) + L"  (" + summary + L") ===");
    SetStatus(reason.empty() ? L"The install queue has finished." : reason);
    UpdateButtons();

    std::wstring msg = (reason.empty() ? std::wstring(L"The install queue has finished.") : reason) + L"\n\n" + summary;
    if (!g_logPath.empty()) msg += L"\n\nLog: " + g_logPath;
    if (reboot > 0) {
        msg += L"\n\nAt least one installer needs Windows to restart. Restart now?";
        if (Gui_Message(g_wnd, msg, MB_YESNO | MB_ICONQUESTION) == IDYES) Reboot();
    } else {
        Gui_Message(g_wnd, msg, MB_ICONINFORMATION);
    }
}

// ---- Editing the queue ------------------------------------------------------------------

void AddFiles()
{
    std::vector<wchar_t> buf(32768, 0);
    std::wstring startDir = DirExists(DriversFolder()) ? DriversFolder() : GetAppRoot();
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_wnd;
    ofn.lpstrFilter = L"Installers and batch files (*.exe; *.msi; *.bat; *.cmd)\0*.exe;*.msi;*.bat;*.cmd\0"
                      L"All files (*.*)\0*.*\0";
    ofn.lpstrFile = &buf[0];
    ofn.nMaxFile = (DWORD)buf.size();
    ofn.lpstrInitialDir = startDir.c_str();
    ofn.lpstrTitle = L"Add installers or batch files to the queue";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR | OFN_ALLOWMULTISELECT | OFN_EXPLORER;
    if (!GetOpenFileNameW(&ofn)) return;

    // One file: the full path. Several: the folder, then each name, then an empty string.
    std::vector<std::wstring> files;
    std::wstring first = &buf[0];
    const wchar_t* p = &buf[0] + first.size() + 1;
    if (!*p) {
        files.push_back(first);
    } else {
        while (*p) {
            std::wstring name = p;
            files.push_back(first + L"\\" + name);
            p += name.size() + 1;
        }
    }
    for (size_t i = 0; i < files.size(); ++i) {
        QueueItem it;
        it.path = files[i];
        it.runAsAdmin = IsBatchFile(it.path);   // batch files usually need admin; change in Options...
        g_items.push_back(it);
    }
    FillList((int)g_items.size() - 1);
    UpdateButtons();
}

void RemoveSelected()
{
    int sel = SelectedRow();
    if (sel < 0 || g_running) return;
    g_items.erase(g_items.begin() + sel);
    FillList(sel < (int)g_items.size() ? sel : sel - 1);
    UpdateButtons();
}

void MoveSelected(int delta)
{
    int sel = SelectedRow();
    int to = sel + delta;
    if (sel < 0 || g_running || to < 0 || to >= (int)g_items.size()) return;
    std::swap(g_items[sel], g_items[to]);
    FillList(to);
    UpdateButtons();
}

INT_PTR CALLBACK ItemDlgProc(HWND dlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_INITDIALOG: {
        SetWindowLongPtrW(dlg, DWLP_USER, lParam);
        QueueItem* it = (QueueItem*)lParam;
        SetDlgItemTextW(dlg, IDC_QI_FILE, it->driver ? (L"Driver for " + it->device + L": " + it->path).c_str()
                                                     : it->path.c_str());
        SetDlgItemTextW(dlg, IDC_QI_ARGS, it->args.c_str());
        CheckDlgButton(dlg, IDC_QI_STOPFAIL, it->stopOnFail ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dlg, IDC_QI_FORCE, it->force ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dlg, IDC_QI_ADMIN, it->runAsAdmin ? BST_CHECKED : BST_UNCHECKED);
        EnableWindow(GetDlgItem(dlg, IDC_QI_ARGS), !it->driver);    // arguments are for installers
        EnableWindow(GetDlgItem(dlg, IDC_QI_ADMIN), !it->driver);   // drivers always ask for admin anyway
        EnableWindow(GetDlgItem(dlg, IDC_QI_FORCE), it->driver);    // force is for drivers
        SendDlgItemMessageW(dlg, IDC_QI_ARGS, EM_LIMITTEXT, 1024, 0);
        return TRUE;
    }
    case WM_COMMAND:
        if (LOWORD(wParam) == IDOK) {
            QueueItem* it = (QueueItem*)GetWindowLongPtrW(dlg, DWLP_USER);
            if (!it->driver) it->args = Trim(Gui_GetText(GetDlgItem(dlg, IDC_QI_ARGS)));
            if (!it->driver) it->runAsAdmin = IsDlgButtonChecked(dlg, IDC_QI_ADMIN) == BST_CHECKED;
            if (it->driver) it->force = IsDlgButtonChecked(dlg, IDC_QI_FORCE) == BST_CHECKED;
            it->stopOnFail = IsDlgButtonChecked(dlg, IDC_QI_STOPFAIL) == BST_CHECKED;
            EndDialog(dlg, IDOK);
        } else if (LOWORD(wParam) == IDCANCEL) {
            EndDialog(dlg, IDCANCEL);
        }
        return TRUE;
    }
    return FALSE;
}

void EditSelected()
{
    int sel = SelectedRow();
    if (sel < 0 || g_running) return;
    QueueItem copy = g_items[sel];
    if (DialogBoxParamW(g_hInst, MAKEINTRESOURCEW(IDD_QUEUE_ITEM), g_wnd, ItemDlgProc, (LPARAM)&copy) == IDOK) {
        g_items[sel] = copy;
        FillRow(sel);
    }
}

// ---- Add INF: pick a device, then an .inf file or a folder --------------------------------

struct PickState {
    std::vector<DriverDevice> devices;
    SP_CLASSIMAGELIST_DATA images;
    bool haveImages;
    int warnImage;
    int chosen;              // index into devices
    std::wstring target;     // chosen .inf or folder
    std::wstring preview;    // e.g. which .inf matches right now
};

int PickClassImage(PickState* s, const GUID& g)
{
    int idx = 0;
    if (!s->haveImages || !SetupDiGetClassImageIndex(&s->images, &g, &idx)) return 0;
    return idx;
}

HTREEITEM PickInsert(HWND tree, HTREEITEM parent, const std::wstring& text, LPARAM param, int image)
{
    TVINSERTSTRUCTW ins;
    ZeroMemory(&ins, sizeof(ins));
    ins.hParent = parent;
    ins.hInsertAfter = TVI_LAST;
    ins.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_IMAGE | TVIF_SELECTEDIMAGE;
    ins.item.pszText = (LPWSTR)text.c_str();
    ins.item.lParam = param;
    ins.item.iImage = ins.item.iSelectedImage = image;
    return TreeView_InsertItem(tree, &ins);
}

// Classes (sorted) -> devices (sorted); lParam = device index + 1, 0 for class nodes.
void FillPicker(HWND tree, PickState* s)
{
    std::vector<std::pair<std::wstring, size_t> > order;
    for (size_t i = 0; i < s->devices.size(); ++i)
        order.push_back(std::make_pair(s->devices[i].className + L"\n" + s->devices[i].name, i));
    std::sort(order.begin(), order.end());

    std::wstring currentClass;
    HTREEITEM classItem = NULL;
    bool classHasProblem = false;
    for (size_t k = 0; k < order.size(); ++k) {
        const DriverDevice& d = s->devices[order[k].second];
        if (!classItem || d.className != currentClass) {
            if (classItem && classHasProblem) TreeView_Expand(tree, classItem, TVE_EXPAND);
            currentClass = d.className;
            classItem = PickInsert(tree, TVI_ROOT, d.className, 0, PickClassImage(s, d.classGuid));
            classHasProblem = false;
        }
        bool bad = d.hasProblem && !d.disabled;
        if (bad) classHasProblem = true;
        int image = (bad && s->warnImage >= 0) ? s->warnImage : PickClassImage(s, d.classGuid);
        PickInsert(tree, classItem, d.name, (LPARAM)(order[k].second + 1), image);
    }
    if (classItem && classHasProblem) TreeView_Expand(tree, classItem, TVE_EXPAND);
}

int PickSelectedDevice(HWND dlg, PickState* s)
{
    HWND tree = GetDlgItem(dlg, IDC_DP_TREE);
    HTREEITEM item = TreeView_GetSelection(tree);
    if (!item) return -1;
    TVITEMW it;
    ZeroMemory(&it, sizeof(it));
    it.mask = TVIF_PARAM;
    it.hItem = item;
    if (!TreeView_GetItem(tree, &it) || it.lParam == 0) return -1;
    int idx = (int)it.lParam - 1;
    return (idx >= 0 && idx < (int)s->devices.size() && !s->devices[idx].hardwareIds.empty()) ? idx : -1;
}

int CALLBACK PickBrowseStart(HWND hwnd, UINT msg, LPARAM, LPARAM data)
{
    if (msg == BFFM_INITIALIZED && data) SendMessageW(hwnd, BFFM_SETSELECTIONW, TRUE, data);
    return 0;
}

// Checks the .inf/folder against the device now; if nothing matches, asks whether to add it anyway
// (it might be meant for another PC, or the folder will be filled later).
bool PickConfirm(HWND dlg, PickState* s, int dev, const std::wstring& target)
{
    const DriverDevice& d = s->devices[dev];
    std::vector<std::wstring> ids = d.hardwareIds;
    ids.insert(ids.end(), d.compatibleIds.begin(), d.compatibleIds.end());
    HCURSOR old = SetCursor(LoadCursor(NULL, IDC_WAIT));
    InfChoice choice;
    bool found = ChooseInf(target, ids, &choice);
    SetCursor(old);
    if (found) {
        s->preview = FileName(choice.inf);
        return true;
    }
    return Gui_Message(dlg, L"No usable driver for \"" + d.name + L"\" was found there right now.\n\n" + InfChoiceProblem(choice) +
                            L"\n\nAdd it to the queue anyway?", MB_YESNO | MB_ICONQUESTION) == IDYES;
}

INT_PTR CALLBACK PickDlgProc(HWND dlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    PickState* s = (PickState*)GetWindowLongPtrW(dlg, DWLP_USER);
    switch (msg) {
    case WM_INITDIALOG: {
        SetWindowLongPtrW(dlg, DWLP_USER, lParam);
        s = (PickState*)lParam;
        HWND tree = GetDlgItem(dlg, IDC_DP_TREE);
        if (s->haveImages) TreeView_SetImageList(tree, s->images.ImageList, TVSIL_NORMAL);
        FillPicker(tree, s);
        EnableWindow(GetDlgItem(dlg, IDC_DP_INF), FALSE);
        EnableWindow(GetDlgItem(dlg, IDC_DP_FOLDER), FALSE);
        return TRUE;
    }
    case WM_NOTIFY: {
        NMHDR* nh = (NMHDR*)lParam;
        if (nh->idFrom == IDC_DP_TREE && nh->code == TVN_SELCHANGEDW) {
            bool ok = PickSelectedDevice(dlg, s) >= 0;
            EnableWindow(GetDlgItem(dlg, IDC_DP_INF), ok);
            EnableWindow(GetDlgItem(dlg, IDC_DP_FOLDER), ok);
        }
        return FALSE;
    }
    case WM_COMMAND: {
        int dev = PickSelectedDevice(dlg, s);
        if (LOWORD(wParam) == IDC_DP_INF && dev >= 0) {
            wchar_t file[MAX_PATH * 2] = L"";
            std::wstring startDir = DirExists(DriversFolder()) ? DriversFolder() : GetAppRoot();
            OPENFILENAMEW ofn;
            ZeroMemory(&ofn, sizeof(ofn));
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = dlg;
            ofn.lpstrFilter = L"Driver setup information (*.inf)\0*.inf\0All files (*.*)\0*.*\0";
            ofn.lpstrFile = file;
            ofn.nMaxFile = MAX_PATH * 2;
            ofn.lpstrInitialDir = startDir.c_str();
            ofn.lpstrTitle = L"Choose the driver's .inf file";
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
            if (GetOpenFileNameW(&ofn) && PickConfirm(dlg, s, dev, file)) {
                s->chosen = dev;
                s->target = file;
                EndDialog(dlg, IDOK);
            }
        } else if (LOWORD(wParam) == IDC_DP_FOLDER && dev >= 0) {
            std::wstring start = DriversFolder();
            BROWSEINFOW bi;
            ZeroMemory(&bi, sizeof(bi));
            bi.hwndOwner = dlg;
            bi.lpszTitle = L"Choose a folder with drivers. Its subfolders are searched too, and the best match "
                           L"for this Windows is picked when the queue runs.";
            bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
            bi.lpfn = PickBrowseStart;
            bi.lParam = DirExists(start) ? (LPARAM)start.c_str() : 0;
            LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
            if (pidl) {
                wchar_t folder[MAX_PATH];
                BOOL got = SHGetPathFromIDListW(pidl, folder);
                CoTaskMemFree(pidl);
                if (got && PickConfirm(dlg, s, dev, folder)) {
                    s->chosen = dev;
                    s->target = folder;
                    EndDialog(dlg, IDOK);
                }
            }
        } else if (LOWORD(wParam) == IDCANCEL) {
            EndDialog(dlg, IDCANCEL);
        }
        return TRUE;
    }
    }
    return FALSE;
}

void AddInf()
{
    if (g_running) return;
    PickState s;
    HCURSOR old = SetCursor(LoadCursor(NULL, IDC_WAIT));
    s.devices = EnumerateDevices();
    SetCursor(old);
    ZeroMemory(&s.images, sizeof(s.images));
    s.images.cbSize = sizeof(s.images);
    s.haveImages = SetupDiGetClassImageList(&s.images) != FALSE;
    s.warnImage = -1;
    if (s.haveImages) {
        HICON warn = (HICON)LoadImageW(NULL, MAKEINTRESOURCEW(32515) /* IDI_WARNING */, IMAGE_ICON,
                                       GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED);
        if (warn) s.warnImage = ImageList_AddIcon(s.images.ImageList, warn);
    }
    s.chosen = -1;

    INT_PTR r = DialogBoxParamW(g_hInst, MAKEINTRESOURCEW(IDD_PICK_DEVICE), g_wnd, PickDlgProc, (LPARAM)&s);
    if (s.haveImages) SetupDiDestroyClassImageList(&s.images);
    if (r != IDOK || s.chosen < 0) return;

    const DriverDevice& d = s.devices[s.chosen];
    QueueItem it;
    it.driver = true;
    it.path = s.target;
    it.device = d.name;
    it.ids = d.hardwareIds;
    it.compatIds = d.compatibleIds;
    g_items.push_back(it);
    FillList((int)g_items.size() - 1);
    UpdateButtons();
    SetStatus(L"Added a driver for " + d.name +
              (s.preview.empty() ? std::wstring(L".") : L" (best match right now: " + s.preview + L")."));
}

// ---- Match INF: which devices on this PC do an .inf / a folder of drivers fit? ------------

struct QMatchRow {
    size_t device;     // index into QMatchState::devices
    size_t match;      // its best match, index into QMatchState::matches
};

struct QMatchState {
    std::wstring source;          // the .inf or folder that was scanned
    bool folder;
    size_t checked;               // .inf files looked at
    std::vector<DriverDevice> devices;
    std::vector<InfDeviceMatch> matches;
    std::vector<QMatchRow> rows;  // one per device, devices that need a driver first
    std::vector<bool> ticked;     // per row, filled in when OK is clicked
};

const QMatchState* g_qmSort = NULL;

bool QMatchRowLess(const QMatchRow& a, const QMatchRow& b)
{
    const DriverDevice& da = g_qmSort->devices[a.device];
    const DriverDevice& db = g_qmSort->devices[b.device];
    if (DeviceNeedsDriver(da) != DeviceNeedsDriver(db)) return DeviceNeedsDriver(da);
    return lstrcmpiW(da.name.c_str(), db.name.c_str()) < 0;
}

// Better match for the same device: made for this Windows, then an exact hardware ID.
bool BetterMatch(const InfDeviceMatch& a, const InfDeviceMatch& b)
{
    if (a.forThisWindows != b.forThisWindows) return a.forThisWindows;
    return a.hardwareMatch && !b.hardwareMatch;
}

INT_PTR CALLBACK QMatchDlgProc(HWND dlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
    QMatchState* s = (QMatchState*)GetWindowLongPtrW(dlg, DWLP_USER);
    HWND lv = GetDlgItem(dlg, IDC_QM_LIST);
    switch (msg) {
    case WM_INITDIALOG: {
        SetWindowLongPtrW(dlg, DWLP_USER, lParam);
        s = (QMatchState*)lParam;
        ListView_SetExtendedListViewStyle(lv, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_LABELTIP);
        struct { const wchar_t* name; int width; } cols[] = {
            { L"Device", 185 }, { L"Matched by", 95 }, { L"Best INF", 150 }, { L"For this Windows", 95 },
            { L"INF version", 150 }, { L"Current driver", 165 }
        };
        for (int i = 0; i < 6; ++i) {
            LVCOLUMNW c;
            ZeroMemory(&c, sizeof(c));
            c.mask = LVCF_TEXT | LVCF_WIDTH;
            c.cx = cols[i].width;
            c.pszText = (LPWSTR)cols[i].name;
            ListView_InsertColumn(lv, i, &c);
        }
        size_t needing = 0, ticked = 0;
        std::wstring base = s->source + L"\\";
        for (size_t i = 0; i < s->rows.size(); ++i) {
            const DriverDevice& d = s->devices[s->rows[i].device];
            const InfDeviceMatch& m = s->matches[s->rows[i].match];
            if (DeviceNeedsDriver(d)) ++needing;
            LVITEMW it;
            ZeroMemory(&it, sizeof(it));
            it.mask = LVIF_TEXT;
            it.iItem = (int)i;
            it.pszText = (LPWSTR)d.name.c_str();
            ListView_InsertItem(lv, &it);
            std::wstring inf = (s->folder && StartsWithNoCase(m.inf, base.c_str())) ? m.inf.substr(base.size()) : FileName(m.inf);
            std::wstring cells[5] = {
                m.hardwareMatch ? L"Hardware ID" : L"Compatible ID (generic)",
                inf,
                m.forThisWindows ? L"Yes" : L"No",
                m.infVersion.empty() ? std::wstring(L"Unknown") : m.infVersion,
                CurrentDriverText(d)
            };
            for (int c = 0; c < 5; ++c) ListView_SetItemText(lv, (int)i, c + 1, (LPWSTR)cells[c].c_str());
            // Ticked: made for this exact device (or it has no working driver) and for this Windows.
            bool tick = m.forThisWindows && (m.hardwareMatch || DeviceNeedsDriver(d));
            ListView_SetCheckState(lv, (int)i, tick ? TRUE : FALSE);
            if (tick) ++ticked;
        }
        std::wstring summary = L"Checked " + UIntToStr(s->checked) + L" .inf file(s). They fit " +
                               UIntToStr(s->rows.size()) + L" device(s) on this PC";
        summary += needing ? L", " + UIntToStr(needing) + L" of which need a driver (listed first). " : std::wstring(L". ");
        summary += L"Tick the devices to add; " + UIntToStr(ticked) + L" made for them are ticked. " +
                   (s->folder ? L"The best driver in the folder is picked again when the queue runs."
                              : L"Hardware ID = made for that exact device; compatible ID = a generic match.");
        SetDlgItemTextW(dlg, IDC_QM_SUMMARY, summary.c_str());
        return TRUE;
    }
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_QM_ALL:
        case IDC_QM_NONE:
            for (int i = 0; i < ListView_GetItemCount(lv); ++i)
                ListView_SetCheckState(lv, i, LOWORD(wParam) == IDC_QM_ALL ? TRUE : FALSE);
            return TRUE;
        case IDOK:
            s->ticked.assign(s->rows.size(), false);
            for (size_t i = 0; i < s->rows.size(); ++i) s->ticked[i] = ListView_GetCheckState(lv, (int)i) != FALSE;
            EndDialog(dlg, IDOK);
            return TRUE;
        case IDCANCEL:
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

void MatchInfToQueue()
{
    if (g_running) return;
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, 1, L"Choose an .&inf file...");
    AppendMenuW(menu, MF_STRING, 2, L"Choose a &folder (subfolders are searched too)...");
    RECT r;
    GetWindowRect(g_match, &r);
    int cmd = (int)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTALIGN | TPM_TOPALIGN, r.right, r.bottom, 0, g_wnd, NULL);
    DestroyMenu(menu);
    if (cmd == 0) return;

    QMatchState s;
    s.folder = cmd == 2;
    s.checked = 0;
    std::wstring start = DirExists(DriversFolder()) ? DriversFolder() : GetAppRoot();
    if (!s.folder) {
        wchar_t file[MAX_PATH * 2] = L"";
        OPENFILENAMEW ofn;
        ZeroMemory(&ofn, sizeof(ofn));
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = g_wnd;
        ofn.lpstrFilter = L"Driver setup information (*.inf)\0*.inf\0All files (*.*)\0*.*\0";
        ofn.lpstrFile = file;
        ofn.nMaxFile = MAX_PATH * 2;
        ofn.lpstrInitialDir = start.c_str();
        ofn.lpstrTitle = L"Which devices is this driver for?";
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
        if (!GetOpenFileNameW(&ofn)) return;
        s.source = file;
    } else {
        BROWSEINFOW bi;
        ZeroMemory(&bi, sizeof(bi));
        bi.hwndOwner = g_wnd;
        bi.lpszTitle = L"Choose a folder of drivers. Every .inf in it (and its subfolders) is checked against this PC's devices.";
        bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
        bi.lpfn = PickBrowseStart;
        bi.lParam = DirExists(start) ? (LPARAM)start.c_str() : 0;
        LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
        if (!pidl) return;
        wchar_t folder[MAX_PATH];
        BOOL got = SHGetPathFromIDListW(pidl, folder);
        CoTaskMemFree(pidl);
        if (!got) return;
        s.source = folder;
        while (s.source.size() > 3 && s.source[s.source.size() - 1] == L'\\') s.source.erase(s.source.size() - 1);
    }

    HCURSOR old = SetCursor(LoadCursor(NULL, IDC_WAIT));
    s.devices = EnumerateDevices();
    MatchInfsToDevices(s.source, s.devices, &s.matches, &s.checked);
    // One row per device, with its best match.
    for (size_t i = 0; i < s.matches.size(); ++i) {
        size_t r2 = 0;
        while (r2 < s.rows.size() && s.rows[r2].device != s.matches[i].device) ++r2;
        if (r2 == s.rows.size()) {
            QMatchRow row = { s.matches[i].device, i };
            s.rows.push_back(row);
        } else if (BetterMatch(s.matches[i], s.matches[s.rows[r2].match])) {
            s.rows[r2].match = i;
        }
    }
    g_qmSort = &s;
    std::sort(s.rows.begin(), s.rows.end(), QMatchRowLess);
    g_qmSort = NULL;
    SetCursor(old);

    if (s.rows.empty()) {
        Gui_Message(g_wnd, s.checked == 0 ? std::wstring(L"No .inf files were found there.")
                                          : L"None of the " + UIntToStr(s.checked) +
                                            L" .inf file(s) is for a device on this PC (no hardware or compatible IDs match).",
                    MB_ICONINFORMATION);
        return;
    }
    if (DialogBoxParamW(g_hInst, MAKEINTRESOURCEW(IDD_QUEUE_MATCH), g_wnd, QMatchDlgProc, (LPARAM)&s) != IDOK) return;

    size_t added = 0, already = 0;
    for (size_t i = 0; i < s.rows.size(); ++i) {
        if (!s.ticked[i]) continue;
        const DriverDevice& d = s.devices[s.rows[i].device];
        QueueItem it;
        it.driver = true;
        // A folder stays a folder, so the best driver in it is chosen again when the queue runs
        // (and a saved pack works on another PC); a single .inf is used as it is.
        it.path = s.folder ? s.source : s.matches[s.rows[i].match].inf;
        it.device = d.name;
        it.ids = d.hardwareIds;
        it.compatIds = d.compatibleIds;
        bool dup = false;
        for (size_t k = 0; k < g_items.size() && !dup; ++k)
            dup = g_items[k].driver && EqualNoCase(g_items[k].path, it.path) && !g_items[k].ids.empty() &&
                  !it.ids.empty() && EqualNoCase(g_items[k].ids[0], it.ids[0]);
        if (dup) {
            ++already;
            continue;
        }
        g_items.push_back(it);
        ++added;
    }
    FillList((int)g_items.size() - 1);
    UpdateButtons();
    SetStatus(L"Added " + UIntToStr(added) + (added == 1 ? L" driver" : L" drivers") + L" from " + FileName(s.source) +
              (already ? L" (" + UIntToStr(already) + L" already in the queue)." : std::wstring(L".")));
}

// ---- Driver packs -----------------------------------------------------------------------

bool PackDialog(bool save, std::wstring* path)
{
    wchar_t file[MAX_PATH * 2] = L"driver-pack.json";
    if (!save) file[0] = 0;
    std::wstring startDir = GetAppRoot();
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_wnd;
    ofn.lpstrFilter = L"xSpec32 driver pack (*.json)\0*.json\0All files (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.lpstrInitialDir = startDir.c_str();
    ofn.lpstrDefExt = L"json";
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR |
                (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (!(save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn))) return false;
    *path = file;
    return true;
}

void SavePack()
{
    std::wstring path;
    if (!PackDialog(true, &path)) return;
    std::vector<PackEntry> entries;
    for (size_t i = 0; i < g_items.size(); ++i) {
        PackEntry e;
        e.driver = g_items[i].driver;
        e.file = ToPackPath(g_items[i].path);
        e.args = g_items[i].args;
        e.runAsAdmin = g_items[i].runAsAdmin;
        e.stopOnFail = g_items[i].stopOnFail;
        e.device = g_items[i].device;
        e.ids = g_items[i].ids;
        e.compatIds = g_items[i].compatIds;
        e.force = g_items[i].force;
        entries.push_back(e);
    }
    std::wstring err;
    if (!WriteFileAll(path, WideToUtf8(PackToJson(entries)), &err))
        Gui_Message(g_wnd, L"The driver pack couldn't be saved.\n\n" + path + L"\n\n" + err, MB_ICONERROR);
    else
        SetStatus(L"Saved driver pack: " + path);
}

void LoadPack()
{
    std::wstring path;
    if (!PackDialog(false, &path)) return;
    std::string raw;
    std::wstring err;
    std::vector<PackEntry> entries;
    if (ReadFileAll(path, &raw, &err)) {
        if (raw.size() >= 3 && raw.compare(0, 3, "\xEF\xBB\xBF") == 0) raw.erase(0, 3);
        if (PackFromJson(Utf8ToWide(raw), &entries, &err)) {
            if (!g_items.empty() &&
                Gui_Message(g_wnd, L"Replace the current queue with this driver pack?", MB_YESNO | MB_ICONQUESTION) != IDYES)
                return;
            g_items.clear();
            size_t missing = 0;
            for (size_t i = 0; i < entries.size(); ++i) {
                QueueItem it;
                it.driver = entries[i].driver;
                it.path = FromPackPath(entries[i].file);
                it.args = entries[i].args;
                it.runAsAdmin = entries[i].runAsAdmin;
                it.stopOnFail = entries[i].stopOnFail;
                it.device = entries[i].device;
                it.ids = entries[i].ids;
                it.compatIds = entries[i].compatIds;
                it.force = entries[i].force;
                if (!FileExists(it.path) && !(it.driver && DirExists(it.path))) ++missing;
                g_items.push_back(it);
            }
            FillList(0);
            UpdateButtons();
            SetStatus(L"Loaded " + UIntToStr(entries.size()) + L" items from " + FileName(path) +
                      (missing ? L" (" + UIntToStr(missing) + L" of their files are missing)" : L""));
            return;
        }
    }
    Gui_Message(g_wnd, L"The driver pack couldn't be loaded.\n\n" + path + L"\n\n" + err, MB_ICONERROR);
}

// ---- Window -----------------------------------------------------------------------------

void Layout(int w, int h)
{
    const int m = 8, bw = 110, bh = 25, gap = 6;
    int listW = w - 3 * m - bw;
    int bottomY = h - m - bh;
    MoveWindow(g_list, m, m, listW, bottomY - 2 * m, TRUE);

    int x = w - m - bw, y = m;
    HWND col[] = { g_add, g_addInf, g_match, g_remove, g_up, g_down, g_options };
    for (size_t i = 0; i < sizeof(col) / sizeof(col[0]); ++i, y += bh + gap) MoveWindow(col[i], x, y, bw, bh, TRUE);
    y += 2 * gap;
    MoveWindow(g_load, x, y, bw, bh, TRUE);
    y += bh + gap;
    MoveWindow(g_save, x, y, bw, bh, TRUE);

    const int sbw = 85;
    MoveWindow(g_stop, w - m - sbw, bottomY, sbw, bh, TRUE);
    MoveWindow(g_next, w - m - 2 * sbw - gap, bottomY, sbw, bh, TRUE);
    MoveWindow(g_start, w - m - 3 * sbw - 2 * gap, bottomY, sbw, bh, TRUE);
    MoveWindow(g_status, m, bottomY - 4, w - 2 * m - 3 * sbw - 3 * gap - 6, bh + 8, TRUE);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CREATE: {
        g_wnd = hwnd;
        g_list = Gui_Create(WC_LISTVIEWW, L"", WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS |
                            LVS_NOSORTHEADER, WS_EX_CLIENTEDGE, hwnd, IDC_Q_LIST);
        if (!g_list) return -1;
        ListView_SetExtendedListViewStyle(g_list, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_LABELTIP);
        struct { const wchar_t* name; int width; } cols[] = {
            { L"#", 32 }, { L"File", 200 }, { L"Arguments", 110 }, { L"Stop if fails", 80 }, { L"Status", 210 }, { L"Exit code", 70 }
        };
        for (int i = 0; i < 6; ++i) {
            LVCOLUMNW c;
            ZeroMemory(&c, sizeof(c));
            c.mask = LVCF_TEXT | LVCF_WIDTH;
            c.cx = cols[i].width;
            c.pszText = (LPWSTR)cols[i].name;
            ListView_InsertColumn(g_list, i, &c);
        }
        DWORD bs = WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON;
        g_add     = Gui_Create(L"BUTTON", L"&Add...", bs, 0, hwnd, IDC_Q_ADD);
        g_addInf  = Gui_Create(L"BUTTON", L"Add &INF...", bs, 0, hwnd, IDC_Q_ADD_INF);
        g_match   = Gui_Create(L"BUTTON", L"&Match INF...", bs, 0, hwnd, IDC_Q_MATCH);
        g_remove  = Gui_Create(L"BUTTON", L"&Remove", bs, 0, hwnd, IDC_Q_REMOVE);
        g_up      = Gui_Create(L"BUTTON", L"Move &Up", bs, 0, hwnd, IDC_Q_UP);
        g_down    = Gui_Create(L"BUTTON", L"Move &Down", bs, 0, hwnd, IDC_Q_DOWN);
        g_options = Gui_Create(L"BUTTON", L"&Options...", bs, 0, hwnd, IDC_Q_OPTIONS);
        g_load    = Gui_Create(L"BUTTON", L"&Load Pack...", bs, 0, hwnd, IDC_Q_LOAD);
        g_save    = Gui_Create(L"BUTTON", L"Sa&ve Pack...", bs, 0, hwnd, IDC_Q_SAVE);
        g_status  = Gui_Create(L"STATIC", L"Add installers and batch files (Add...), a driver for a device (Add INF...) or "
                               L"every device a driver fits (Match INF...), put them in order, then click Start. "
                               L"After each one finishes, click Next.",
                               WS_VISIBLE | SS_LEFT | SS_NOPREFIX, 0, hwnd, IDC_Q_STATUS);
        g_start   = Gui_Create(L"BUTTON", L"&Start", bs, 0, hwnd, IDC_Q_START);
        g_next    = Gui_Create(L"BUTTON", L"&Next >", bs, 0, hwnd, IDC_Q_NEXT);
        g_stop    = Gui_Create(L"BUTTON", L"S&top", bs, 0, hwnd, IDC_Q_STOP);
        FillList(-1);
        UpdateButtons();
        return 0;
    }

    case WM_SIZE:
        Layout(LOWORD(lParam), HIWORD(lParam));
        return 0;

    case WM_GETMINMAXINFO: {
        MINMAXINFO* mmi = (MINMAXINFO*)lParam;
        mmi->ptMinTrackSize.x = 700;
        mmi->ptMinTrackSize.y = 410;
        return 0;
    }

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_Q_ADD:     AddFiles(); break;
        case IDC_Q_ADD_INF: AddInf(); break;
        case IDC_Q_MATCH:   MatchInfToQueue(); break;
        case IDC_Q_REMOVE:  RemoveSelected(); break;
        case IDC_Q_UP:      MoveSelected(-1); break;
        case IDC_Q_DOWN:    MoveSelected(+1); break;
        case IDC_Q_OPTIONS: EditSelected(); break;
        case IDC_Q_LOAD:    LoadPack(); break;
        case IDC_Q_SAVE:    SavePack(); break;
        case IDC_Q_START:   Start(); break;
        case IDC_Q_NEXT:    Next(); break;
        case IDC_Q_STOP:    Stop(); break;
        }
        return 0;

    case WM_NOTIFY: {
        NMHDR* nh = (NMHDR*)lParam;
        if (nh->hwndFrom == g_list) {
            if (nh->code == LVN_ITEMCHANGED) UpdateButtons();
            else if (nh->code == NM_DBLCLK) EditSelected();
        }
        return 0;
    }

    case WM_APP_QUEUE_ITEM_DONE:
        OnItemDone((unsigned)wParam, (DWORD)lParam);
        return 0;

    case WM_APP_DRIVER_JOB_DONE:
        OnDriverItemDone((DWORD)wParam, (DriverJobKind)(lParam & 0xFF), (unsigned)((unsigned long)lParam >> 8));
        return 0;

    case WM_CLOSE:
        if (g_running) {
            if (Gui_Message(hwnd, L"The install queue is still running. Stop it and close this window?\n\n"
                                  L"An installer that's running now won't be closed.", MB_YESNO | MB_ICONQUESTION) != IDYES)
                return 0;
            if (!g_finished && g_current >= 0) g_items[g_current].state = ST_LEFT_RUNNING;
            ++g_runId;
            g_running = false;
            Log(L"=== Queue stopped: window closed ===");
        }
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        g_wnd = NULL;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool Register()
{
    static bool done = false;
    if (done) return true;
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = g_hInst;
    wc.hIcon = LoadIconW(g_hInst, MAKEINTRESOURCEW(IDI_APP));
    wc.hIconSm = (HICON)LoadImageW(g_hInst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                   GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = kClass;
    done = RegisterClassExW(&wc) != 0;
    return done;
}

} // namespace

void InstallQueue_Show(HWND owner)
{
    if (g_wnd) {
        if (IsIconic(g_wnd)) ShowWindow(g_wnd, SW_RESTORE);
        SetForegroundWindow(g_wnd);
        return;
    }
    if (!Register()) return;
    HWND w = CreateWindowExW(WS_EX_CONTROLPARENT, kClass, L"xSpec32 - Install Queue (experimental)",
                             WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 860, 490,
                             owner, NULL, g_hInst, NULL);
    if (!w) {
        Gui_Message(owner, L"The Install Queue window couldn't be opened.", MB_ICONERROR);
        return;
    }
    ShowWindow(w, SW_SHOW);
}

HWND InstallQueue_Window()
{
    return g_wnd;
}

bool InstallQueue_AddDriver(HWND owner, const std::wstring& device, const std::vector<std::wstring>& hardwareIds,
                            const std::vector<std::wstring>& compatibleIds, const std::wstring& infOrFolder)
{
    if (g_running) {
        Gui_Message(owner, L"The Install Queue is running. Add the driver once it has finished.", MB_ICONINFORMATION);
        InstallQueue_Show(owner);
        return false;
    }
    QueueItem it;
    it.driver = true;
    it.path = infOrFolder;
    it.device = device;
    it.ids = hardwareIds;
    it.compatIds = compatibleIds;
    g_items.push_back(it);
    InstallQueue_Show(owner);   // creating the window fills the list from g_items
    if (g_wnd) {
        FillList((int)g_items.size() - 1);
        UpdateButtons();
        SetStatus(L"Added a driver for " + device + L" (" + FileName(infOrFolder) + L").");
    }
    return true;
}
