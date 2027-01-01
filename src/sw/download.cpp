#include "download.h"
#include "http.h"
#include "util.h"
#include <shellapi.h>
#include <objbase.h>
#include "mbedtls/sha256.h"

namespace sw {

DownloadQueue::DownloadQueue() { InitializeCriticalSection(&cs_); }

DownloadQueue::~DownloadQueue() { DeleteCriticalSection(&cs_); }

void DownloadQueue::EnsureWorker()
{
    if (!wake_) wake_ = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!worker_) worker_ = CreateThread(NULL, 0, WorkerMain, this, 0, NULL);
}

void DownloadQueue::Add(DlItem* it)
{
    Lock();
    items.push_back(it);
    Unlock();
    EnsureWorker();
    SetEvent(wake_);
    Touch();
}

static bool IsActive(DlState s)
{
    return s == DL_CHECKING || s == DL_DOWNLOADING || s == DL_VERIFYING;
}

void DownloadQueue::Pause(DlItem* it)
{
    Lock();
    if (it->state == DL_QUEUED) {
        it->state = DL_PAUSED;
        it->message = L"Paused";
    } else if (IsActive(it->state)) {
        it->control = CTRL_PAUSE;
    }
    Unlock();
    Touch();
}

void DownloadQueue::Resume(DlItem* it)
{
    Lock();
    if (it->state == DL_PAUSED) {
        it->state = DL_QUEUED;
        it->message.clear();
    }
    Unlock();
    EnsureWorker();
    SetEvent(wake_);
    Touch();
}

void DownloadQueue::Cancel(DlItem* it)
{
    bool removePart = false;
    Lock();
    if (it->state == DL_QUEUED || it->state == DL_PAUSED) {
        it->state = DL_CANCELLED;
        it->message = L"Cancelled";
        it->done = 0;
        removePart = true;
    } else if (IsActive(it->state)) {
        it->control = CTRL_CANCEL;
    }
    Unlock();
    if (removePart) DeleteFileW((it->destPath + L".part").c_str());
    Touch();
}

void DownloadQueue::Retry(DlItem* it)
{
    Lock();
    if (it->state == DL_FAILED || it->state == DL_CANCELLED || it->state == DL_MISMATCH) {
        it->state = DL_QUEUED;
        it->message.clear();
        it->done = 0;
        it->control = CTRL_NONE;
    }
    Unlock();
    EnsureWorker();
    SetEvent(wake_);
    Touch();
}

void DownloadQueue::ClearFinished()
{
    Lock();
    std::vector<DlItem*> keep;
    for (size_t i = 0; i < items.size(); ++i) {
        DlItem* it = items[i];
        bool finished = it->state == DL_DONE || it->state == DL_CACHED || it->state == DL_CANCELLED;
        bool busy = it == current_ || it->inst == INST_WAITING || it->inst == INST_RUNNING;
        if (finished && !busy) delete it;
        else keep.push_back(it);
    }
    items.swap(keep);
    Unlock();
    Touch();
}

bool DownloadQueue::AnyActive()
{
    Lock();
    bool any = false;
    for (size_t i = 0; i < items.size() && !any; ++i)
        any = items[i]->state == DL_QUEUED || IsActive(items[i]->state);
    Unlock();
    return any;
}

void DownloadQueue::Shutdown()
{
    InterlockedExchange(&quit_, 1);
    Lock();
    if (current_) current_->control = CTRL_QUIT;
    Unlock();
    if (wake_) SetEvent(wake_);
    if (worker_) {
        WaitForSingleObject(worker_, 5000);
        CloseHandle(worker_);
        worker_ = NULL;
    }
}

DWORD WINAPI DownloadQueue::WorkerMain(LPVOID p)
{
    ((DownloadQueue*)p)->WorkerLoop();
    return 0;
}

void DownloadQueue::WorkerLoop()
{
    while (!quit_) {
        DlItem* next = nullptr;
        Lock();
        for (size_t i = 0; i < items.size(); ++i) {
            if (items[i]->state == DL_QUEUED) {
                next = items[i];
                break;
            }
        }
        if (next) {
            next->state = DL_CHECKING;
            next->message.clear();
            next->control = CTRL_NONE;
            next->attempt = 0;
            current_ = next;
        }
        Unlock();
        if (!next) {
            WaitForSingleObject(wake_, INFINITE);
            continue;
        }
        Touch();
        Process(next);
        Lock();
        current_ = nullptr;
        Unlock();
        Touch();
    }
}

