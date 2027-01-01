#include "library.h"
#include "util.h"
#include "osinfo.h"
#include "cJSON.h"
#include <shellapi.h>
#include <string.h>
#include <algorithm>

namespace sw {

static const char* const kRootKeys[] = { "categories", "entries", NULL };
static const char* const kEntryKeys[] = { "id", "name", "category", "description", "website", "notes",
                                          "step", "builds", NULL };
static const char* const kBuildKeys[] = { "label", "version", "os", "arch", "urls", "url", "fileName",
                                          "size", "sha256", "silentArgs", "pageUrl", NULL };

static bool KeyIn(const char* k, const char* const* list)
{
    if (!k || !list) return false;
    for (; *list; ++list)
        if (strcmp(k, *list) == 0) return true;
    return false;
}

static std::string CollectExtra(cJSON* obj, const char* const* known, const char* const* known2)
{
    cJSON* extra = cJSON_CreateObject();
    bool any = false;
    for (cJSON* c = obj->child; c; c = c->next) {
        if (!c->string || KeyIn(c->string, known) || KeyIn(c->string, known2)) continue;
        cJSON_AddItemToObject(extra, c->string, cJSON_Duplicate(c, 1));
        any = true;
    }
    std::string s;
    if (any) {
        char* t = cJSON_PrintUnformatted(extra);
        if (t) { s = t; cJSON_free(t); }
    }
    cJSON_Delete(extra);
    return s;
}

static void MergeExtra(cJSON* obj, const std::string& extra)
{
    if (extra.empty()) return;
    cJSON* e = cJSON_Parse(extra.c_str());
    if (!e) return;
    for (cJSON* c = e->child; c; c = c->next)
        if (c->string && !cJSON_HasObjectItem(obj, c->string))
            cJSON_AddItemToObject(obj, c->string, cJSON_Duplicate(c, 1));
    cJSON_Delete(e);
}

static std::wstring NumToStr(double d)
{
    if (d == (double)(long long)d) return I64ToWStr((long long)d);
    return Fmt(L"%g", d);
}

static std::wstring JStr(cJSON* o, const char* key)
{
    cJSON* it = cJSON_GetObjectItemCaseSensitive(o, key);
    if (cJSON_IsString(it) && it->valuestring) return Utf8ToWide(it->valuestring);
    if (cJSON_IsNumber(it)) return NumToStr(it->valuedouble);
    return std::wstring();
}

// Reads an array of strings. A plain string is accepted too (split on commas if splitCommas).
static std::vector<std::wstring> JList(cJSON* o, const char* key, bool splitCommas)
{
    std::vector<std::wstring> v;
    cJSON* it = cJSON_GetObjectItemCaseSensitive(o, key);
    if (cJSON_IsArray(it)) {
        for (cJSON* c = it->child; c; c = c->next) {
            if (cJSON_IsString(c) && c->valuestring) {
                std::wstring s = Trim(Utf8ToWide(c->valuestring));
                if (!s.empty()) v.push_back(s);
            } else if (cJSON_IsNumber(c)) {
                v.push_back(NumToStr(c->valuedouble));
            }
        }
    } else if (cJSON_IsString(it) && it->valuestring) {
        std::wstring s = Utf8ToWide(it->valuestring);
        if (splitCommas) {
            size_t start = 0;
            while (start <= s.size()) {
                size_t p = s.find_first_of(L",;", start);
                if (p == std::wstring::npos) p = s.size();
                std::wstring part = Trim(s.substr(start, p - start));
                if (!part.empty()) v.push_back(part);
                start = p + 1;
            }
        } else {
            s = Trim(s);
            if (!s.empty()) v.push_back(s);
        }
    } else if (cJSON_IsNumber(it)) {
        v.push_back(NumToStr(it->valuedouble));
    }
    return v;
}

static void AddUnique(std::vector<std::wstring>& v, const std::wstring& s)
{
    for (size_t i = 0; i < v.size(); ++i)
        if (v[i] == s) return;
    v.push_back(s);
}

static Build ParseBuild(cJSON* o, const char* const* alsoKnown)
{
    Build b;
    b.label = Trim(JStr(o, "label"));
    b.version = Trim(JStr(o, "version"));
    b.urls = JList(o, "urls", false);
    std::vector<std::wstring> single = JList(o, "url", false);
    b.urls.insert(b.urls.end(), single.begin(), single.end());
    b.fileName = Trim(JStr(o, "fileName"));
    cJSON* size = cJSON_GetObjectItemCaseSensitive(o, "size");
    if (cJSON_IsNumber(size)) b.size = (long long)size->valuedouble;
    else if (cJSON_IsString(size) && size->valuestring) b.size = _atoi64(size->valuestring);
    b.sha256 = NormalizeHash(JStr(o, "sha256"));
    std::vector<std::wstring> os = JList(o, "os", true);
    for (size_t i = 0; i < os.size(); ++i) {
        std::wstring n = NormalizeOsId(os[i]);
        if (n == L"all") { b.os.clear(); break; }
        if (!n.empty()) AddUnique(b.os, n);
    }
    std::vector<std::wstring> arch = JList(o, "arch", true);
    for (size_t i = 0; i < arch.size(); ++i) {
        std::wstring n = NormalizeArch(arch[i]);
        if (n == L"all") { b.arch.clear(); break; }
        if (!n.empty()) AddUnique(b.arch, n);
    }
    b.silentArgs = Trim(JStr(o, "silentArgs"));
    b.pageUrl = Trim(JStr(o, "pageUrl"));
    if (b.fileName.empty() && !b.urls.empty()) b.fileName = FileNameFromUrl(b.urls[0]);
    b.extra = CollectExtra(o, kBuildKeys, alsoKnown);
    return b;
}

void Library::Clear()
{
    categories.clear();
    entries.clear();
    extra.clear();
    dirty = false;
}

int Library::FindCategory(const std::wstring& name) const
{
    for (size_t i = 0; i < categories.size(); ++i)
        if (lstrcmpiW(categories[i].c_str(), name.c_str()) == 0) return (int)i;
    return -1;
}

std::wstring Library::EnsureCategory(const std::wstring& nameIn)
{
    std::wstring name = Trim(nameIn);
    if (name.empty()) name = L"Uncategorized";
    int i = FindCategory(name);
    if (i >= 0) return categories[i];
    categories.push_back(name);
    return name;
}

int Library::FindEntry(const std::wstring& id) const
{
    for (size_t i = 0; i < entries.size(); ++i)
        if (entries[i].id == id) return (int)i;
    return -1;
}

std::vector<int> Library::StepOrder() const
{
    std::vector<int> seq;
    for (size_t i = 0; i < entries.size(); ++i) seq.push_back((int)i);
    std::stable_sort(seq.begin(), seq.end(), [this](int a, int b) {
        int sa = entries[a].step > 0 ? entries[a].step : 0x7fffffff;
        int sb = entries[b].step > 0 ? entries[b].step : 0x7fffffff;
        return sa < sb;
    });
    return seq;
}

int Library::MaxStep() const
{
    int m = 0;
    for (size_t i = 0; i < entries.size(); ++i)
        if (entries[i].step > m) m = entries[i].step;
    return m;
}

bool Library::FromJson(const std::string& text, const std::wstring& what, std::wstring& err)
{
    std::string data = text;
    if (data.size() >= 3 && (unsigned char)data[0] == 0xEF && (unsigned char)data[1] == 0xBB &&
        (unsigned char)data[2] == 0xBF)
        data.erase(0, 3);

    cJSON* root = cJSON_ParseWithLength(data.c_str(), data.size());
    if (!root) {
        const char* ep = cJSON_GetErrorPtr();
        int line = 1;
        if (ep && ep >= data.c_str() && ep <= data.c_str() + data.size())
            for (const char* p = data.c_str(); p < ep; ++p)
                if (*p == '\n') ++line;
        err = Fmt(L"%ls\n\nThis is not valid JSON (problem near line %d).", what.c_str(), line);
        return false;
    }
    if (!cJSON_IsObject(root) || !cJSON_HasObjectItem(root, "entries")) {
        cJSON_Delete(root);
        err = what + L"\n\nThis is not a software list.";
        return false;
    }

    Library lib;
    cJSON* cats = cJSON_GetObjectItemCaseSensitive(root, "categories");
    if (cJSON_IsArray(cats)) {
        for (cJSON* c = cats->child; c; c = c->next) {
            std::wstring n;
            if (cJSON_IsString(c) && c->valuestring) n = Utf8ToWide(c->valuestring);
            else if (cJSON_IsObject(c)) n = JStr(c, "name");
            n = Trim(n);
            if (!n.empty()) lib.EnsureCategory(n);
        }
    }

    cJSON* ents = cJSON_GetObjectItemCaseSensitive(root, "entries");
    if (cJSON_IsArray(ents)) {
        for (cJSON* eo = ents->child; eo; eo = eo->next) {
            if (!cJSON_IsObject(eo)) continue;
            Entry e;
            e.id = Trim(JStr(eo, "id"));
            if (e.id.empty() || lib.FindEntry(e.id) >= 0) e.id = NewId();
            e.name = Trim(JStr(eo, "name"));
            if (e.name.empty()) e.name = L"(unnamed)";
            e.description = FromCrLf(JStr(eo, "description"));
            e.website = Trim(JStr(eo, "website"));
            e.notes = FromCrLf(JStr(eo, "notes"));
            cJSON* step = cJSON_GetObjectItemCaseSensitive(eo, "step");
            if (cJSON_IsNumber(step) && step->valuedouble > 0) e.step = (int)step->valuedouble;
            e.category = lib.EnsureCategory(JStr(eo, "category"));
            cJSON* bs = cJSON_GetObjectItemCaseSensitive(eo, "builds");
            if (cJSON_IsArray(bs)) {
                for (cJSON* bo = bs->child; bo; bo = bo->next)
                    if (cJSON_IsObject(bo)) e.builds.push_back(ParseBuild(bo, NULL));
                e.extra = CollectExtra(eo, kEntryKeys, NULL);
            } else {
                // Simple hand-written form: download fields directly on the entry.
                if (cJSON_HasObjectItem(eo, "urls") || cJSON_HasObjectItem(eo, "url"))
                    e.builds.push_back(ParseBuild(eo, kEntryKeys));
                e.extra = CollectExtra(eo, kEntryKeys, kBuildKeys);
            }
            lib.entries.push_back(e);
        }
    }
    lib.extra = CollectExtra(root, kRootKeys, NULL);
    cJSON_Delete(root);

    lib.dirty = false;
    *this = lib;
    return true;
}

static void AddStr(cJSON* o, const char* key, const std::wstring& v)
{
    cJSON_AddStringToObject(o, key, WideToUtf8(v).c_str());
}

static cJSON* StrArray(const std::vector<std::wstring>& v)
{
    cJSON* a = cJSON_CreateArray();
    for (size_t i = 0; i < v.size(); ++i) cJSON_AddItemToArray(a, cJSON_CreateString(WideToUtf8(v[i]).c_str()));
    return a;
}

// The "software" object of a device file.
std::string Library::ToJson() const
{
    cJSON* root = cJSON_CreateObject();
    cJSON_AddItemToObject(root, "categories", StrArray(categories));
    cJSON* ents = cJSON_AddArrayToObject(root, "entries");
    for (size_t i = 0; i < entries.size(); ++i) {
        const Entry& e = entries[i];
        cJSON* eo = cJSON_CreateObject();
        AddStr(eo, "id", e.id);
        AddStr(eo, "name", e.name);
        AddStr(eo, "category", e.category);
        AddStr(eo, "description", e.description);
        AddStr(eo, "website", e.website);
        AddStr(eo, "notes", e.notes);
        cJSON_AddNumberToObject(eo, "step", e.step);
        cJSON* bs = cJSON_AddArrayToObject(eo, "builds");
        for (size_t j = 0; j < e.builds.size(); ++j) {
            const Build& b = e.builds[j];
            cJSON* bo = cJSON_CreateObject();
            AddStr(bo, "label", b.label);
            AddStr(bo, "version", b.version);
            cJSON_AddItemToObject(bo, "os", StrArray(b.os));
            cJSON_AddItemToObject(bo, "arch", StrArray(b.arch));
            cJSON_AddItemToObject(bo, "urls", StrArray(b.urls));
            AddStr(bo, "pageUrl", b.pageUrl);
            AddStr(bo, "fileName", b.fileName);
            cJSON_AddNumberToObject(bo, "size", (double)b.size);
            AddStr(bo, "sha256", b.sha256);
            AddStr(bo, "silentArgs", b.silentArgs);
            MergeExtra(bo, b.extra);
            cJSON_AddItemToArray(bs, bo);
        }
        MergeExtra(eo, e.extra);
        cJSON_AddItemToArray(ents, eo);
    }
    MergeExtra(root, extra);

    char* txt = cJSON_Print(root);
    cJSON_Delete(root);
    if (!txt) return std::string();
    // CRLF line endings so the file reads properly in Notepad on every Windows version.
    std::string out;
    out.reserve(strlen(txt) + strlen(txt) / 16 + 4);
    for (const char* p = txt; *p; ++p) {
        if (*p == '\n') out += "\r\n";
        else out += *p;
    }
    out += "\r\n";
    cJSON_free(txt);
    return out;
}

static int BuildScore(const Build& b, const std::wstring& os, const std::wstring& arch)
{
    if (!b.os.empty()) {
        bool found = false;
        for (size_t i = 0; i < b.os.size(); ++i)
            if (b.os[i] == os) { found = true; break; }
        if (!found) return 0;
    }
    if (b.arch.empty()) return 2;
    bool has86 = false, has64 = false;
    for (size_t i = 0; i < b.arch.size(); ++i) {
        if (b.arch[i] == L"x86") has86 = true;
        if (b.arch[i] == L"x64") has64 = true;
    }
    if ((arch == L"x64" && has64) || (arch == L"x86" && has86)) return 3;
    if (arch == L"x64" && has86) return 1;  // 32-bit programs run on 64-bit Windows
    return 0;
}

bool IsWebUrl(const std::wstring& url)
{
    std::wstring u = Trim(url);
    return (StartsWithI(u, L"http://") && u.size() > 7) || (StartsWithI(u, L"https://") && u.size() > 8);
}

bool OpenWebUrl(HWND owner, const std::wstring& url)
{
    if (!IsWebUrl(url)) {
        MessageBoxW(owner, (L"Only web addresses starting with http:// or https:// can be opened:\n" + url).c_str(),
                    L"xSpec32", MB_OK | MB_ICONEXCLAMATION);
        return false;
    }
    HINSTANCE r = ShellExecuteW(owner, L"open", Trim(url).c_str(), NULL, NULL, SW_SHOWNORMAL);
    if ((INT_PTR)r <= 32) {
        MessageBoxW(owner, (L"Could not open your web browser for:\n" + url).c_str(), L"xSpec32",
                    MB_OK | MB_ICONEXCLAMATION);
        return false;
    }
    return true;
}

std::vector<int> CompatibleBuilds(const Entry& e, const std::wstring& os, const std::wstring& arch)
{
    std::vector<int> out;
    for (int score = 3; score >= 1; --score)
        for (size_t i = 0; i < e.builds.size(); ++i)
            if (BuildScore(e.builds[i], os, arch) == score) out.push_back((int)i);
    return out;
}

int ChooseBuild(const Entry& e, const std::wstring& os, const std::wstring& arch)
{
    int best = -1, bestScore = 0;
    for (size_t i = 0; i < e.builds.size(); ++i) {
        int s = BuildScore(e.builds[i], os, arch);
        if (s > bestScore) { best = (int)i; bestScore = s; }
    }
    return best;
}

} // namespace sw
