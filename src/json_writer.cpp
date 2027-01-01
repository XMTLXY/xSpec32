// json_writer.cpp - hand-written JSON writer and parser for device files.
//
// File layout:
// {
//   "scan_date": "...", "app_version": "...", "category": "...",
//   "nickname": "...", "hostname": "...",
//   "system_uuid": "...", "bios_serial": "...", "board_serial": "...",   (v1.1.0+, only if known)
//   "install_id": "...", "machine_name": "...",                          (v1.1.0+, only if set)
//   "specs": {
//     "Memory": [ { "Slot": "DIMM0", "Capacity": "8 GB", ... }, ... ],
//     ...
//   }
// }

#include "json_writer.h"
#include "util.h"

namespace {

const wchar_t kNl[] = L"\r\n";

void Quote(std::wstring& o, const std::wstring& s)
{
    static const wchar_t kHex[] = L"0123456789abcdef";
    o += L'"';
    for (size_t i = 0; i < s.size(); ++i) {
        wchar_t c = s[i];
        switch (c) {
        case L'"':  o += L"\\\""; break;
        case L'\\': o += L"\\\\"; break;
        case L'\n': o += L"\\n"; break;
        case L'\r': o += L"\\r"; break;
        case L'\t': o += L"\\t"; break;
        case L'\b': o += L"\\b"; break;
        case L'\f': o += L"\\f"; break;
        default:
            if (c < 0x20) {
                o += L"\\u00";
                o += kHex[(c >> 4) & 0xF];
                o += kHex[c & 0xF];
            } else {
                o += c;
            }
        }
    }
    o += L'"';
}

void Member(std::wstring& o, const wchar_t* indent, const std::wstring& key, const std::wstring& value, bool last)
{
    o += indent;
    Quote(o, key);
    o += L": ";
    Quote(o, value);
    if (!last) o += L',';
    o += kNl;
}

// ---- Parser -----------------------------------------------------------------

struct JValue {
    enum Type { Null, Bool, Number, String, Array, Object };
    Type type;
    std::wstring text;               // string contents, or the number/bool literal
    std::vector<JValue> items;       // array elements, or object member values
    std::vector<std::wstring> keys;  // object member names (parallel to items)
    size_t start, end;               // where the value is in the parsed text

    JValue() : type(Null), start(0), end(0) {}

    const JValue* Find(const wchar_t* key) const
    {
        for (size_t i = 0; i < keys.size(); ++i)
            if (keys[i] == key) return &items[i];
        return NULL;
    }
};

class JParser {
public:
    explicit JParser(const std::wstring& s) : s_(s), p_(0), depth_(0) {}

    bool Parse(JValue& out)
    {
        if (!Value(out)) return false;
        Ws();
        if (p_ != s_.size()) return Fail(L"unexpected text after the end of the data");
        return true;
    }

    std::wstring Error() const
    {
        return L"Invalid JSON: " + err_ + L" (at character " + UIntToStr(p_) + L")";
    }

private:
    const std::wstring& s_;
    size_t p_;
    int depth_;
    std::wstring err_;

    bool Fail(const wchar_t* msg)
    {
        if (err_.empty()) err_ = msg;
        return false;
    }

    void Ws()
    {
        while (p_ < s_.size() && (s_[p_] == L' ' || s_[p_] == L'\t' || s_[p_] == L'\r' || s_[p_] == L'\n')) ++p_;
    }

    bool Literal(const wchar_t* word)
    {
        size_t n = lstrlenW(word);
        if (s_.compare(p_, n, word) != 0) return Fail(L"unknown value");
        p_ += n;
        return true;
    }

    bool Value(JValue& v)
    {
        Ws();
        v.start = p_;
        bool ok = ValueAt(v);
        v.end = p_;
        return ok;
    }

    bool ValueAt(JValue& v)
    {
        if (p_ >= s_.size()) return Fail(L"unexpected end of data");
        wchar_t c = s_[p_];
        if (c == L'{') return ObjectValue(v);
        if (c == L'[') return ArrayValue(v);
        if (c == L'"') { v.type = JValue::String; return StringValue(v.text); }
        if (c == L't') { v.type = JValue::Bool; v.text = L"true"; return Literal(L"true"); }
        if (c == L'f') { v.type = JValue::Bool; v.text = L"false"; return Literal(L"false"); }
        if (c == L'n') { v.type = JValue::Null; return Literal(L"null"); }
        if (c == L'-' || (c >= L'0' && c <= L'9')) {
            size_t start = p_;
            while (p_ < s_.size() && wcschr(L"+-0123456789.eE", s_[p_])) ++p_;
            v.type = JValue::Number;
            v.text = s_.substr(start, p_ - start);
            return true;
        }
        return Fail(L"unexpected character");
    }