void DownloadQueue::SetState(DlItem* it, DlState s, const std::wstring& msg)
{
    Lock();
    it->state = s;
    it->message = msg;
    Unlock();
    Touch();
}

bool DownloadQueue::SleepAbortable(DlItem* it, DWORD ms)
{
    DWORD start = GetTickCount();
    while (GetTickCount() - start < ms) {
        if (it->control != CTRL_NONE || quit_) return false;
        Sleep(100);
    }
    return it->control == CTRL_NONE;
}

void DownloadQueue::HandleAbort(DlItem* it, const std::wstring& part)
{
    Lock();
    LONG c = it->control;
    it->control = CTRL_NONE;
    it->speed = 0;
    if (c == CTRL_CANCEL) {
        it->state = DL_CANCELLED;
        it->message = L"Cancelled";
        it->done = 0;
    } else {
        it->state = DL_PAUSED;
        it->message = L"Paused";
    }
    Unlock();
    if (c == CTRL_CANCEL && !part.empty()) DeleteFileW(part.c_str());
    Touch();
}

struct HashCtx {
    DownloadQueue* q;
    DlItem* it;
};

static bool HashProgress(void* p, long long done)
{
    HashCtx* c = (HashCtx*)p;
    c->q->Lock();
    c->it->done = done;
    c->q->Unlock();
    c->q->Touch();
    return c->it->control == CTRL_NONE;
}

