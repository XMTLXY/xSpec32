#pragma once
#include "common.h"
#include "library.h"

namespace sw {

bool EditEntryDialog(HWND parent, const Library& lib, Entry& entry, bool isNew);
bool EditBuildDialog(HWND parent, Build& build);
bool CategoriesDialog(HWND parent, Library& lib);  // returns true if the library changed
bool InputDialog(HWND parent, const wchar_t* title, const wchar_t* prompt, std::wstring& value);

// Asks which version(s) of a program to download.
// 'suitable' = builds for the chosen Windows, best first (the first one is recommended).
enum ChooseResult { CHOOSE_OK, CHOOSE_SKIP, CHOOSE_CANCEL };
ChooseResult ChooseVersionsDialog(HWND parent, const Entry& e, const std::vector<int>& suitable,
                                  const std::wstring& targetLabel, bool offerRemember,
                                  std::vector<int>& chosen, bool& rememberRest);

} // namespace sw
