// storage.h - the "Device List" folder next to the exe: folders, device files, categories.
//
// A device is identified by (folder, name): <app root>\Device List\<folder>\<name>.json,
// with an optional human-readable <name>.txt beside it.

#ifndef STORAGE_H
#define STORAGE_H

#include "app.h"

extern const wchar_t* const kDefaultFolders[3];   // Laptops, Desktops, Other

std::wstring DeviceListRoot();                                    // <app root>\Device List
std::wstring DriversFolder();                                     // <app root>\Drivers
void EnsureDriversFolder();                                       // creates it if possible
std::wstring FolderPath(const std::wstring& folder);
std::wstring DeviceJsonPath(const std::wstring& folder, const std::wstring& name);

bool EnsureDeviceList(std::wstring* err);                         // root + default folders
bool EnsureFolder(const std::wstring& folder, std::wstring* err);
bool IsDefaultFolder(const std::wstring& folder);

std::vector<std::wstring> ListFolders();                          // defaults first, then A-Z
std::vector<std::wstring> ListDevices(const std::wstring& folder); // A-Z, without ".json"
std::wstring FindDeviceFolder(const std::wstring& name);          // "" if not saved anywhere

// Makes a name safe to use as a file/folder name (never returns "").
std::wstring SanitizeFileName(const std::wstring& name);

// "NAME_YYYY-MM-DD" (with "_2", "_3"... if needed), unique across all folders.
std::wstring MakeDatedName(const std::wstring& name);

// Laptops / Desktops / Other from SMBIOS chassis types, falling back to battery presence.
std::wstring SuggestCategory(const std::vector<int>& chassisTypes, bool hasBattery, std::wstring* reason);

bool WriteDevice(const std::wstring& folder, const std::wstring& name, const DeviceInfo& d,
                 bool writeTxt, std::wstring* err);
bool LoadDevice(const std::wstring& folder, const std::wstring& name, DeviceInfo* d, std::wstring* err);
bool DeleteDevice(const std::wstring& folder, const std::wstring& name, std::wstring* err);

// Moves and/or renames a device, keeping "category" and "nickname" in the file in sync.
bool MoveDevice(const std::wstring& fromFolder, const std::wstring& name,
                const std::wstring& toFolder, const std::wstring& newName, std::wstring* err);

// Notes: a device's own notes / how-tos, plain .txt files in "<name> notes" next to its .json.
// Notes can be sorted into note folders (one level of subfolders, e.g. "Setup", "To Do").
// A note is named by its title, or "<note folder>\<title>" when it is in a note folder.
// Moving, renaming or deleting the device takes them along.
std::wstring NotesFolder(const std::wstring& folder, const std::wstring& name);
// The notes in one note folder ("" = the ones not in a folder): A-Z titles, no ".txt".
std::vector<std::wstring> ListNotes(const std::wstring& folder, const std::wstring& name,
                                    const std::wstring& noteFolder);
std::vector<std::wstring> ListNoteFolders(const std::wstring& folder, const std::wstring& name);   // A-Z
size_t CountNotes(const std::wstring& folder, const std::wstring& name);   // in all note folders
std::wstring NoteFolderOf(const std::wstring& note);   // "" if not in a note folder
std::wstring NoteTitleOf(const std::wstring& note);
bool CreateNoteFolder(const std::wstring& folder, const std::wstring& name, const std::wstring& noteFolder,
                      std::wstring* err);
bool RenameNoteFolder(const std::wstring& folder, const std::wstring& name, const std::wstring& oldName,
                      const std::wstring& newName, std::wstring* err);
// Deletes the note folder and the notes in it.
bool DeleteNoteFolder(const std::wstring& folder, const std::wstring& name, const std::wstring& noteFolder,
                      std::wstring* err);
bool ReadNote(const std::wstring& folder, const std::wstring& name, const std::wstring& note,
               std::wstring* text, std::wstring* err);
// Saves (UTF-8, CRLF). A non-empty 'oldNote' that differs from 'note' is a rename or a move to
// another note folder: it is removed.
bool WriteNote(const std::wstring& folder, const std::wstring& name, const std::wstring& note,
                const std::wstring& oldNote, const std::wstring& text, std::wstring* err);
bool DeleteNote(const std::wstring& folder, const std::wstring& name, const std::wstring& note, std::wstring* err);
// Copies all notes (and note folders) of one device to another (a dated copy of a device keeps its notes).
void CopyNotes(const std::wstring& fromFolder, const std::wstring& fromName,
                const std::wstring& toFolder, const std::wstring& toName);
// Moves a device's notes along with it (used when a device file is moved by other code).
bool MoveNotes(const std::wstring& fromFolder, const std::wstring& fromName,
                const std::wstring& toFolder, const std::wstring& toName, std::wstring* err);

// ---- Which saved device is this PC ----------------------------------------------
// False for blank or placeholder hardware IDs ("To be filled by O.E.M.", all zeros/F's, ...).
bool IsRealHardwareId(const std::wstring& id);
// How surely 'saved' is the PC 'pc' (a fresh scan): 3 = same system UUID or BIOS serial,
// 2 = same motherboard serial, 1 = same computer name (only when the hardware ID can't decide),
// 0 = a different PC (or nothing to compare).
int PcMatchScore(const DeviceInfo& pc, const DeviceInfo& saved);
// Same Windows install? 1 = yes, 0 = no (e.g. the other system of a dual-boot PC), -1 = can't
// tell (an install ID is missing).
int SameInstall(const DeviceInfo& pc, const DeviceInfo& saved);
// Two saved devices of the same physical PC (same hardware ID): dual-boot installs, dated copies.
bool SameMachine(const DeviceInfo& a, const DeviceInfo& b);
// The model name from a device's specs ("" if unknown): the default name of a grouped PC.
std::wstring DefaultMachineName(const DeviceInfo& d);
// Saves the name Saved Devices shows for a grouped PC ("" = back to the model name).
bool SetMachineName(const std::wstring& folder, const std::wstring& name, const std::wstring& machineName,
                    std::wstring* err);
// The saved device that is the PC 'pc' and this Windows install (the best match; the latest scan
// when several match equally, e.g. a dated copy). A saved device of another install of the same
// PC (dual boot) doesn't count. False if none.
bool FindDeviceForPc(const DeviceInfo& pc, DeviceRef* out);
// Replaces a saved device's specs (and hardware ID, install ID, computer name, scan date) with those
// of a new scan, keeping its name, folder, nickname, PC entry name, software list and notes.
bool UpdateDeviceSpecs(const std::wstring& folder, const std::wstring& name, const DeviceInfo& scan,
                       std::wstring* err);

bool CreateFolder(const std::wstring& folder, std::wstring* err);
bool RenameFolder(const std::wstring& oldName, const std::wstring& newName, std::wstring* err);
bool DeleteFolder(const std::wstring& folder, std::wstring* err); // removes its device files too

#endif
