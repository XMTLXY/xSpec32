// storage.cpp - the "Device List" folder next to the exe: folders, device files, categories.

#include <algorithm>
#include <string.h>
#include "storage.h"
#include "json_writer.h"
#include "wmi_collect.h"
#include "software.h"
#include "util.h"

const wchar_t* const kDefaultFolders[3] = { L"Laptops", L"Desktops", L"Other" };

namespace {

bool LessNoCase(const std::wstring& a, const std::wstring& b)
{
    return lstrcmpiW(a.c_str(), b.c_str()) < 0;
}

std::wstring TxtPathFor(const std::wstring& jsonPath)
{
    return jsonPath.substr(0, jsonPath.size() - 5) + L".txt";
}

bool HasExtension(const std::wstring& file, const wchar_t* ext)
{
    size_t n = lstrlenW(ext);
    return file.size() > n && lstrcmpiW(file.c_str() + file.size() - n, ext) == 0;
}

// Plain-text copy of a device for people without a JSON viewer.
std::wstring DeviceToText(const std::wstring& name, const DeviceInfo& d)
{
    const wchar_t* nl = L"\r\n";
    std::wstring o = std::wstring(APP_NAME) + L" - " + name + nl;
    o += std::wstring(o.size() - 2, L'=') + nl + nl;
    o += L"Category:    " + d.category + nl;
    o += L"Nickname:    " + (d.nickname.empty() ? std::wstring(L"(none)") : d.nickname) + nl;
    o += L"Hostname:    " + d.hostname + nl;
    o += L"Scan date:   " + d.scanDate + nl;
    o += L"App version: " + d.appVersion + nl;

    for (size_t s = 0; s < d.sections.size(); ++s) {
        const SpecSection& sec = d.sections[s];
        for (size_t i = 0; i < sec.items.size(); ++i) {
            const SpecItem& it = sec.items[i];
            o += nl;
            o += L"[" + sec.name;
            if (sec.items.size() > 1) o += L" " + UIntToStr(i + 1);
            o += L"]";
            o += nl;
            size_t width = 0;
            for (size_t k = 0; k < it.keys.size(); ++k) width = std::max(width, it.keys[k].size());
            for (size_t k = 0; k < it.keys.size(); ++k) {
                o += L"  " + it.keys[k] + L":" + std::wstring(width - it.keys[k].size() + 1, L' ');
                o += it.values[k];
                o += nl;
            }
        }
    }

    std::vector<SoftwareLine> software;
    if (Software_List(d.software, &software) && !software.empty()) {
        o += nl;
        o += L"[Software]";
        o += nl;
        std::wstring category;
        for (size_t i = 0; i < software.size(); ++i) {
            if (i == 0 || software[i].category != category) {
                category = software[i].category;
                o += L"  " + category + L":" + nl;
            }
            o += L"    " + software[i].name;
            if (!software[i].version.empty()) o += L" (" + software[i].version + L")";
            o += nl;
        }
    }
    return o;
}

bool IsDotDir(const wchar_t* n)
{
    return n[0] == L'.' && (n[1] == 0 || (n[1] == L'.' && n[2] == 0));
}

// Removes a notes folder: its .txt (and leftover .tmp) files and note folders, then the folder itself.
bool DeleteNotesDir(const std::wstring& path, std::wstring* err)
{
    if (!DirExists(path)) return true;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((path + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::wstring n = fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                std::wstring e;
                if (!IsDotDir(fd.cFileName)) DeleteNotesDir(path + L"\\" + n, &e);   // a note folder
                continue;
            }
            if (HasExtension(n, L".txt") || HasExtension(n, L".tmp")) DeleteFileW((path + L"\\" + n).c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    if (!RemoveDirectoryW(path.c_str())) {
        *err = L"Couldn't delete the notes folder\n" + path + L"\n\n" + ErrorText(GetLastError());
        return false;
    }
    return true;
}

// Text files from anywhere: UTF-8 (with or without BOM), UTF-16 (Notepad's "Unicode"), else ANSI.
std::wstring DecodeText(const std::string& raw)
{
    if (raw.size() >= 2 && (unsigned char)raw[0] == 0xFF && (unsigned char)raw[1] == 0xFE) {
        std::wstring w((raw.size() - 2) / 2, L'\0');
        if (!w.empty()) memcpy(&w[0], raw.data() + 2, w.size() * 2);
        return w;
    }
    size_t skip = raw.size() >= 3 && raw.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
    const char* p = raw.data() + skip;
    int n = (int)(raw.size() - skip);
    if (n <= 0) return std::wstring();
    UINT cp = CP_UTF8;
    int len = MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, p, n, NULL, 0);
    if (len <= 0) {
        cp = CP_ACP;
        len = MultiByteToWideChar(cp, 0, p, n, NULL, 0);
    }
    if (len <= 0) return std::wstring();
    std::wstring w(len, L'\0');
    MultiByteToWideChar(cp, cp == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0, p, n, &w[0], len);
    return w;
}

std::wstring NotePath(const std::wstring& folder, const std::wstring& name, const std::wstring& note)
{
    return NotesFolder(folder, name) + L"\\" + note + L".txt";
}

bool CreateDir(const std::wstring& path, std::wstring* err)
{
    if (DirExists(path)) return true;
    if (CreateDirectoryW(path.c_str(), NULL)) return true;
    DWORD e = GetLastError();
    if (e == ERROR_ALREADY_EXISTS && DirExists(path)) return true;
    *err = L"Couldn't create the folder\n" + path + L"\n\n" + ErrorText(e);
    return false;
}

} // namespace

std::wstring DeviceListRoot()
{
    return GetAppRoot() + L"\\Device List";
}

std::wstring DriversFolder()
{
    return GetAppRoot() + L"\\Drivers";
}

void EnsureDriversFolder()
{
    std::wstring err;
    CreateDir(DriversFolder(), &err);   // best effort: fine to fail on a read-only drive
}

std::wstring FolderPath(const std::wstring& folder)
{
    return DeviceListRoot() + L"\\" + folder;
}

std::wstring DeviceJsonPath(const std::wstring& folder, const std::wstring& name)
{
    return FolderPath(folder) + L"\\" + name + L".json";
}

bool EnsureDeviceList(std::wstring* err)
{
    if (!CreateDir(DeviceListRoot(), err)) return false;
    for (int i = 0; i < 3; ++i)
        if (!CreateDir(FolderPath(kDefaultFolders[i]), err)) return false;
    return true;
}

bool EnsureFolder(const std::wstring& folder, std::wstring* err)
{
    return CreateDir(DeviceListRoot(), err) && CreateDir(FolderPath(folder), err);
}

bool IsDefaultFolder(const std::wstring& folder)
{
    for (int i = 0; i < 3; ++i)
        if (EqualNoCase(folder, kDefaultFolders[i])) return true;
    return false;
}

std::vector<std::wstring> ListFolders()
{
    std::vector<std::wstring> others;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((DeviceListRoot() + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            if (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
            std::wstring n = fd.cFileName;
            if (n == L"." || n == L".." || IsDefaultFolder(n)) continue;
            if (n[0] == L'_') continue;   // xSpec32's own folders, e.g. "_logs"
            others.push_back(n);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::sort(others.begin(), others.end(), LessNoCase);

    std::vector<std::wstring> all(kDefaultFolders, kDefaultFolders + 3);
    all.insert(all.end(), others.begin(), others.end());
    return all;
}

std::vector<std::wstring> ListDevices(const std::wstring& folder)
{
    std::vector<std::wstring> out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((FolderPath(folder) + L"\\*.json").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            std::wstring n = fd.cFileName;
            if (!HasExtension(n, L".json")) continue;
            out.push_back(n.substr(0, n.size() - 5));
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::sort(out.begin(), out.end(), LessNoCase);
    return out;
}

std::wstring FindDeviceFolder(const std::wstring& name)
{
    std::vector<std::wstring> folders = ListFolders();
    for (size_t i = 0; i < folders.size(); ++i)
        if (FileExists(DeviceJsonPath(folders[i], name))) return folders[i];
    return std::wstring();
}

std::wstring SanitizeFileName(const std::wstring& name)
{
    std::wstring in = Trim(name), out;
    for (size_t i = 0; i < in.size(); ++i) {
        wchar_t c = in[i];
        out += (c < 32 || wcschr(L"<>:\"/\\|?*", c)) ? L'_' : c;
    }
    if (out.size() > 80) out.resize(80);
    while (!out.empty() && (out[out.size() - 1] == L'.' || out[out.size() - 1] == L' '))
        out.erase(out.size() - 1);
    out = Trim(out);
    if (out.empty()) return L"Unknown";

    // Reserved DOS device names can't be used, even with an extension.
    static const wchar_t* const kReserved[] = {
        L"CON", L"PRN", L"AUX", L"NUL",
        L"COM1", L"COM2", L"COM3", L"COM4", L"COM5", L"COM6", L"COM7", L"COM8", L"COM9",
        L"LPT1", L"LPT2", L"LPT3", L"LPT4", L"LPT5", L"LPT6", L"LPT7", L"LPT8", L"LPT9"
    };
    std::wstring stem = Trim(out.substr(0, out.find(L'.')));
    for (size_t i = 0; i < sizeof(kReserved) / sizeof(kReserved[0]); ++i)
        if (EqualNoCase(stem, kReserved[i])) return L"_" + out;
    return out;
}

std::wstring MakeDatedName(const std::wstring& name)
{
    std::wstring base = name + L"_" + TodayDate();
    std::wstring candidate = base;
    for (unsigned n = 2; !FindDeviceFolder(candidate).empty(); ++n)
        candidate = base + L"_" + UIntToStr(n);
    return candidate;
}

std::wstring SuggestCategory(const std::vector<int>& chassisTypes, bool hasBattery, std::wstring* reason)
{
    static const int kLaptop[]  = { 8, 9, 10, 11, 14, 30, 31, 32 };
    static const int kDesktop[] = { 3, 4, 5, 6, 7, 13, 15, 16, 24, 34, 35, 36 };

    for (size_t i = 0; i < chassisTypes.size(); ++i)
        for (size_t j = 0; j < sizeof(kLaptop) / sizeof(kLaptop[0]); ++j)
            if (chassisTypes[i] == kLaptop[j]) {
                *reason = L"chassis type: " + ChassisTypeName(chassisTypes[i]);
                return L"Laptops";
            }
    for (size_t i = 0; i < chassisTypes.size(); ++i)
        for (size_t j = 0; j < sizeof(kDesktop) / sizeof(kDesktop[0]); ++j)
            if (chassisTypes[i] == kDesktop[j]) {
                *reason = L"chassis type: " + ChassisTypeName(chassisTypes[i]);
                return L"Desktops";
            }
    if (hasBattery) {
        *reason = L"a battery was detected";
        return L"Laptops";
    }
    *reason = chassisTypes.empty() ? L"chassis type unknown, no battery"
                                   : L"chassis type: " + ChassisTypeName(chassisTypes[0]);
    return L"Other";
}

bool WriteDevice(const std::wstring& folder, const std::wstring& name, const DeviceInfo& d,
                 bool writeTxt, std::wstring* err)
{
    std::wstring jsonPath = DeviceJsonPath(folder, name);
    std::wstring txtPath = TxtPathFor(jsonPath);
    std::wstring e;

    if (!WriteFileAll(jsonPath, WideToUtf8(DeviceToJson(d)), &e)) {
        *err = L"Couldn't write\n" + jsonPath + L"\n\n" + e;
        return false;
    }
    if (writeTxt) {
        std::string txt = "\xEF\xBB\xBF" + WideToUtf8(DeviceToText(name, d));   // BOM so Notepad reads UTF-8
        if (!WriteFileAll(txtPath, txt, &e)) {
            *err = L"Saved the JSON file, but couldn't write\n" + txtPath + L"\n\n" + e;
            return false;
        }
    } else if (FileExists(txtPath)) {
        DeleteFileW(txtPath.c_str());   // don't leave a stale copy behind
    }
    return true;
}

bool LoadDevice(const std::wstring& folder, const std::wstring& name, DeviceInfo* d, std::wstring* err)
{
    std::string raw;
    if (!ReadFileAll(DeviceJsonPath(folder, name), &raw, err)) return false;
    if (raw.size() >= 3 && raw.compare(0, 3, "\xEF\xBB\xBF") == 0) raw.erase(0, 3);
    return DeviceFromJson(Utf8ToWide(raw), d, err);
}

bool DeleteDevice(const std::wstring& folder, const std::wstring& name, std::wstring* err)
{
    std::wstring jsonPath = DeviceJsonPath(folder, name);
    if (!DeleteFileW(jsonPath.c_str())) {
        DWORD e = GetLastError();
        if (e != ERROR_FILE_NOT_FOUND) {
            *err = L"Couldn't delete\n" + jsonPath + L"\n\n" + ErrorText(e);
            return false;
        }
    }
    DeleteFileW(TxtPathFor(jsonPath).c_str());
    return DeleteNotesDir(NotesFolder(folder, name), err);
}

bool MoveDevice(const std::wstring& fromFolder, const std::wstring& name,
                const std::wstring& toFolder, const std::wstring& newName, std::wstring* err)
{
    std::wstring src = DeviceJsonPath(fromFolder, name);
    std::wstring dst = DeviceJsonPath(toFolder, newName);
    if (src == dst) return true;

    bool caseOnly = EqualNoCase(src, dst);   // same file, different capitalisation
    if (!caseOnly && FileExists(dst)) {
        *err = L"A device named \"" + newName + L"\" already exists in \"" + toFolder + L"\".";
        return false;
    }

    std::wstring srcTxt = TxtPathFor(src), dstTxt = TxtPathFor(dst);
    bool hadTxt = FileExists(srcTxt);

    DeviceInfo d;
    std::wstring loadErr;
    if (!LoadDevice(fromFolder, name, &d, &loadErr)) {
        // Unreadable file: move it as-is rather than refusing.
        if (!MoveFileW(src.c_str(), dst.c_str())) {
            *err = L"Couldn't move\n" + src + L"\n\n" + ErrorText(GetLastError());
            return false;
        }
        if (hadTxt) MoveFileW(srcTxt.c_str(), dstTxt.c_str());
        return MoveNotes(fromFolder, name, toFolder, newName, err);
    }

    d.category = toFolder;
    if (newName != name) d.nickname = newName;

    if (caseOnly) {
        if (!MoveFileW(src.c_str(), dst.c_str())) {
            *err = L"Couldn't rename\n" + src + L"\n\n" + ErrorText(GetLastError());
            return false;
        }
        if (hadTxt) MoveFileW(srcTxt.c_str(), dstTxt.c_str());
        if (!WriteDevice(toFolder, newName, d, hadTxt, err)) return false;
        return MoveNotes(fromFolder, name, toFolder, newName, err);
    }

    if (!WriteDevice(toFolder, newName, d, hadTxt, err)) return false;
    if (!DeleteFileW(src.c_str())) {
        *err = L"The device was copied to \"" + toFolder + L"\", but the original couldn't be removed:\n" +
               src + L"\n\n" + ErrorText(GetLastError());
        return false;
    }
    if (hadTxt) DeleteFileW(srcTxt.c_str());
    return MoveNotes(fromFolder, name, toFolder, newName, err);
}

std::wstring NotesFolder(const std::wstring& folder, const std::wstring& name)
{
    return FolderPath(folder) + L"\\" + name + L" notes";
}

std::vector<std::wstring> ListNotes(const std::wstring& folder, const std::wstring& name, const std::wstring& noteFolder)
{
    std::vector<std::wstring> out;
    std::wstring dir = NotesFolder(folder, name);
    if (!noteFolder.empty()) dir += L"\\" + noteFolder;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*.txt").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            std::wstring n = fd.cFileName;
            if (HasExtension(n, L".txt")) out.push_back(n.substr(0, n.size() - 4));
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::sort(out.begin(), out.end(), LessNoCase);
    return out;
}

std::vector<std::wstring> ListNoteFolders(const std::wstring& folder, const std::wstring& name)
{
    std::vector<std::wstring> out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((NotesFolder(folder, name) + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !IsDotDir(fd.cFileName) &&
                !(fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)))
                out.push_back(fd.cFileName);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::sort(out.begin(), out.end(), LessNoCase);
    return out;
}

size_t CountNotes(const std::wstring& folder, const std::wstring& name)
{
    size_t n = ListNotes(folder, name, L"").size();
    std::vector<std::wstring> subs = ListNoteFolders(folder, name);
    for (size_t i = 0; i < subs.size(); ++i) n += ListNotes(folder, name, subs[i]).size();
    return n;
}

std::wstring NoteFolderOf(const std::wstring& note)
{
    size_t p = note.find(L'\\');
    return p == std::wstring::npos ? std::wstring() : note.substr(0, p);
}

std::wstring NoteTitleOf(const std::wstring& note)
{
    size_t p = note.find(L'\\');
    return p == std::wstring::npos ? note : note.substr(p + 1);
}

bool CreateNoteFolder(const std::wstring& folder, const std::wstring& name, const std::wstring& noteFolder,
                      std::wstring* err)
{
    std::wstring dir = NotesFolder(folder, name);
    if (!CreateDir(dir, err)) return false;
    dir += L"\\" + noteFolder;
    if (DirExists(dir)) {
        *err = L"There is already a folder called \"" + noteFolder + L"\".";
        return false;
    }
    return CreateDir(dir, err);
}

bool RenameNoteFolder(const std::wstring& folder, const std::wstring& name, const std::wstring& oldName,
                      const std::wstring& newName, std::wstring* err)
{
    std::wstring base = NotesFolder(folder, name);
    std::wstring src = base + L"\\" + oldName, dst = base + L"\\" + newName;
    if (src == dst) return true;
    if (!EqualNoCase(oldName, newName) && DirExists(dst)) {
        *err = L"There is already a folder called \"" + newName + L"\".";
        return false;
    }
    if (!MoveFileW(src.c_str(), dst.c_str())) {
        *err = L"Couldn't rename\n" + src + L"\n\n" + ErrorText(GetLastError());
        return false;
    }
    return true;
}

bool DeleteNoteFolder(const std::wstring& folder, const std::wstring& name, const std::wstring& noteFolder,
                      std::wstring* err)
{
    std::wstring dir = NotesFolder(folder, name) + L"\\" + noteFolder;
    if (!DeleteNotesDir(dir, err)) {
        if (DirExists(dir))
            *err += L"\n\nIt may contain files that aren't notes. Check it in Explorer (Notes Folder).";
        return false;
    }
    RemoveDirectoryW(NotesFolder(folder, name).c_str());   // only succeeds once it's empty
    return true;
}

bool ReadNote(const std::wstring& folder, const std::wstring& name, const std::wstring& note,
               std::wstring* text, std::wstring* err)
{
    std::string raw;
    if (!ReadFileAll(NotePath(folder, name, note), &raw, err)) return false;
    *text = DecodeText(raw);
    return true;
}

bool WriteNote(const std::wstring& folder, const std::wstring& name, const std::wstring& note,
                const std::wstring& oldNote, const std::wstring& text, std::wstring* err)
{
    std::wstring dir = NotesFolder(folder, name);
    if (!CreateDir(dir, err)) return false;
    std::wstring sub = NoteFolderOf(note);
    if (!sub.empty() && !CreateDir(dir + L"\\" + sub, err)) return false;
    bool rename = !oldNote.empty() && oldNote != note;
    std::wstring path = NotePath(folder, name, note);
    if (rename && !EqualNoCase(oldNote, note) && FileExists(path)) {
        *err = L"There is already a note called \"" + NoteTitleOf(note) + L"\"" +
               (sub.empty() ? std::wstring() : L" in \"" + sub + L"\"") + L".";
        return false;
    }
    // CRLF line endings and a BOM so Notepad on every Windows shows it properly.
    std::wstring crlf;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'\r') continue;
        if (text[i] == L'\n') crlf += L'\r';
        crlf += text[i];
    }
    if (rename) {
        std::wstring oldPath = NotePath(folder, name, oldNote);
        if (!MoveFileW(oldPath.c_str(), path.c_str()) && FileExists(oldPath)) {
            *err = L"Couldn't rename\n" + oldPath + L"\n\n" + ErrorText(GetLastError());
            return false;
        }
    }
    std::wstring e;
    if (!WriteFileAll(path, "\xEF\xBB\xBF" + WideToUtf8(crlf), &e)) {
        *err = L"Couldn't save\n" + path + L"\n\n" + e;
        return false;
    }
    return true;
}

bool DeleteNote(const std::wstring& folder, const std::wstring& name, const std::wstring& note, std::wstring* err)
{
    std::wstring path = NotePath(folder, name, note);
    if (!DeleteFileW(path.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND) {
        *err = L"Couldn't delete\n" + path + L"\n\n" + ErrorText(GetLastError());
        return false;
    }
    RemoveDirectoryW(NotesFolder(folder, name).c_str());   // only succeeds once it's empty
    return true;
}

void CopyNotes(const std::wstring& fromFolder, const std::wstring& fromName,
                const std::wstring& toFolder, const std::wstring& toName)
{
    if (!DirExists(NotesFolder(fromFolder, fromName))) return;
    std::wstring e;
    if (!CreateDir(NotesFolder(toFolder, toName), &e)) return;
    std::vector<std::wstring> subs = ListNoteFolders(fromFolder, fromName);
    subs.insert(subs.begin(), std::wstring());   // "" = the notes that aren't in a folder
    for (size_t s = 0; s < subs.size(); ++s) {
        if (!subs[s].empty() && !CreateDir(NotesFolder(toFolder, toName) + L"\\" + subs[s], &e)) continue;
        std::wstring prefix = subs[s].empty() ? std::wstring() : subs[s] + L"\\";
        std::vector<std::wstring> notes = ListNotes(fromFolder, fromName, subs[s]);
        for (size_t i = 0; i < notes.size(); ++i)
            CopyFileW(NotePath(fromFolder, fromName, prefix + notes[i]).c_str(),
                      NotePath(toFolder, toName, prefix + notes[i]).c_str(), TRUE);
    }
}

bool MoveNotes(const std::wstring& fromFolder, const std::wstring& fromName,
                const std::wstring& toFolder, const std::wstring& toName, std::wstring* err)
{
    std::wstring src = NotesFolder(fromFolder, fromName), dst = NotesFolder(toFolder, toName);
    if (src == dst || !DirExists(src)) return true;
    if (!MoveFileW(src.c_str(), dst.c_str())) {
        *err = L"The device was moved, but its notes couldn't be:\n" + src + L"\n\n" + ErrorText(GetLastError());
        return false;
    }
    return true;
}

bool IsRealHardwareId(const std::wstring& id)
{
    // Upper-case, without separators, for the checks below.
    std::wstring s;
    for (size_t i = 0; i < id.size(); ++i)
        if (id[i] != L'-' && id[i] != L' ' && id[i] != L'.' && id[i] != L'{' && id[i] != L'}') s += id[i];
    if (s.size() < 4) return false;
    CharUpperBuffW(&s[0], (DWORD)s.size());

    bool allSame = true;
    for (size_t i = 1; i < s.size(); ++i)
        if (s[i] != s[0]) allSame = false;
    if (allSame) return false;   // 00000000..., FFFFFFFF...

    static const wchar_t* const kJunk[] = {
        L"TOBEFILLED", L"FILLEDBY", L"OEM", L"DEFAULTSTRING", L"NOTSPECIFIED", L"NOTAPPLICABLE",
        L"NOTAVAILABLE", L"SYSTEMSERIAL", L"BASEBOARDSERIAL", L"CHASSISSERIAL", L"SERIALNUMBER",
        L"NONE", L"N/A", L"INVALID", L"UNKNOWN", L"EMPTY", L"0123456789", L"123456789",
        L"03000200040005000006000700080009",   // the placeholder UUID many boards ship with
    };
    for (size_t i = 0; i < sizeof(kJunk) / sizeof(kJunk[0]); ++i)
        if (s.find(kJunk[i]) != std::wstring::npos) return false;
    return true;
}

namespace {

std::wstring SavedHostname(const DeviceInfo& d)
{
    std::wstring h = Trim(d.hostname);
    if (!h.empty()) return h;
    for (size_t s = 0; s < d.sections.size(); ++s) {   // very old files only had it in the specs
        if (d.sections[s].name != L"System" || d.sections[s].items.empty()) continue;
        const SpecItem& it = d.sections[s].items[0];
        for (size_t k = 0; k < it.keys.size(); ++k)
            if (it.keys[k] == L"Hostname") return Trim(it.values[k]);
    }
    return std::wstring();
}

// 1 = same, 0 = different, -1 = can't tell (missing or placeholder on either side).
int CompareId(const std::wstring& a, const std::wstring& b)
{
    if (!IsRealHardwareId(a) || !IsRealHardwareId(b)) return -1;
    return EqualNoCase(Trim(a), Trim(b)) ? 1 : 0;
}

} // namespace

int PcMatchScore(const DeviceInfo& pc, const DeviceInfo& saved)
{
    // The first ID both sides really have decides: a mismatch means a different PC, even with
    // the same computer name (two PCs of the same model can't share a UUID or Service Tag).
    int c = CompareId(pc.systemUuid, saved.systemUuid);
    if (c >= 0) return c ? 3 : 0;
    c = CompareId(pc.biosSerial, saved.biosSerial);
    if (c >= 0) return c ? 3 : 0;
    c = CompareId(pc.boardSerial, saved.boardSerial);
    if (c >= 0) return c ? 2 : 0;

    // No usable hardware ID (e.g. a device saved by an older version): the computer name.
    std::wstring a = Trim(pc.hostname), b = SavedHostname(saved);
    if (a.empty() || EqualNoCase(a, L"Unknown")) return 0;
    return EqualNoCase(a, b) ? 1 : 0;
}

int SameInstall(const DeviceInfo& pc, const DeviceInfo& saved)
{
    return CompareId(pc.installId, saved.installId);
}

bool SameMachine(const DeviceInfo& a, const DeviceInfo& b)
{
    return PcMatchScore(a, b) >= 2;   // the hardware ID matches (the computer name alone isn't enough)
}

std::wstring DefaultMachineName(const DeviceInfo& d)
{
    for (size_t s = 0; s < d.sections.size(); ++s) {
        if (d.sections[s].name != L"System" || d.sections[s].items.empty()) continue;
        const SpecItem& it = d.sections[s].items[0];
        for (size_t k = 0; k < it.keys.size(); ++k)
            if (it.keys[k] == L"Model") {
                std::wstring m = Trim(it.values[k]);
                if (!m.empty() && !EqualNoCase(m, L"Unknown")) return m;
            }
    }
    return std::wstring();
}

bool SetMachineName(const std::wstring& folder, const std::wstring& name, const std::wstring& machineName,
                    std::wstring* err)
{
    DeviceInfo d;
    if (!LoadDevice(folder, name, &d, err)) return false;
    d.machineName = Trim(machineName);
    bool hasTxt = FileExists(TxtPathFor(DeviceJsonPath(folder, name)));
    return WriteDevice(folder, name, d, hasTxt, err);
}

bool FindDeviceForPc(const DeviceInfo& pc, DeviceRef* out)
{
    int bestScore = 0;
    std::wstring bestDate;
    std::vector<std::wstring> folders = ListFolders();
    for (size_t f = 0; f < folders.size(); ++f) {
        std::vector<std::wstring> names = ListDevices(folders[f]);
        for (size_t n = 0; n < names.size(); ++n) {
            DeviceInfo d;
            std::wstring err;
            if (!LoadDevice(folders[f], names[n], &d, &err)) continue;
            int hw = PcMatchScore(pc, d);
            if (hw == 0) continue;
            // Same PC: prefer this Windows install. Another install of a dual-boot PC isn't this
            // PC's device; an older file without an install ID can't tell, so the computer name helps.
            int install = SameInstall(pc, d);
            if (install == 0) continue;
            int score = hw * 10;
            if (install == 1) score += 5;
            else if (EqualNoCase(Trim(pc.hostname), SavedHostname(d))) score += 2;
            if (score > bestScore || (score == bestScore && d.scanDate > bestDate)) {
                bestScore = score;
                bestDate = d.scanDate;
                out->folder = folders[f];
                out->name = names[n];
            }
        }
    }
    return bestScore > 0;
}

bool UpdateDeviceSpecs(const std::wstring& folder, const std::wstring& name, const DeviceInfo& scan,
                       std::wstring* err)
{
    DeviceInfo old;
    if (!LoadDevice(folder, name, &old, err)) {
        *err = L"The saved device couldn't be read, so it wasn't changed.\n\n" + *err;
        return false;
    }
    DeviceInfo d = scan;
    d.category = folder;
    d.nickname = old.nickname;
    d.machineName = old.machineName;
    d.software = old.software;
    bool hasTxt = FileExists(TxtPathFor(DeviceJsonPath(folder, name)));
    return WriteDevice(folder, name, d, hasTxt, err);   // same file name, so the notes stay with it
}

bool CreateFolder(const std::wstring& folder, std::wstring* err)
{
    if (DirExists(FolderPath(folder))) {
        *err = L"A folder named \"" + folder + L"\" already exists.";
        return false;
    }
    return EnsureFolder(folder, err);
}

bool RenameFolder(const std::wstring& oldName, const std::wstring& newName, std::wstring* err)
{
    std::wstring src = FolderPath(oldName), dst = FolderPath(newName);
    if (src == dst) return true;
    if (!EqualNoCase(src, dst) && DirExists(dst)) {
        *err = L"A folder named \"" + newName + L"\" already exists.";
        return false;
    }
    if (!MoveFileW(src.c_str(), dst.c_str())) {
        *err = L"Couldn't rename the folder\n" + src + L"\n\n" + ErrorText(GetLastError());
        return false;
    }

    // Keep each device's "category" field matching its folder.
    std::vector<std::wstring> devices = ListDevices(newName);
    for (size_t i = 0; i < devices.size(); ++i) {
        DeviceInfo d;
        std::wstring e;
        if (!LoadDevice(newName, devices[i], &d, &e)) continue;
        d.category = newName;
        bool hasTxt = FileExists(TxtPathFor(DeviceJsonPath(newName, devices[i])));
        WriteDevice(newName, devices[i], d, hasTxt, &e);
    }
    return true;
}

bool DeleteFolder(const std::wstring& folder, std::wstring* err)
{
    std::wstring path = FolderPath(folder);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((path + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            std::wstring n = fd.cFileName;
            if (HasExtension(n, L".json") || HasExtension(n, L".txt") || HasExtension(n, L".tmp"))
                DeleteFileW((path + L"\\" + n).c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    // The devices' notes folders ("<name> notes")
    h = FindFirstFileW((path + L"\\* notes").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::wstring e;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) DeleteNotesDir(path + L"\\" + fd.cFileName, &e);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    if (!RemoveDirectoryW(path.c_str())) {
        DWORD e = GetLastError();
        *err = L"Couldn't delete the folder\n" + path + L"\n\n" + ErrorText(e);
        if (e == ERROR_DIR_NOT_EMPTY) *err += L"\n\nIt contains other files or folders that weren't created by this program.";
        return false;
    }
    return true;
}
