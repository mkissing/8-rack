// SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE-EXCEPTIONS.md)
#include "Screens.h"
#include "Strip.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

namespace rack {
namespace {

constexpr const char* kFormat = "screens 3";            // change it when the result changes: everything is taken over anew
constexpr size_t kMaxFile = 64u << 20, kMaxPicture = 256u << 20;
constexpr int kMaxDepth = 64;
constexpr int kPerKey = 8, kEffectPages = 22, kMaxPages = 28;   // the MPC takes 8 pages per function key and 32 in all, see assemble()

struct Unfit : std::runtime_error { using std::runtime_error::runtime_error; };      // this effect cannot be taken over
struct Trouble : std::runtime_error { using std::runtime_error::runtime_error; };    // the drive does not play along
struct Stopped {};
struct Again {};                                                                      // a picture turned out to be different

// ----- JSON. Keeps the order of the members and even members that are there twice: the MPC reads some old files so.
struct Json
{
    enum Kind { kRaw, kText, kList, kObject } kind = kRaw;
    std::string text = "null";                          // of kRaw as it was, of kText decoded
    std::vector<Json> list;
    std::vector<std::pair<std::string, Json>> members;

    static Json string(const std::string& s) { Json j; j.kind = kText; j.text = s; return j; }
    static Json number(long long n) { Json j; j.text = std::to_string(n); return j; }
    Json* find(const char* key) { for (auto& m : members) if (m.first == key) return &m.second; return nullptr; }
    const Json* find(const char* key) const { return const_cast<Json*>(this)->find(key); }
    const Json& at(const char* key) const { const Json* j = find(key); if (j == nullptr) throw Unfit(std::string("no ") + key); return *j; }
    Json& at(const char* key) { return const_cast<Json&>(static_cast<const Json*>(this)->at(key)); }
    bool is(const char* s) const { return kind == kText && text == s; }
};

class Parser
{
public:
    explicit Parser(const std::string& s) : s_(s), pos_(s.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0) {}
    Json all()
    {
        Json j = value(0);
        space();
        if (pos_ != s_.size()) bad();
        return j;
    }

private:
    [[noreturn]] static void bad() { throw Unfit("not valid JSON"); }
    char peek() const { return pos_ < s_.size() ? s_[pos_] : '\0'; }
    void space() { while (pos_ < s_.size() && std::isspace((unsigned char)s_[pos_])) ++pos_; }
    bool take(char c) { space(); if (peek() != c) return false; ++pos_; return true; }
    unsigned hex4()
    {
        unsigned c = 0;
        for (int i = 0; i < 4; ++i, ++pos_)
        {
            const char h = peek();
            if (!std::isxdigit((unsigned char)h)) bad();
            c = c * 16 + (unsigned)(h <= '9' ? h - '0' : (h | 32) - 'a' + 10);
        }
        return c;
    }
    std::string string()
    {
        if (!take('"')) bad();
        std::string out;
        while (pos_ < s_.size())
        {
            const char c = s_[pos_++];
            if (c == '"') return out;
            if (c != '\\') { out += c; continue; }
            const char e = peek();
            ++pos_;
            switch (e)
            {
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case '"': case '\\': case '/': out += e; break;
                case 'u':
                {
                    unsigned c1 = hex4();
                    if (c1 >= 0xD800 && c1 < 0xDC00)
                    {
                        if (s_.compare(pos_, 2, "\\u") != 0) bad();
                        pos_ += 2;
                        const unsigned c2 = hex4();
                        if (c2 < 0xDC00 || c2 > 0xDFFF) bad();
                        c1 = 0x10000 + ((c1 - 0xD800) << 10) + (c2 - 0xDC00);
                    }
                    if (c1 < 0x80) { out += (char)c1; break; }
                    if (c1 < 0x800) out += (char)(0xC0 | (c1 >> 6));
                    else if (c1 < 0x10000) { out += (char)(0xE0 | (c1 >> 12)); out += (char)(0x80 | ((c1 >> 6) & 63)); }
                    else { out += (char)(0xF0 | (c1 >> 18)); out += (char)(0x80 | ((c1 >> 12) & 63)); out += (char)(0x80 | ((c1 >> 6) & 63)); }
                    out += (char)(0x80 | (c1 & 63));
                    break;
                }
                default: bad();
            }
        }
        bad();
    }
    Json value(int depth)
    {
        if (depth > kMaxDepth) bad();
        space();
        Json j;
        if (peek() == '"') { j.kind = Json::kText; j.text = string(); return j; }
        if (take('['))
        {
            j.kind = Json::kList;
            if (take(']')) return j;
            do j.list.push_back(value(depth + 1)); while (take(','));
            if (!take(']')) bad();
            return j;
        }
        if (take('{'))
        {
            j.kind = Json::kObject;
            if (take('}')) return j;
            do
            {
                std::string key = string();
                if (!take(':')) bad();
                j.members.emplace_back(std::move(key), value(depth + 1));
            } while (take(','));
            if (!take('}')) bad();
            return j;
        }
        const size_t start = pos_;
        while (std::isalnum((unsigned char)peek()) || peek() == '-' || peek() == '+' || peek() == '.') ++pos_;
        if (pos_ == start) bad();
        j.text = s_.substr(start, pos_ - start);
        return j;
    }