    bool StringValue(std::wstring& out)
    {
        ++p_;   // opening quote
        while (p_ < s_.size()) {
            wchar_t c = s_[p_++];
            if (c == L'"') return true;
            if (c != L'\\') {
                out += c;
                continue;
            }
            if (p_ >= s_.size()) break;
            wchar_t e = s_[p_++];
            switch (e) {
            case L'"': case L'\\': case L'/': out += e; break;
            case L'n': out += L'\n'; break;
            case L'r': out += L'\r'; break;
            case L't': out += L'\t'; break;
            case L'b': out += L'\b'; break;
            case L'f': out += L'\f'; break;
            case L'u': {
                if (p_ + 4 > s_.size()) return Fail(L"bad \\u escape");
                unsigned code = 0;
                for (int i = 0; i < 4; ++i) {
                    wchar_t h = s_[p_++];
                    code <<= 4;
                    if (h >= L'0' && h <= L'9') code |= h - L'0';
                    else if (h >= L'a' && h <= L'f') code |= h - L'a' + 10;
                    else if (h >= L'A' && h <= L'F') code |= h - L'A' + 10;
                    else return Fail(L"bad \\u escape");
                }
                out += (wchar_t)code;   // UTF-16 surrogate pairs pass straight through
                break;
            }
            default:
                return Fail(L"bad escape sequence");
            }
        }
        return Fail(L"unterminated string");
    }

    bool ArrayValue(JValue& v)
    {
        if (++depth_ > 64) return Fail(L"nested too deeply");
        v.type = JValue::Array;
        ++p_;
        Ws();
        if (p_ < s_.size() && s_[p_] == L']') { ++p_; --depth_; return true; }
        for (;;) {
            v.items.push_back(JValue());
            if (!Value(v.items.back())) return false;
            Ws();
            if (p_ >= s_.size()) return Fail(L"unterminated array");
            if (s_[p_] == L',') { ++p_; continue; }
            if (s_[p_] == L']') { ++p_; --depth_; return true; }
            return Fail(L"expected ',' or ']'");
        }
    }

    bool ObjectValue(JValue& v)
    {
        if (++depth_ > 64) return Fail(L"nested too deeply");
        v.type = JValue::Object;
        ++p_;
        Ws();
        if (p_ < s_.size() && s_[p_] == L'}') { ++p_; --depth_; return true; }
        for (;;) {
            Ws();
            if (p_ >= s_.size() || s_[p_] != L'"') return Fail(L"expected a member name");
            std::wstring key;
            if (!StringValue(key)) return false;
            Ws();
            if (p_ >= s_.size() || s_[p_] != L':') return Fail(L"expected ':'");
            ++p_;
            v.keys.push_back(key);
            v.items.push_back(JValue());
            if (!Value(v.items.back())) return false;
            Ws();
            if (p_ >= s_.size()) return Fail(L"unterminated object");
            if (s_[p_] == L',') { ++p_; continue; }
            if (s_[p_] == L'}') { ++p_; --depth_; return true; }
            return Fail(L"expected ',' or '}'");
        }
    }
};

std::wstring TextOf(const JValue* v)
{
    if (!v) return std::wstring();
    if (v->type == JValue::Array || v->type == JValue::Object) return L"(complex value)";
    return v->text;
}

SpecItem ItemFromObject(const JValue& obj)
{
    SpecItem it;
    for (size_t i = 0; i < obj.keys.size(); ++i) it.Add(obj.keys[i], TextOf(&obj.items[i]));
    return it;
}

} // namespace

