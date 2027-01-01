#pragma once
#include "common.h"

namespace sw {

// Software tab preferences, kept in xSpec32.ini in the xSpec32 folder (portable).
// The software lists themselves never depend on anything in here.
struct Settings {
    std::wstring downloadFolder;  // relative to the xSpec32 folder when it lives below it
    bool insecure = false;
    bool onlyCompatible = false;
    bool askVersion = true;   // ask which version when a program has several
    int viewMode = 0;         // 0 = by category, 1 = by install order
    int target = 0;

    void Load();
    void Save() const;
};

} // namespace sw