    const std::string& s_;
    size_t pos_;
};

void write(const std::string& s, std::string& out)
{
    out += '"';
    for (const char c : s)
    {
        if (c == '"' || c == '\\') { out += '\\'; out += c; }
        else if ((unsigned char)c < 32) { char t[8]; std::snprintf(t, sizeof(t), "\\u%04x", c); out += t; }
        else out += c;
    }
    out += '"';
}
void write(const Json& j, std::string& out)
{
    if (j.kind == Json::kRaw) out += j.text;
    else if (j.kind == Json::kText) write(j.text, out);
    else if (j.kind == Json::kList)
    {
        out += '[';
        for (size_t i = 0; i < j.list.size(); ++i) { if (i) out += ','; write(j.list[i], out); }
        out += ']';
    }
    else
    {
        out += '{';
        for (size_t i = 0; i < j.members.size(); ++i) { if (i) out += ','; write(j.members[i].first, out); out += ':'; write(j.members[i].second, out); }
        out += '}';
    }
}
std::string written(const Json& j) { std::string s; write(j, s); return s; }

template <class F> void each(Json& j, F&& f)      // every object, outer ones first
{
    if (j.kind == Json::kObject) { f(j); for (auto& m : j.members) each(m.second, f); }
    for (Json& i : j.list) each(i, f);
}

// ----- Files
bool isFile(const std::string& path) { struct stat s; return ::stat(path.c_str(), &s) == 0 && S_ISREG(s.st_mode); }
bool isFolder(const std::string& path) { struct stat s; return ::stat(path.c_str(), &s) == 0 && S_ISDIR(s.st_mode); }

bool read(const std::string& path, std::string& out)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    f.seekg(0, std::ios::end);
    const auto size = f.tellg();
    if (size < 0 || (unsigned long long)size > kMaxFile) return false;
    out.resize((size_t)size);
    f.seekg(0);
    f.read(&out[0], size);
    return f.gcount() == size;
}

void save(const std::string& path, const std::string& text)
{
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (f == nullptr) throw Trouble("cannot write " + path);
    bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size() && std::fflush(f) == 0;
    ok = fsync(fileno(f)) == 0 && ok;
    ok = std::fclose(f) == 0 && ok;
    if (!ok) { std::remove(path.c_str()); throw Trouble("cannot write " + path); }
}

void makeFolders(const std::string& path, size_t from)      // everything behind position from
{
    for (size_t i = path.find('/', from); ; i = path.find('/', i + 1))
    {
        const std::string part = path.substr(0, i);
        if (!isFolder(part) && ::mkdir(part.c_str(), 0777) != 0 && !isFolder(part)) throw Trouble("cannot create " + part);
        if (i == std::string::npos) return;
    }
}

void removeFolder(const std::string& path)      // never follows a link out of it
{
    if (DIR* d = opendir(path.c_str()))
    {
        std::vector<std::string> names;
        while (const dirent* e = readdir(d)) if (std::strcmp(e->d_name, ".") != 0 && std::strcmp(e->d_name, "..") != 0) names.push_back(path + "/" + e->d_name);
        closedir(d);
        for (const std::string& n : names)
        {
            struct stat s;
            if (::lstat(n.c_str(), &s) == 0 && S_ISDIR(s.st_mode)) removeFolder(n);
            else ::unlink(n.c_str());
        }
    }
    ::rmdir(path.c_str());
}

std::string baseName(const std::string& path) { return path.substr(path.find_last_of('/') + 1); }

bool endsWith(const std::string& s, const char* end)
{
    const size_t n = std::strlen(end);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; ++i) if (std::tolower((unsigned char)s[s.size() - n + i]) != end[i]) return false;
    return true;
}
bool isPicture(const std::string& s) { return endsWith(s, ".png") || endsWith(s, ".jpg") || endsWith(s, ".jpeg") || endsWith(s, ".svg"); }

std::string hash(const std::string& s)      // FNV-1a: names a folder, protects nothing
{
    unsigned long long h = 14695981039346656037ull;
    for (const char c : s) h = (h ^ (unsigned char)c) * 1099511628211ull;
    char t[20];
    std::snprintf(t, sizeof(t), "%016llx", h);
    return t;
}

// ----- One effect
struct Taken
{
    std::string folder, id;                     // id: prefix of its components
    std::vector<std::string> pages;             // names of the components that hold its pages
    std::vector<Json> parts;
    std::vector<std::string> imports;
    std::vector<std::pair<int, int>> aliases;
    std::set<std::string> pictures;             // names on the shelf
    int elements = 0;                           // that the MPC builds for it
};

// Counts what the pages are made of. A part that is used twice is built twice.
int countElements(const Taken& t)
{
    constexpr long long kMost = 1000000;
    std::map<std::string, const Json*> parts;
    std::map<std::string, long long> known;
    for (const Json& p : t.parts) parts[p.at("key").text] = &p.at("value");
    std::function<long long(const std::string&, int)> count = [&](const std::string& name, int depth) -> long long {
        const auto part = parts.find(name);
        if (part == parts.end() || depth > 50) return 1;
        const auto before = known.find(name);
        if (before != known.end()) return before->second;
        long long sum = 0;
        if (const Json* children = part->second->find("componentsData"))
            for (const Json& c : children->list)
            {
                const Json* data = c.find("componentData");
                const Json* type = data != nullptr ? data->find("type") : nullptr;
                sum = std::min(kMost, sum + (type != nullptr ? count(type->text, depth + 1) : 1));
            }
        return known[name] = sum;
    };
    long long all = 0;
    for (const std::string& p : t.pages) all = std::min(kMost, all + count(p, 0));
    return (int)all;
}