std::wstring DeviceToJson(const DeviceInfo& d)
{
    std::wstring o;
    o += L'{';
    o += kNl;
    Member(o, L"  ", L"scan_date", d.scanDate, false);
    Member(o, L"  ", L"app_version", d.appVersion, false);
    Member(o, L"  ", L"category", d.category, false);
    Member(o, L"  ", L"nickname", d.nickname, false);
    Member(o, L"  ", L"hostname", d.hostname, false);
    if (!d.systemUuid.empty()) Member(o, L"  ", L"system_uuid", d.systemUuid, false);
    if (!d.biosSerial.empty()) Member(o, L"  ", L"bios_serial", d.biosSerial, false);
    if (!d.boardSerial.empty()) Member(o, L"  ", L"board_serial", d.boardSerial, false);
    if (!d.installId.empty()) Member(o, L"  ", L"install_id", d.installId, false);
    if (!d.machineName.empty()) Member(o, L"  ", L"machine_name", d.machineName, false);
    o += L"  \"specs\": {";
    o += kNl;
    for (size_t s = 0; s < d.sections.size(); ++s) {
        const SpecSection& sec = d.sections[s];
        o += L"    ";
        Quote(o, sec.name);
        o += L": [";
        o += kNl;
        for (size_t i = 0; i < sec.items.size(); ++i) {
            const SpecItem& it = sec.items[i];
            o += L"      {";
            o += kNl;
            for (size_t k = 0; k < it.keys.size(); ++k)
                Member(o, L"        ", it.keys[k], it.values[k], k + 1 == it.keys.size());
            o += L"      }";
            if (i + 1 < sec.items.size()) o += L',';
            o += kNl;
        }
        o += L"    ]";
        if (s + 1 < d.sections.size()) o += L',';
        o += kNl;
    }
    o += L"  }";
    if (!d.software.empty()) {
        // Written as given (it comes from the Software tab), indented to sit inside the device.
        o += L',';
        o += kNl;
        o += L"  \"software\": ";
        size_t pos = 0;
        bool first = true;
        while (pos < d.software.size()) {
            size_t nl = d.software.find(L'\n', pos);
            if (nl == std::wstring::npos) nl = d.software.size();
            std::wstring line = d.software.substr(pos, nl - pos);
            if (!line.empty() && line[line.size() - 1] == L'\r') line.erase(line.size() - 1);
            // Tabs (cJSON's indent and the gap after ':') become spaces; JSON strings never hold raw tabs.
            size_t tabs = 0;
            while (tabs < line.size() && line[tabs] == L'\t') ++tabs;
            line = std::wstring(tabs * 2, L' ') + line.substr(tabs);
            for (size_t k = 0; k < line.size(); ++k)
                if (line[k] == L'\t') line[k] = L' ';
            if (!first && !line.empty()) {
                o += kNl;
                o += L"  ";
            }
            o += line;
            first = false;
            pos = nl + 1;
        }
    }
    o += kNl;
    o += L'}';
    o += kNl;
    return o;
}

// {
//   "xspec32_driver_pack": 1,
//   "items": [
//     { "type": "installer", "file": "Drivers\\Intel\\setup.exe", "args": "", "stop_on_fail": false },
//     { "type": "driver", "file": "Drivers\\LAN", "device": "Realtek PCIe GbE Family Controller",
//       "hardware_ids": [ "PCI\\VEN_10EC&DEV_8168&...", ... ], "compatible_ids": [ ... ],
//       "force": false, "stop_on_fail": false }
//   ]
// }
// Packs without "type" (older v1.0.1 builds) are all installers.
bool IsBatchFile(const std::wstring& path)
{
    if (path.size() < 4) return false;
    const wchar_t* ext = path.c_str() + path.size() - 4;
    return lstrcmpiW(ext, L".bat") == 0 || lstrcmpiW(ext, L".cmd") == 0;
}

std::wstring PackToJson(const std::vector<PackEntry>& entries)
{
    std::wstring o = L"{";
    o += kNl;
    o += L"  \"xspec32_driver_pack\": 1,";
    o += kNl;
    o += L"  \"items\": [";
    o += kNl;
    for (size_t i = 0; i < entries.size(); ++i) {
        const PackEntry& e = entries[i];
        o += L"    {";
        o += kNl;
        Member(o, L"      ", L"type", e.driver ? L"driver" : L"installer", false);
        Member(o, L"      ", L"file", e.file, false);
        if (e.driver) {
            Member(o, L"      ", L"device", e.device, false);
            o += L"      \"hardware_ids\": [";
            for (size_t k = 0; k < e.ids.size(); ++k) {
                if (k) o += L", ";
                Quote(o, e.ids[k]);
            }
            o += L"],";
            o += kNl;
            o += L"      \"compatible_ids\": [";
            for (size_t k = 0; k < e.compatIds.size(); ++k) {
                if (k) o += L", ";
                Quote(o, e.compatIds[k]);
            }
            o += L"],";
            o += kNl;
            o += L"      \"force\": ";
            o += e.force ? L"true," : L"false,";
            o += kNl;
        } else {
            Member(o, L"      ", L"args", e.args, false);
            o += L"      \"run_as_admin\": ";
            o += e.runAsAdmin ? L"true," : L"false,";
            o += kNl;
        }
        o += L"      \"stop_on_fail\": ";
        o += e.stopOnFail ? L"true" : L"false";
        o += kNl;
        o += L"    }";
        if (i + 1 < entries.size()) o += L',';
        o += kNl;
    }
    o += L"  ]";
    o += kNl;
    o += L'}';
    o += kNl;
    return o;
}