void DownloadQueue::Process(DlItem* it)
{
    std::wstring dir = PathDir(it->destPath);
    if (!EnsureDir(dir)) {
        SetState(it, DL_FAILED, L"Cannot create the folder " + dir);
        return;
    }
    std::wstring part = it->destPath + L".part";

    // Offline cache: a file that is already in the folder with the right hash is not downloaded again.
    long long existing = GetFileSize64(it->destPath);
    if (existing >= 0) {
        Lock();
        it->state = DL_VERIFYING;
        it->message = L"Checking the file already in the folder...";
        it->total = existing;
        it->done = 0;
        Unlock();
        Touch();
        std::wstring hex;
        HashCtx hc = { this, it };
        int r = HashFileSha256(it->destPath, hex, HashProgress, &hc);
        if (r == -2) {
            HandleAbort(it, std::wstring());
            return;
        }
        if (r == 1) {
            if (!it->expectedSha.empty()) {
                if (hex == it->expectedSha) {
                    Lock();
                    it->actualSha = hex;
                    it->done = it->total = existing;
                    it->state = DL_CACHED;
                    it->message = L"Already in folder - SHA-256 OK, not downloaded again";
                    Unlock();
                    Touch();
                    return;
                }
                // Wrong hash: fall through and download a fresh copy.
            } else if (it->expectedSize <= 0 || it->expectedSize == existing) {
                Lock();
                it->actualSha = hex;
                it->done = it->total = existing;
                it->learned = true;
                it->state = DL_CACHED;
                it->message = L"Already in folder, not downloaded again (SHA-256 now saved in library)";
                Unlock();
                Touch();
                return;
            }
        }
    }

    std::wstring err = L"No download address";
    bool ok = false;
    for (size_t u = 0; u < it->urls.size() && !ok; ++u) {
        for (int attempt = 1; attempt <= 3; ++attempt) {
            Lock();
            it->attempt = attempt;
            it->urlIndex = (int)u;
            Unlock();
            bool permanent = false;
            int r = DownloadOnce(it, it->urls[u], part, err, permanent);
            if (r == 1) {
                ok = true;
                break;
            }
            if (r == -2) {
                HandleAbort(it, part);
                return;
            }
            if (permanent || attempt == 3) break;
            DWORD wait = attempt == 1 ? 3000 : 10000;
            Lock();
            it->speed = 0;
            Unlock();
            SetState(it, DL_DOWNLOADING, err + Fmt(L" - retrying in %u s", (unsigned)(wait / 1000)));
            if (!SleepAbortable(it, wait)) {
                HandleAbort(it, part);
                return;
            }
        }
    }
    if (!ok) {
        Lock();
        it->speed = 0;
        Unlock();
        SetState(it, DL_FAILED, err);
        return;
    }

    SetState(it, DL_VERIFYING, L"Verifying...");
    if (!MoveFileExW(part.c_str(), it->destPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
        SetState(it, DL_FAILED, L"Could not save the file: " + LastErrorText(GetLastError()));
        return;
    }
    Lock();
    std::wstring got = it->actualSha;
    long long size = it->done;
    it->speed = 0;
    Unlock();
    if (!it->expectedSha.empty()) {
        if (got == it->expectedSha)
            SetState(it, DL_DONE, L"Downloaded - SHA-256 verified");
        else
            SetState(it, DL_MISMATCH, L"SHA-256 MISMATCH - corrupt download, or the publisher changed the file");
    } else if (it->expectedSize > 0 && size != it->expectedSize) {
        SetState(it, DL_MISMATCH, L"Size differs from the library (expected " + FormatSize(it->expectedSize) +
                                      L", got " + FormatSize(size) + L")");
    } else {
        Lock();
        it->learned = true;
        Unlock();
        SetState(it, DL_DONE, L"Downloaded - SHA-256 saved in library");
    }
}

static bool TruncateFile(HANDLE f)
{
    LARGE_INTEGER z;
    z.QuadPart = 0;
    return SetFilePointerEx(f, z, NULL, FILE_BEGIN) && SetEndOfFile(f);
}

namespace {
struct FileGuard {
    HANDLE h;
    ~FileGuard() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
};
struct ShaGuard {
    mbedtls_sha256_context c;
    ShaGuard() { Reset(); }
    ~ShaGuard() { mbedtls_sha256_free(&c); }
    void Reset()
    {
        mbedtls_sha256_init(&c);
        mbedtls_sha256_starts(&c, 0);
    }
    void Restart()
    {
        mbedtls_sha256_free(&c);
        Reset();
    }
};
}  // namespace

// Returns 1 on success, -1 on failure (err set), -2 if paused/cancelled.
int DownloadQueue::DownloadOnce(DlItem* it, const std::wstring& url, const std::wstring& part, std::wstring& err,
                                bool& permanent)
{
    FileGuard f = { CreateFileW(part.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL, NULL) };
    if (f.h == INVALID_HANDLE_VALUE) {
        err = L"Cannot write the file: " + LastErrorText(GetLastError());
        permanent = true;
        return -1;
    }
    std::vector<char> buf(64 * 1024);
    ShaGuard sha;
    long long have = 0;

    SetState(it, DL_DOWNLOADING, L"Connecting...");
    // Hash what an earlier (paused or interrupted) attempt already saved, so the
    // final hash covers the whole file.
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(f.h, &buf[0], (DWORD)buf.size(), &got, NULL) || got == 0) break;
        mbedtls_sha256_update(&sha.c, (const unsigned char*)&buf[0], got);
        have += got;
        if (it->control != CTRL_NONE) return -2;
    }

    HttpStream http;
    if (!http.Open(WideToUtf8(Trim(url)), have, &it->control)) {
        err = http.error;
        permanent = http.permanent;
        return http.aborted ? -2 : -1;
    }
    if (http.status == 416) {
        TruncateFile(f.h);
        err = L"The server could not resume the download, starting again";
        return -1;
    }
    if (http.status == 200) {
        if (have > 0) {
            TruncateFile(f.h);
            sha.Restart();
            have = 0;
        }
    } else if (http.status == 206) {
        if (http.rangeStart != have) {
            TruncateFile(f.h);
            err = L"The server sent the wrong part of the file, starting again";
            return -1;
        }
    } else {
        int s = http.status;
        if (s == 404) err = L"File not found on the server (HTTP 404) - the link may be out of date";
        else if (s == 403) err = L"The server refused the download (HTTP 403)";
        else err = Fmt(L"The server returned HTTP %d", s);
        permanent = s >= 400 && s < 500 && s != 408 && s != 429;
        return -1;
    }
    LARGE_INTEGER pos;
    pos.QuadPart = have;
    SetFilePointerEx(f.h, pos, NULL, FILE_BEGIN);

    long long total = http.totalLength >= 0 ? http.totalLength : (http.contentLength >= 0 ? have + http.contentLength : -1);
    Lock();
    it->done = have;
    it->total = total;
    it->speed = 0;
    it->message.clear();
    Unlock();
    Touch();

    DWORD lastTick = GetTickCount();
    long long lastBytes = have;
    for (;;) {
        int n = http.Read(&buf[0], (int)buf.size());
        if (n == 0) break;
        if (n < 0) {
            err = http.error;
            return n == -2 ? -2 : -1;
        }
        DWORD wr = 0;
        if (!WriteFile(f.h, &buf[0], (DWORD)n, &wr, NULL) || wr != (DWORD)n) {
            err = L"Writing the file failed: " + LastErrorText(GetLastError());
            permanent = true;
            return -1;
        }
        mbedtls_sha256_update(&sha.c, (const unsigned char*)&buf[0], (size_t)n);
        have += n;
        DWORD now = GetTickCount();
        Lock();
        it->done = have;
        if (now - lastTick >= 1000) {
            it->speed = (have - lastBytes) * 1000 / (long long)(now - lastTick);
            lastTick = now;
            lastBytes = have;
        }
        Unlock();
        Touch();
    }
    if (total >= 0 && have < total) {
        err = L"The connection closed before the download finished";
        return -1;
    }
    unsigned char out[32];
    mbedtls_sha256_finish(&sha.c, out);
    FlushFileBuffers(f.h);
    Lock();
    it->actualSha = BytesToHex(out, 32);
    it->done = have;
    it->total = have;
    Unlock();
    return 1;
}