// All pictures lie in one folder, named after what is in them, so the same picture of two effects is there once.
struct Shelf
{
    struct Picture { std::string from; int frames = 1, keep = 1; unsigned long long memory = 0, disk = 0; };
    std::map<std::string, Picture> pictures;                                // by name
    std::map<std::pair<std::string, int>, std::string> names;               // by source and frames
    size_t copied = 0;
    std::set<std::string> whole;                                            // sources that could not be thinned

    void keepWhole(const std::string& path, int frames) { whole.insert(path); names.erase({path, frames}); }     // and a new name for it

    // Empty: the picture is missing in the effect as well.
    std::string add(const std::string& path, int frames)
    {
        const auto known = names.find({path, frames});
        if (known != names.end()) return known->second;
        std::string data;
        std::string& name = names[{path, frames}];
        if (!read(path, data)) return name;
        Picture p;
        p.from = path;
        PngInfo info;
        const bool png = pngInfo(data, info);
        const unsigned long long size = png ? (unsigned long long)info.width * info.height * 4 : 1280ull * 628 * 4;    // decoded
        if (size > kMaxPicture) { names.erase({path, frames}); throw Unfit("has a picture that is too large"); }
        if (png && info.simple && frames >= 64 && info.height % (unsigned)frames == 0 && !whole.count(path)) { p.frames = frames; p.keep = fewerFrames(frames); }
        p.memory = size / (unsigned)p.frames * (unsigned)p.keep;
        p.disk = data.size();
        name = hash(data) + (p.keep < p.frames ? "-" + std::to_string(p.keep) : "") + path.substr(path.find_last_of('.'));
        pictures.emplace(name, p);
        return name;
    }
};

class Adoption
{
public:
    Adoption(const ScreenJob& job, const std::string& folder, const std::string& id, std::vector<std::string>& lists, Shelf& shelf) : job_(job), lists_(lists), shelf_(shelf)
    {
        out_.folder = baseName(folder);
        out_.id = id;
        source_ = folder + "/Plugin Skins/";
    }

    Taken run()
    {
        std::string text;
        if (!read(source_ + "TUI.json", text)) throw Unfit("cannot be read");
        Json root = Parser(text).all();
        Json& page = root.at("pageData");
        if (text.find("PageIndex") != std::string::npos) throw Unfit("uses PageIndex");
        if (text.find("CurrentSubTab") != std::string::npos) throw Unfit("turns its pages itself");
        Json& all = page.at("componentDefinitions");
        if (Json* files = all.find("importFiles"))
            for (const Json& f : files->list)       // parts that belong to the MPC itself
            {
                if (f.text.compare(0, 11, "/usr/share/") == 0 && f.text.find("..") == std::string::npos) out_.imports.push_back(f.text);
                else throw Unfit("imports other files");
            }
        Json none;
        Json* found = all.find("localComponentDefinitions");
        Json& local = found != nullptr ? *found : none;
        std::set<std::string> overlays;
        for (Json& d : local.list) known_.insert(d.at("key").text);
        each(page, [&](Json& o) {
            const Json* handler = o.find("handler");
            if (handler != nullptr && handler->is("Show Overlay") && o.find("additionalData")) overlays.insert(o.find("additionalData")->text);
            const Json* kind = o.find("type");
            if (kind != nullptr && kind->is("Name") && o.find("handleName") != nullptr) named_ = true;
        });
        // The list of choices belongs to a parameter of the rack for good, but knob 5 is something else in every effect.
        // So parameters with choices get a stand-in. Effects share those with the same list: only one is on the screen.
        if (const Json* choices = page.find("replacementStrings"))
            for (const Json& c : choices->list)
            {
                const int n = parameter(c.at("key").text);
                if (std::any_of(choices->list.data(), &c, [&](const Json& d) { return d.at("key").text == c.at("key").text && written(d.at("value")) == written(c.at("value")); })) continue;      // twice the same
                if (n < 0 || n >= job_.directs + job_.fars || alias_.count(n)) throw Unfit("a list of choices for a parameter out of reach");
                const std::string list = written(c.at("value"));
                size_t i = 0;
                while (i < lists_.size() && (lists_[i] != list || std::any_of(out_.aliases.begin(), out_.aliases.end(), [&](auto& a) { return a.first == (int)i; }))) ++i;
                if (i == job_.aliases.size()) throw Unfit("too many parameters with choices");
                if (i == lists_.size()) lists_.push_back(list);
                alias_[n] = job_.aliases[i];
                out_.aliases.emplace_back((int)i, n);
            }
        for (Json& d : local.list)
        {
            overlay_ = overlays.count(d.at("key").text) != 0;
            part(prefix() + d.at("key").text, d.at("value"));
        }
        overlay_ = false;
        std::vector<Json>& tabs = page.at("tabs").list;
        auto place = [](const Json& t) {        // the file may have them in any order
            const Json *key = t.find("fnKeyIndex"), *sub = t.find("fnKeySubIndex");
            return (key != nullptr ? std::atoi(key->text.c_str()) * 100 : 0) + (sub != nullptr ? std::atoi(sub->text.c_str()) : 0);
        };
        std::stable_sort(tabs.begin(), tabs.end(), [&](const Json& a, const Json& b) { return place(a) < place(b); });
        for (Json& tab : tabs)
        {
            if (Json* own = tab.find("componentDefinition"))
            {
                out_.pages.push_back(prefix() + "page " + std::to_string(out_.pages.size()));
                part(out_.pages.back(), *own);
            }
            else
            {
                const std::string& name = tab.at("componentName").text;
                out_.pages.push_back(known_.count(name) ? prefix() + name : name);
            }
        }
        if (out_.pages.empty()) throw Unfit("has no pages");
        if ((int)out_.pages.size() > kMaxPages) throw Unfit("has " + std::to_string(out_.pages.size()) + " pages");
        out_.elements = countElements(out_);
        return std::move(out_);
    }

private:
    std::string prefix() const { return out_.id + " "; }

