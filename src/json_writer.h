// json_writer.h - hand-written JSON writer and parser for device files.

#ifndef JSON_WRITER_H
#define JSON_WRITER_H

#include "app.h"

// Pretty-printed JSON (CRLF line endings so XP Notepad shows it properly).
std::wstring DeviceToJson(const DeviceInfo& d);

// Accepts any valid JSON; missing fields are left empty.
bool DeviceFromJson(const std::wstring& text, DeviceInfo* d, std::wstring* err);

// Driver pack (Install Queue): ordered installers. `file` is stored as given
// (the queue makes it relative to the xSpec32 folder before saving).
struct PackEntry {
    bool driver;                      // false: .exe/.msi installer; true: driver (.inf file or folder)
    std::wstring file;                // installer, .inf file, or folder to search
    std::wstring args;                // installers only
    bool stopOnFail;
    std::wstring device;              // drivers: the device's name (for display)
    std::vector<std::wstring> ids;    // drivers: its hardware IDs (used to find the device)
    std::vector<std::wstring> compatIds; // drivers: its compatible IDs (only for choosing the .inf)
    bool force;                       // drivers: install even if not newer
    bool runAsAdmin;                  // installers: start elevated (packs without the key: .bat/.cmd only)
    PackEntry() : driver(false), stopOnFail(false), force(false), runAsAdmin(false) {}
};

// A .bat or .cmd file (run through cmd.exe).
bool IsBatchFile(const std::wstring& path);

std::wstring PackToJson(const std::vector<PackEntry>& entries);
bool PackFromJson(const std::wstring& text, std::vector<PackEntry>* entries, std::wstring* err);

#endif