bool PackFromJson(const std::wstring& text, std::vector<PackEntry>* entries, std::wstring* err)
{
    JValue root;
    JParser parser(text);
    if (!parser.Parse(root)) {
        *err = parser.Error();
        return false;
    }
    const JValue* items = root.type == JValue::Object ? root.Find(L"items") : NULL;
    if (!items || items->type != JValue::Array) {
        *err = L"This isn't a xSpec32 driver pack (no \"items\" list).";
        return false;
    }
    entries->clear();
    for (size_t i = 0; i < items->items.size(); ++i) {
        const JValue& it = items->items[i];
        if (it.type != JValue::Object) continue;
        PackEntry e;
        e.driver = TextOf(it.Find(L"type")) == L"driver";
        e.file = TextOf(it.Find(L"file"));
        e.args = TextOf(it.Find(L"args"));
        const JValue* stop = it.Find(L"stop_on_fail");
        e.stopOnFail = stop && stop->type == JValue::Bool && stop->text == L"true";
        // Packs saved before "run_as_admin" existed: batch files run as administrator, the rest as before.
        const JValue* admin = it.Find(L"run_as_admin");
        if (admin && admin->type == JValue::Bool) e.runAsAdmin = admin->text == L"true";
        else e.runAsAdmin = !e.driver && IsBatchFile(e.file);
        if (e.driver) {
            e.device = TextOf(it.Find(L"device"));
            const JValue* force = it.Find(L"force");
            e.force = force && force->type == JValue::Bool && force->text == L"true";
            const JValue* ids = it.Find(L"hardware_ids");
            if (ids && ids->type == JValue::Array)
                for (size_t k = 0; k < ids->items.size(); ++k)
                    if (ids->items[k].type == JValue::String && !ids->items[k].text.empty()) e.ids.push_back(ids->items[k].text);
            const JValue* compat = it.Find(L"compatible_ids");
            if (compat && compat->type == JValue::Array)
                for (size_t k = 0; k < compat->items.size(); ++k)
                    if (compat->items[k].type == JValue::String && !compat->items[k].text.empty())
                        e.compatIds.push_back(compat->items[k].text);
        }
        if (!e.file.empty()) entries->push_back(e);
    }
    return true;
}

bool DeviceFromJson(const std::wstring& text, DeviceInfo* d, std::wstring* err)
{
    JValue root;
    JParser parser(text);
    if (!parser.Parse(root)) {
        *err = parser.Error();
        return false;
    }
    if (root.type != JValue::Object) {
        *err = L"Invalid device file: the top level is not a JSON object.";
        return false;
    }

    *d = DeviceInfo();
    d->scanDate   = TextOf(root.Find(L"scan_date"));
    d->appVersion = TextOf(root.Find(L"app_version"));
    d->category   = TextOf(root.Find(L"category"));
    d->nickname   = TextOf(root.Find(L"nickname"));
    d->hostname   = TextOf(root.Find(L"hostname"));
    d->systemUuid = TextOf(root.Find(L"system_uuid"));
    d->biosSerial = TextOf(root.Find(L"bios_serial"));
    d->boardSerial = TextOf(root.Find(L"board_serial"));
    d->installId  = TextOf(root.Find(L"install_id"));
    d->machineName = TextOf(root.Find(L"machine_name"));

    // The software list is kept as raw text; the Software tab parses it.
    const JValue* software = root.Find(L"software");
    if (software && software->type == JValue::Object) {
        // Undo the two-space indent DeviceToJson adds, so saving again doesn't keep shifting it.
        std::wstring raw = text.substr(software->start, software->end - software->start), out;
        size_t pos = 0;
        while (pos < raw.size()) {
            size_t nl = raw.find(L'\n', pos);
            if (nl == std::wstring::npos) nl = raw.size() - 1;
            std::wstring line = raw.substr(pos, nl + 1 - pos);
            if (pos > 0 && line.compare(0, 2, L"  ") == 0) line.erase(0, 2);
            out += line;
            pos = nl + 1;
        }
        d->software = out;
    }

    const JValue* specs = root.Find(L"specs");
    if (specs && specs->type == JValue::Object) {
        for (size_t s = 0; s < specs->keys.size(); ++s) {
            const JValue& v = specs->items[s];
            SpecSection sec;
            sec.name = specs->keys[s];
            if (v.type == JValue::Array) {
                for (size_t i = 0; i < v.items.size(); ++i) {
                    if (v.items[i].type == JValue::Object) {
                        sec.items.push_back(ItemFromObject(v.items[i]));
                    } else {
                        SpecItem it;
                        it.Add(L"Value", TextOf(&v.items[i]));
                        sec.items.push_back(it);
                    }
                }
            } else if (v.type == JValue::Object) {
                sec.items.push_back(ItemFromObject(v));
            } else {
                SpecItem it;
                it.Add(L"Value", TextOf(&v));
                sec.items.push_back(it);
            }
            d->sections.push_back(sec);
        }
    }
    return true;
}