    void part(const std::string& name, Json& value)
    {
        convert(value, "");
        Json d;
        d.kind = Json::kObject;
        d.members.emplace_back("key", Json::string(name));
        d.members.emplace_back("value", std::move(value));
        out_.parts.push_back(std::move(d));
    }

    static int parameter(const std::string& s)
    {
        if (s.compare(0, 10, "Parameter ") != 0 || s.size() < 11 || s.size() > 15 || s.find_first_not_of("0123456789", 10) != std::string::npos) return -1;
        return std::atoi(s.c_str() + 10);
    }

    std::string moved(const std::string& s) const       // every "Parameter N" in it, there may be modifiers around it
    {
        std::string out;
        size_t from = 0;
        for (size_t at = 0; (at = s.find("Parameter ", from)) != std::string::npos;)
        {
            size_t end = at + 10;
            while (end < s.size() && std::isdigit((unsigned char)s[end])) ++end;
            out += s.substr(from, at + 10 - from);
            from = end;
            if (end == at + 10) continue;
            const long n = std::strtol(s.c_str() + at + 10, nullptr, 10);
            if (n >= job_.directs + job_.fars) throw Unfit("uses parameter " + std::to_string(n) + ", out of reach");
            const auto a = alias_.find((int)n);
            out += std::to_string(a != alias_.end() ? a->second : n < job_.directs ? job_.direct + (int)n : job_.far + (int)n - job_.directs);
        }
        return out + s.substr(from);
    }

    // The MPC would write the name of the rack's own parameter. The effect's names are the values of other parameters,
    // so each handle gets a companion that leads there.
    std::string companion(const std::string& handle) const
    {
        const size_t slash = handle.find_last_of('/');      // names need no modifiers
        const std::string bare = slash == std::string::npos ? handle : handle.substr(slash + 1);
        const int n = parameter(bare);
        if (n >= job_.directs + job_.farNamed) throw Unfit("shows the name of parameter " + std::to_string(n) + ", out of reach");
        if (n >= 0) return "Parameter " + std::to_string(n < job_.directs ? job_.names + n : job_.farNames + n - job_.directs);
        return bare == "Invalid" || bare.find('*') != std::string::npos ? std::string("Invalid") : "Name of " + bare;
    }

    void convert(Json& v, const std::string& key)
    {
        if (v.kind == Json::kList) { for (Json& i : v.list) convert(i, key); return; }
        if (v.kind == Json::kObject)
        {
            if (Json* number = v.find("numFrames"))
                for (const char* strip : {"filmStrip", "image"})
                {
                    Json* const picture = v.find(strip);
                    if (picture == nullptr || picture->kind != Json::kText || !isPicture(picture->text)) continue;
                    const std::string name = shelve(picture->text, std::atoi(number->text.c_str()));
                    const auto p = shelf_.pictures.find(name.substr(3));
                    if (p != shelf_.pictures.end() && p->second.keep < p->second.frames) *number = Json::number(p->second.keep);
                    for (auto& m : v.members) if (&m.second != picture && &m.second != number) convert(m.second, m.first);
                    picture->text = name;
                    return;
                }
            if (named_)
            {
                Json* map = v.find("map");
                if (map != nullptr && map->kind == Json::kList)
                {
                    std::vector<Json> more;
                    for (const Json& m : map->list)
                    {
                        const Json *k = m.find("key"), *to = m.find("value");
                        if (k == nullptr || to == nullptr || to->kind != Json::kText || k->text.find('*') != std::string::npos) continue;
                        Json extra = m;
                        extra.find("key")->text = "Name of " + k->text;
                        extra.find("value")->text = companion(to->text);
                        more.push_back(std::move(extra));
                    }
                    for (auto& m : v.members) if (&m.second != map) convert(m.second, m.first);
                    for (Json& m : map->list) convert(m, "map");
                    for (Json& m : more) map->list.push_back(std::move(m));
                    return;
                }
                Json *kind = v.find("type"), *handle = v.find("handleName");
                if (kind != nullptr && kind->is("Name") && handle != nullptr)
                {
                    kind->text = "Value";
                    const std::string to = overlay_ ? "Invalid" : companion(handle->text);     // an overlay gets only one handle
                    convertBut(v, handle);
                    handle->text = to;
                    return;
                }
            }
            for (auto& m : v.members) convert(m.second, m.first);
            return;
        }
        if (v.kind != Json::kText) return;
        if ((key == "type" || key == "additionalData") && known_.count(v.text)) v.text = prefix() + v.text;
        else if (isPicture(v.text) && key != "text") v.text = shelve(v.text, 1);
        else if (key != "text") v.text = moved(v.text);
    }
    void convertBut(Json& v, const Json* skip) { for (auto& m : v.members) if (&m.second != skip) convert(m.second, m.first); }

