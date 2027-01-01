#pragma once
#include "common.h"

namespace sw {

// One downloadable file of a program, e.g. "the XP build" or "the 64-bit build".
struct Build {
    std::wstring label, version, fileName, sha256, silentArgs;
    std::vector<std::wstring> urls;   // direct download links: first is primary, the rest are mirrors
    std::wstring pageUrl;             // web page for this download, opened in the browser
    std::vector<std::wstring> os;     // empty = all Windows versions
    std::vector<std::wstring> arch;   // empty = any architecture
    long long size = 0;
    std::string extra;                // unknown JSON keys, kept as-is when saving

    bool HasDirect() const { return !urls.empty(); }
    bool PageOnly() const { return urls.empty() && !pageUrl.empty(); }
};

struct Entry {
    std::wstring id, name, category, description, website, notes;
    int step = 0;                     // 1 = get first, 2 = after that, ...; several programs can share a step; 0 = none
    std::vector<Build> builds;
    std::string extra;
    bool checked = false;             // runtime only, not saved
};

class Library {
public:
    std::vector<std::wstring> categories;
    std::vector<Entry> entries;
    std::string extra;
    bool dirty = false;

    void Clear();
    // UTF-8 JSON text of a device's "software" object; 'what' names the source
    // in error messages.
    bool FromJson(const std::string& text, const std::wstring& what, std::wstring& err);
    std::string ToJson() const;   // the device's "software" object; "" if out of memory
    std::wstring EnsureCategory(const std::wstring& name);
    int FindCategory(const std::wstring& name) const;
    int FindEntry(const std::wstring& id) const;

    // All entry indices: step 1 first, then step 2, ..., then programs without a step.
    std::vector<int> StepOrder() const;
    int MaxStep() const;
};

// Best build of an entry for the given Windows version and architecture, or -1.
int ChooseBuild(const Entry& e, const std::wstring& os, const std::wstring& arch);
// All builds that suit the given Windows version and architecture, best match first.
std::vector<int> CompatibleBuilds(const Entry& e, const std::wstring& os, const std::wstring& arch);

// Only http(s) addresses may be opened, so a library file can never launch local programs.
bool IsWebUrl(const std::wstring& url);
bool OpenWebUrl(HWND owner, const std::wstring& url);

} // namespace sw