// ---------------------------------------------------------------- installers

static bool RunInstaller(const std::wstring& path, const std::wstring& args, std::wstring& msg)
{
    std::wstring ext = PathExt(path);
    std::wstring file, params;
    if (ext == L".msi") {
        file = L"msiexec.exe";
        params = L"/i \"" + path + L"\"";
        if (!args.empty()) params += L" " + args;
    } else if (ext == L".msu") {
        file = L"wusa.exe";
        params = L"\"" + path + L"\"";
        if (!args.empty()) params += L" " + args;
    } else if (ext == L".exe" || ext == L".bat" || ext == L".cmd") {
        file = path;
        params = args;
    } else {
        msg = L"Not an installer (.exe / .msi / .msu) - skipped";
        return false;
    }
    if (!FileExists(path)) {
        msg = L"File is missing - download it again";
        return false;
    }
    std::wstring dir = PathDir(path);
    SHELLEXECUTEINFOW sei;
    ZeroMemory(&sei, sizeof sei);
    sei.cbSize = sizeof sei;
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    sei.lpFile = file.c_str();
    sei.lpParameters = params.empty() ? NULL : params.c_str();
    sei.lpDirectory = dir.c_str();
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei)) {
        DWORD e = GetLastError();
        msg = e == ERROR_CANCELLED ? L"Not installed - the administrator prompt was declined"
                                   : L"Could not start the installer: " + LastErrorText(e);
        return false;
    }
    if (!sei.hProcess) {
        msg = L"Installer started";
        return true;
    }
    WaitForSingleObject(sei.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(sei.hProcess, &code);
    CloseHandle(sei.hProcess);
    if (code == 0) {
        msg = L"Installed";
        return true;
    }
    if (code == 3010 || code == 1641) {
        msg = L"Installed - restart Windows to finish";
        return true;
    }
    msg = Fmt(L"Installer finished with error code %lu", (unsigned long)code);
    return false;
}

bool DownloadQueue::StartInstall(const std::vector<DlItem*>& list)
{
    if (installing_) return false;
    Lock();
    installList_ = list;
    for (size_t i = 0; i < list.size(); ++i) {
        list[i]->inst = INST_WAITING;
        list[i]->instMsg = L"Waiting to install";
    }
    Unlock();
    InterlockedExchange(&installing_, 1);
    HANDLE t = CreateThread(NULL, 0, InstallMain, this, 0, NULL);
    if (!t) {
        InterlockedExchange(&installing_, 0);
        return false;
    }
    CloseHandle(t);
    Touch();
    return true;
}

DWORD WINAPI DownloadQueue::InstallMain(LPVOID p)
{
    DownloadQueue* q = (DownloadQueue*)p;
    CoInitialize(NULL);
    q->Lock();
    std::vector<DlItem*> list = q->installList_;
    q->Unlock();
    for (size_t i = 0; i < list.size() && !q->quit_; ++i) {
        DlItem* it = list[i];
        q->Lock();
        it->inst = INST_RUNNING;
        it->instMsg = L"Installing...";
        std::wstring path = it->destPath, args = it->silentArgs;
        q->Unlock();
        q->Touch();
        std::wstring msg;
        bool ok = RunInstaller(path, args, msg);
        q->Lock();
        it->inst = ok ? INST_DONE : INST_FAILED;
        it->instMsg = msg;
        q->Unlock();
        q->Touch();
    }
    q->Lock();
    q->installList_.clear();
    q->Unlock();
    CoUninitialize();
    InterlockedExchange(&q->installing_, 0);
    q->Touch();
    return 0;
}

} // namespace sw