    std::string shelve(const std::string& picture, int frames)
    {
        if (picture[0] == '/' || picture.find("..") != std::string::npos || picture.find('\\') != std::string::npos) throw Unfit("picture outside its folder");
        const std::string name = shelf_.add(source_ + picture, frames);
        if (name.empty()) return "fx/missing.png";
        out_.pictures.insert(name);
        return "fx/" + name;
    }

    const ScreenJob& job_;
    std::vector<std::string>& lists_;
    Shelf& shelf_;
    std::string source_;
    std::set<std::string> known_;
    std::map<int, int> alias_;
    bool named_ = false, overlay_ = false;
    Taken out_;
};

void copyPicture(const Shelf::Picture& p, const std::string& to, Shelf& shelf)
{
    std::string data, thin;
    if (!read(p.from, data)) throw Trouble("cannot read " + p.from);
    if (p.keep < p.frames)
    {
        if (!thinStrip(data, p.frames, p.keep, thin)) { shelf.keepWhole(p.from, p.frames); throw Again(); }
        data.swap(thin);
    }
    std::FILE* f = std::fopen((to + ".new").c_str(), "wb");
    if (f == nullptr) throw Trouble("cannot write " + to);
    bool ok = true;
    for (size_t at = 0; ok && at < data.size(); at += 65536)
    {
        const size_t n = std::min<size_t>(65536, data.size() - at);
        ok = std::fwrite(data.data() + at, 1, n, f) == n;
        if ((shelf.copied += n) >= 65536) { shelf.copied = 0; ::usleep(500); }      // the MPC may be streaming samples from the same drive
    }
    ok = std::fclose(f) == 0 && ok;
    if (!ok || std::rename((to + ".new").c_str(), to.c_str()) != 0) throw Trouble("cannot write " + to);
}

// ----- The rack's own screen
std::string format(const char* pattern, int a, int b = 0, int c = 0, int d = 0)
{
    char t[128];
    std::snprintf(t, sizeof(t), pattern, a, b, c, d);
    return t;
}

Json pageEntry(const std::string& type, const std::string& when)
{
    static const char* const pattern = R"({"version":2,"componentData":{"version":1,"name":"","type":"","data":{"version":1,"handleName":"Data"}},"handle remapping":{"version":1,"map":[{"key":"Data","value":"Parameter 0"}]},"bounds":{"version":2,"acceptsHWFocus":"Children","showWhenDataModelInvalid":"Show","whenVisible":"Always","boundsType":"Absolute","bounds":"0 0 1280 628","additionalInvalidatingHandles":[]}})";
    Json e = Parser(pattern).all();
    e.at("componentData").at("name").text = type;
    e.at("componentData").at("type").text = type;
    e.at("bounds").at("additionalInvalidatingHandles").list.push_back(Json::string(when));
    return e;
}

struct Result { std::string tui, qlinks, list; };

std::string plainOr(const std::string& path, const std::string& other) { std::string s; return read(path, s) ? s : other; }

