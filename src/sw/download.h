#pragma once
#include "common.h"

namespace sw {

enum DlState {
    DL_QUEUED, DL_CHECKING, DL_DOWNLOADING, DL_PAUSED, DL_VERIFYING,
    DL_DONE, DL_CACHED, DL_MISMATCH, DL_FAILED, DL_CANCELLED
};
enum InstState { INST_NONE, INST_WAITING, INST_RUNNING, INST_DONE, INST_FAILED };
enum { CTRL_NONE = 0, CTRL_PAUSE = 1, CTRL_CANCEL = 2, CTRL_QUIT = 3 };

struct DlItem {
    // Filled in when queued; not changed by the worker afterwards.
    std::wstring entryId, name, category, version, fileName, destPath, silentArgs, expectedSha, pageUrl;
    int buildIndex = 0;
    std::vector<std::wstring> urls;
    long long expectedSize = 0;

    // Everything below is guarded by the queue lock.
    DlState state = DL_QUEUED;
    std::wstring message, actualSha;
    long long done = 0, total = -1, speed = 0;
    int attempt = 0, urlIndex = 0;
    volatile LONG control = CTRL_NONE;
    bool learned = false;         // hash/size should be written back into the library
    bool learnedApplied = false;
    InstState inst = INST_NONE;
    std::wstring instMsg;
};

// Downloads items one at a time on a background thread, and runs installers on another.
class DownloadQueue {
public:
    DownloadQueue();
    ~DownloadQueue();

    void Lock() { EnterCriticalSection(&cs_); }
    void Unlock() { LeaveCriticalSection(&cs_); }
    void Touch() { InterlockedIncrement(&changes); }

    void Add(DlItem* item);
    void Pause(DlItem* item);
    void Resume(DlItem* item);
    void Cancel(DlItem* item);
    void Retry(DlItem* item);
    void ClearFinished();
    bool AnyActive();
    bool IsInstalling() const { return installing_ != 0; }
    bool StartInstall(const std::vector<DlItem*>& list);
    void Shutdown();

    std::vector<DlItem*> items;  // guarded by Lock()
    volatile LONG changes = 0;

private:
    static DWORD WINAPI WorkerMain(LPVOID p);
    static DWORD WINAPI InstallMain(LPVOID p);
    void WorkerLoop();
    void Process(DlItem* it);
    int DownloadOnce(DlItem* it, const std::wstring& url, const std::wstring& part, std::wstring& err,
                     bool& permanent);
    void SetState(DlItem* it, DlState s, const std::wstring& msg);
    bool SleepAbortable(DlItem* it, DWORD ms);
    void HandleAbort(DlItem* it, const std::wstring& part);
    void EnsureWorker();

    CRITICAL_SECTION cs_;
    HANDLE wake_ = NULL, worker_ = NULL;
    volatile LONG quit_ = 0, installing_ = 0;
    DlItem* current_ = nullptr;
    std::vector<DlItem*> installList_;
};

} // namespace sw