Result assemble(const ScreenJob& job, const std::vector<Taken>& taken, const std::vector<std::string>& lists)
{
    std::string text;
    if (!read(job.rack + "/Content/screen.json", text)) throw Trouble("Content/screen.json is missing");
    Json base = Parser(text).all();
    Json &tui = base.at("tui"), &page = tui.at("pageData"), &all = page.at("componentDefinitions");
    std::vector<Json>& parts = all.at("localComponentDefinitions").list;
    const std::vector<Json>& controls = base.at("controls").list;

    size_t pages = 1;
    for (const Taken& t : taken)
    {
        pages = std::max(pages, t.pages.size());
        for (const Json& p : t.parts) parts.push_back(p);
        for (const std::string& i : t.imports)
        {
            std::vector<Json>& files = all.at("importFiles").list;
            if (std::none_of(files.begin(), files.end(), [&](const Json& f) { return f.text == i; })) files.push_back(Json::string(i));
        }
    }
    for (size_t i = 0; i < lists.size(); ++i)
    {
        Json c;
        c.kind = Json::kObject;
        c.members.emplace_back("key", Json::string("Parameter " + std::to_string(job.aliases[i])));
        c.members.emplace_back("value", Parser(lists[i]).all());
        page.at("replacementStrings").list.push_back(std::move(c));
    }

    std::vector<Json>& tabs = page.at("tabs").list;
    std::vector<Json>& links = base.at("qlinks").at("Screen Mode Q-Links").at("map").list;
    const auto tab = std::find_if(tabs.begin(), tabs.end(), [](const Json& t) { return t.at("tabName").is("EFFECT"); });
    const auto link = std::find_if(links.begin(), links.end(), [](const Json& l) { return l.at("Tab").text == "2"; });
    if (tab == tabs.end() || link == links.end()) throw Trouble("Content/screen.json does not fit");
    // Pages 1 to 8 are under EFFECT, 9 to 22 under two keys more, the rest takes the place of CONTROLS from page 3 on
    // while such an effect is selected: its own pages lead to all of its parameters.
    const Json effectTab = *tab, effectLink = *link;
    tabs.erase(tab);
    links.erase(link);
    // Screen 0 is no screen. An effect without this page shows something else.
    auto fill = [&](std::vector<Json>& children, size_t number, const std::string& other) {
        children.clear();
        auto covered = [&](size_t k) { return k > 0 && k <= taken.size() && taken[k - 1].pages.size() > number; };
        for (size_t k = 0; k <= taken.size(); ++k)
        {
            if (covered(k)) continue;
            size_t last = k;
            while (last < taken.size() && !covered(last + 1)) ++last;
            // The MPC hides a range of a single step.
            children.push_back(pageEntry(other, k == last ? format("IndexedEnabling/%d/%d/Parameter %d", (int)k, job.skins, job.skin)
                                                          : format("RangedEnabling/%d/%d/%d/Parameter %d", (int)k, (int)last, job.skins, job.skin)));
            k = last;
        }
        for (size_t k = 1; k <= taken.size(); ++k)
            if (covered(k)) children.push_back(pageEntry(taken[k - 1].pages[number], format("IndexedEnabling/%d/%d/Parameter %d", (int)k, job.skins, job.skin)));
    };
    std::set<size_t> there{0};          // numbers of the controls that are among the parts
    auto other = [&](size_t n) {
        n = std::min(n, controls.size() - 1);       // the last one only says that there is no more
        if (there.insert(n).second) parts.push_back(controls[n]);
        return controls[n].at("key").text;
    };
    int keys = 0;
    for (const Json& t : tabs) keys = std::max(keys, std::atoi(t.at("fnKeyIndex").text.c_str()) + 1);
    for (size_t number = 0; number < std::min(pages, (size_t)kEffectPages); ++number)
    {
        const int sub = (int)number % kPerKey, more = (int)number / kPerKey, key = more == 0 ? std::atoi(effectTab.at("fnKeyIndex").text.c_str()) : keys + more - 1;
        Json t = effectTab, l = effectLink;
        if (more > 0) t.at("tabName") = Json::string("EFFECT " + std::to_string(kPerKey * more + 1) + "+");
        t.at("fnKeyIndex") = Json::number(key);
        t.at("fnKeySubIndex") = Json::number(sub);
        l.at("Tab") = Json::number(key + 1);
        l.at("SubTab") = Json::number(sub + 1);
        for (auto& q : l.at("Q-Links").members)
        {
            const int n = std::atoi(q.second.text.c_str()) + 16 * (int)number - job.direct;
            if (std::atoi(q.second.text.c_str()) >= 0) q.second = Json::number(n < job.directs ? job.direct + n : job.far + n - job.directs);
        }
        fill(t.at("componentDefinition").at("componentsData").list, number, other(number));
        tabs.push_back(std::move(t));
        links.push_back(std::move(l));
    }
    for (size_t number = kEffectPages; number < pages; ++number)
        for (Json& t : tabs)
            if (t.at("tabName").is("CONTROLS") && t.at("fnKeySubIndex").text == std::to_string(number - kEffectPages + 2))
                fill(t.at("componentDefinition").at("componentsData").list, number, other(number - kEffectPages + 2));
    auto place = [](const Json& j, const char* a, const char* b) { return std::atoi(j.at(a).text.c_str()) * 100 + std::atoi(j.at(b).text.c_str()); };
    std::stable_sort(tabs.begin(), tabs.end(), [&](const Json& a, const Json& b) { return place(a, "fnKeyIndex", "fnKeySubIndex") < place(b, "fnKeyIndex", "fnKeySubIndex"); });
    std::stable_sort(links.begin(), links.end(), [&](const Json& a, const Json& b) { return place(a, "Tab", "SubTab") < place(b, "Tab", "SubTab"); });

    Result r;
    r.tui = written(tui);
    r.qlinks = written(base.at("qlinks"));
    r.list = hash(r.tui) + "\n";
    for (const Taken& t : taken)
    {
        r.list += t.folder + "\t";
        for (size_t i = 0; i < t.aliases.size(); ++i) r.list += (i ? "," : "") + std::to_string(t.aliases[i].first) + "=" + std::to_string(t.aliases[i].second);
        r.list += "\n";
    }
    return r;
}

std::string stamp(const std::string& effect)      // changes when the effect is updated
{
    struct stat a, b;
    if (::stat((effect + "/Plugin Skins/TUI.json").c_str(), &a) != 0) return "";
    if (::stat((effect + "/plugin.json").c_str(), &b) != 0) b.st_size = 0;
    return baseName(effect) + "\t" + std::to_string((long long)a.st_size) + "\t" + std::to_string((long long)a.st_mtime) + "\t" + std::to_string((long long)b.st_size);
}

// While an effect is read its name stands in a file. Found there by a later run, the MPC went down or was switched off.
// The second time for the same state of the same effect it is left out.
class Watch
{
public:
    Watch(const ScreenJob& job) : busy_(job.rack + "/Content/screens.busy"), tried_(job.rack + "/Content/screens.tried"), run_(job.run)
    {
        std::string text;
        if (read(tried_, text)) { std::istringstream in(text); for (std::string l; std::getline(in, l);) ++count_[l]; }
        if (!read(busy_, text)) return;
        const size_t end = text.find('\n');
        const std::string who = end == std::string::npos ? "" : text.substr(end + 1);
        if (!who.empty() && text.substr(0, end) != run_)
        {
            ++count_[who];
            std::ofstream(tried_, std::ios::app) << who << "\n";
        }
        std::remove(busy_.c_str());
    }
    ~Watch() { std::remove(busy_.c_str()); }
    bool twice(const std::string& s) const { const auto i = count_.find(s); return i != count_.end() && i->second >= 2; }
    void begin(const std::string& s) const { save(busy_, run_ + "\n" + s); }

private:
    std::string busy_, tried_, run_;
    std::map<std::string, int> count_;
};

} // namespace

std::set<std::string> lines(const std::string& path)
{
    std::set<std::string> out;
    std::string text;
    if (read(path, text)) { std::istringstream in(text); for (std::string l; std::getline(in, l);) if (!l.empty()) out.insert(l); }
    return out;
}

std::vector<std::string> waitingScreens(const std::string& rack)
{
    const std::set<std::string> all = lines(rack + "/Content/screens.waiting");
    return {all.begin(), all.end()};
}

bool useScreen(const std::string& rack, const std::string& effect)
{
    const std::string file = rack + "/Content/screens.used";
    if (!lines(rack + "/Content/screens.waiting").count(effect)) return false;
    std::set<std::string> used = lines(file);
    if (!used.insert(effect).second) return false;      // asked for already
    std::string text;
    for (const std::string& u : used) text += u + "\n";
    try { save(file, text); } catch (const std::exception&) { return false; }
    return true;
}

Screens takeScreens(const ScreenJob& job)
{
    const std::string content = job.rack + "/Content/", skins = job.rack + "/Plugin Skins/";
    try
    {
        std::vector<std::pair<std::string, std::string>> effects;       // stamp, folder
        for (const std::string& e : job.effects)
        {
            const std::string s = stamp(e);
            if (!s.empty()) effects.emplace_back(s, e);
        }
        std::sort(effects.begin(), effects.end());
        std::string state = std::string(kFormat) + "\n", before;
        for (const auto& e : effects) state += e.first + "\n";
        const std::set<std::string> used = lines(content + "screens.used");
        for (const std::string& u : used) state += "used\t" + u + "\n";
        const bool known = read(content + "screens.txt", before);
        std::string tuiNow, listNow;
        const bool fits = read(skins + "TUI.json", tuiNow) && read(content + "skins.txt", listNow) && listNow.compare(0, 17, hash(tuiNow) + "\n") == 0;
        if (known && fits && before.compare(0, state.size(), state) == 0)
        {   // What is left of older screens. A rack that is still open in this run may be showing them.
            if (before.substr(state.size()) == job.run) return Screens::kCurrent;
            std::set<std::string> used;
            if (DIR* d = opendir((skins + "fx").c_str()))
            {
                std::vector<std::string> old;
                while (const dirent* e = readdir(d)) if (e->d_name[0] != '.' && tuiNow.find("\"fx/" + std::string(e->d_name) + "\"") == std::string::npos) old.push_back(e->d_name);
                closedir(d);
                for (const std::string& o : old) if (isFolder(skins + "fx/" + o)) removeFolder(skins + "fx/" + o); else ::unlink((skins + "fx/" + o).c_str());
            }
            return Screens::kCurrent;
        }
        if (!known && effects.empty()) return Screens::kCurrent;

        job.progress(0, (int)effects.size());
        Watch watch(job);
        Shelf shelf;
        for (int round = 0;; ++round) try
        {
        std::vector<Taken> taken;
        std::map<std::string, std::string> source;      // id, folder
        for (const auto& e : effects)
        {
            if (job.stop()) throw Stopped();
            const std::string name = baseName(e.second);
            try
            {
                if (watch.twice(e.first)) throw Unfit("the MPC went down twice while it was read");
                watch.begin(e.first);
                std::vector<std::string> unused;        // the real numbers follow when it is clear who comes along
                Taken t = Adoption(job, e.second, hash(kFormat + e.first), unused, shelf).run();
                source[t.id] = e.second;
                taken.push_back(std::move(t));
            }
            catch (const Unfit& u) { if (round == 0) job.log("  screen of " + name + " left out: " + u.what()); }
        }
        // Which screens wait until their effect is used: the ones that make opening the rack slow.
        std::string waiting;
        std::stable_sort(taken.begin(), taken.end(), [](const Taken& a, const Taken& b) { return a.elements < b.elements; });
        long long elements = 0;
        int waits = 0;
        taken.erase(std::remove_if(taken.begin(), taken.end(), [&](const Taken& t) {
            if (used.count(t.folder)) return false;
            if (t.elements <= job.elements && elements + t.elements <= job.allElements) { elements += t.elements; return false; }
            if (round == 0) job.log("  screen of " + t.folder + " waits until the effect is used: " + std::to_string(t.elements) + " elements");
            waiting += t.folder + "\n";
            ++waits;
            return true;
        }), taken.end());
        std::set<std::string> all;
        auto weight = [&](const std::set<std::string>& names) {       // of the pictures that are not there yet
            unsigned long long sum = 0;
            for (const std::string& n : names) if (!all.count(n)) sum += shelf.pictures[n].memory;
            return sum;
        };
        // Those that were waited for come first, then the small ones, so that as many as possible fit.
        std::stable_sort(taken.begin(), taken.end(), [&](const Taken& a, const Taken& b) {
            const bool first = used.count(a.folder) != 0, second = used.count(b.folder) != 0;
            return first != second ? first : weight(a.pictures) < weight(b.pictures);
        });
        std::vector<std::string> lists;
        std::vector<Taken> chosen;
        unsigned long long memory = 0, disk = 0;
        const unsigned long long limit = std::min(job.memory, std::strtoull(plainOr(content + "screens.limit", "18446744073709551615").c_str(), nullptr, 10));
        for (Taken& t : taken)
        {
            if (job.stop()) throw Stopped();
            const size_t had = lists.size();
            try
            {
                if (memory + weight(t.pictures) > limit) throw Unfit("not enough memory for its pictures");
                if ((int)chosen.size() + 1 >= job.skins) throw Unfit("too many screens");
                Taken again = Adoption(job, source[t.id], t.id, lists, shelf).run();
                memory += weight(again.pictures);
                for (const std::string& p : again.pictures) if (all.insert(p).second && !isFile(skins + "fx/" + p)) disk += shelf.pictures[p].disk;
                chosen.push_back(std::move(again));
            }
            catch (const Unfit& u) { lists.resize(had); if (round == 0) job.log("  screen of " + t.folder + " left out: " + u.what()); }
        }
        // By number of pages: the effects without a certain page then stand in one row, and what they show there
        // instead is needed only once. The MPC builds every element of the screen when it opens it.
        std::stable_sort(chosen.begin(), chosen.end(), [](const Taken& a, const Taken& b) { return a.pages.size() < b.pages.size(); });
        const Result r = assemble(job, chosen, lists);

        struct statvfs drive;
        if (::statvfs(job.rack.c_str(), &drive) == 0 && (unsigned long long)drive.f_bavail * drive.f_frsize < disk + disk / 4 + (64ull << 20)) throw Trouble("the drive is full");
        makeFolders(skins + "fx", job.rack.size() + 1);
        int done = 0;
        for (const Taken& t : chosen)
        {
            for (const std::string& p : t.pictures)
            {
                if (job.stop()) throw Stopped();
                if (!isFile(skins + "fx/" + p)) copyPicture(shelf.pictures[p], skins + "fx/" + p, shelf);
            }
            job.progress(++done, (int)effects.size());
        }
        if (job.stop()) throw Stopped();
        // Everything is on the drive before the first old file gives way.
        state += job.run;
        const std::string trial = "\n" + std::to_string(memory);
        const std::pair<std::string, const std::string*> files[] = {{content + "screens.trial", &trial}, {content + "screens.waiting", &waiting}, {skins + "Q-Links.json", &r.qlinks}, {content + "skins.txt", &r.list}, {skins + "TUI.json", &r.tui}, {content + "screens.txt", &state}};
        for (const auto& f : files) save(f.first + ".new", *f.second);
        for (const auto& f : files) if (std::rename((f.first + ".new").c_str(), f.first.c_str()) != 0) throw Trouble("cannot replace " + f.first);
        job.log("SCREENS of " + std::to_string(chosen.size()) + " of " + std::to_string(effects.size()) + " effects taken over, " + std::to_string(waits) + " wait, pictures " + std::to_string(memory >> 20) + " MB");
        return Screens::kReady;
        }
        catch (const Again&) {}         // ends: each round marks a picture that stays whole
    }
    catch (const Stopped&) {}       // what is complete stays and is used the next time
    catch (const std::exception& e)
    {
        job.log(std::string("SCREENS not taken over: ") + e.what());
        for (const char* f : {"Content/screens.trial.new", "Content/screens.waiting.new", "Plugin Skins/Q-Links.json.new", "Content/skins.txt.new", "Plugin Skins/TUI.json.new", "Content/screens.txt.new"}) std::remove((job.rack + "/" + f).c_str());
        return Screens::kFailed;
    }
    return Screens::kStopped;
}

bool startScreens(const std::string& rack, const std::string& run)
{
    const std::string content = rack + "/Content/", skins = rack + "/Plugin Skins/";
    std::string trial;
    if (!read(content + "screens.trial", trial)) return true;
    const size_t end = std::min(trial.find('\n'), trial.size());
    const std::string before = trial.substr(0, end);
    try
    {
        if (before.empty() || before == run) { save(content + "screens.trial", run + trial.substr(end)); return true; }
        const unsigned long long memory = std::strtoull(trial.c_str() + end, nullptr, 10);
        save(content + "screens.limit", std::to_string(memory / 2));
        std::string text;
        if (!read(content + "screen.json", text)) return true;
        const Json base = Parser(text).all();
        save(skins + "Q-Links.json", written(base.at("qlinks")));
        save(skins + "TUI.json", written(base.at("tui")));
        for (const char* f : {"skins.txt", "screens.txt", "screens.waiting", "screens.trial"}) std::remove((content + f).c_str());
        return false;
    }
    catch (const std::exception&) { return true; }      // the drive cannot be written: nothing new gets there either
}

void trialPassed(const std::string& rack) { std::remove((rack + "/Content/screens.trial").c_str()); }

std::vector<TakenScreen> readScreens(const std::string& rack)
{
    std::vector<TakenScreen> out;
    std::string all, tui, line;
    if (!read(rack + "/Content/skins.txt", all) || !read(rack + "/Plugin Skins/TUI.json", tui)) return out;
    std::istringstream list(all);
    if (!std::getline(list, line) || line != hash(tui)) return out;
    for (; std::getline(list, line);)
    {
        const size_t tab = line.find('\t');
        TakenScreen t;
        t.folder = line.substr(0, tab);
        std::istringstream pairs(tab == std::string::npos ? "" : line.substr(tab + 1));
        int a = 0, p = 0;
        for (std::string s; std::getline(pairs, s, ',');) if (std::sscanf(s.c_str(), "%d=%d", &a, &p) == 2) t.aliases.emplace_back(a, p);
        out.push_back(t);
    }
    return out;
}

} // namespace rack
