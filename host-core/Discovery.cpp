// SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE-EXCEPTIONS.md)
#include "Discovery.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <map>
#include <strings.h>
#include <sys/stat.h>

namespace rack {
namespace {

constexpr size_t kMaxManifest = 1 << 20;
constexpr int kMaxDepth = 32;

// Just enough JSON for a manifest: the scalar members of the top-level object. Nested values are checked and skipped.
class Manifest
{
public:
    bool parse(const std::string& text)
    {
        s_ = &text;
        pos_ = text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
        space();
        if (peek() != '{' || !value(0, nullptr)) return false;
        space();
        return pos_ == text.size();
    }
    bool has(const char* key) const { return values_.count(key) != 0; }
    std::string text(const char* key) const { auto i = values_.find(key); return i == values_.end() ? std::string() : i->second; }

private:
    char peek() const { return pos_ < s_->size() ? (*s_)[pos_] : '\0'; }
    void space() { while (pos_ < s_->size() && std::isspace((unsigned char)(*s_)[pos_])) ++pos_; }
    bool take(char c) { space(); if (peek() != c) return false; ++pos_; return true; }

    static void utf8(std::string& out, unsigned c)
    {
        if (c < 0x80) { out += (char)c; return; }
        if (c < 0x800) { out += (char)(0xC0 | (c >> 6)); }
        else if (c < 0x10000) { out += (char)(0xE0 | (c >> 12)); out += (char)(0x80 | ((c >> 6) & 63)); }
        else { out += (char)(0xF0 | (c >> 18)); out += (char)(0x80 | ((c >> 12) & 63)); out += (char)(0x80 | ((c >> 6) & 63)); }
        out += (char)(0x80 | (c & 63));
    }
    bool hex4(unsigned& c)
    {
        c = 0;
        for (int i = 0; i < 4; ++i, ++pos_)
        {
            const char h = peek();
            if (!std::isxdigit((unsigned char)h)) return false;
            c = c * 16 + (unsigned)(h <= '9' ? h - '0' : (h | 32) - 'a' + 10);
        }
        return true;
    }
    bool string(std::string& out)
    {
        if (!take('"')) return false;
        while (pos_ < s_->size())
        {
            const char c = (*s_)[pos_++];
            if (c == '"') return true;
            if (c != '\\') { out += c; continue; }
            const char e = peek();
            ++pos_;
            switch (e)
            {
                case '"': case '\\': case '/': out += e; break;
                case 'b': case 'f': case 'n': case 'r': case 't': out += ' '; break;     // names go on one line
                case 'u':
                {
                    unsigned c1 = 0, c2 = 0;
                    if (!hex4(c1)) return false;
                    if (c1 >= 0xD800 && c1 < 0xDC00)
                    {
                        if (s_->compare(pos_, 2, "\\u") != 0) return false;
                        pos_ += 2;
                        if (!hex4(c2) || c2 < 0xDC00 || c2 > 0xDFFF) return false;
                        c1 = 0x10000 + ((c1 - 0xD800) << 10) + (c2 - 0xDC00);
                    }
                    utf8(out, c1);
                    break;
                }
                default: return false;
            }
        }
        return false;
    }
    bool value(int depth, std::string* scalar)
    {
        if (depth > kMaxDepth) return false;
        space();
        const char c = peek();
        if (c == '"') { std::string t; if (!string(t)) return false; if (scalar) *scalar = t; return true; }
        if (c == '{' || c == '[')
        {
            const char end = c == '{' ? '}' : ']';
            ++pos_;
            if (take(end)) return true;
            do
            {
                std::string key, v;
                if (c == '{' && (!string(key) || !take(':'))) return false;
                space();
                const char first = peek();
                if (!value(depth + 1, &v)) return false;
                if (depth == 0 && c == '{' && first != '{' && first != '[') values_[key] = v;
            } while (take(','));
            return take(end);
        }
        const size_t start = pos_;      // number, true, false, null
        while (std::isalnum((unsigned char)peek()) || peek() == '-' || peek() == '+' || peek() == '.') ++pos_;
        if (scalar) *scalar = s_->substr(start, pos_ - start);
        return pos_ > start;
    }

    const std::string* s_ = nullptr;
    size_t pos_ = 0;
    std::map<std::string, std::string> values_;
};

bool readFile(const std::string& path, std::string& out)
{
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (f == nullptr) return false;
    char buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0 && out.size() <= kMaxManifest) out.append(buf, n);
    std::fclose(f);
    return out.size() <= kMaxManifest;
}

std::string realPath(const std::string& path)
{
    char* r = ::realpath(path.c_str(), nullptr);
    const std::string s = r != nullptr ? r : "";
    std::free(r);
    return s;
}

bool isEffect(const Manifest& m)    // the MPC's rules: instrument by default, isInstrument wins over kind
{
    if (m.has("isInstrument")) return m.text("isInstrument") == "false";
    return strcasecmp(m.text("kind").c_str(), "effect") == 0;
}

} // namespace

ScanResult scanFolder(const std::string& root, const std::string& fileKey, const std::string& skipFolder)
{
    ScanResult result;
    DIR* dir = opendir(root.c_str());
    if (dir == nullptr) return result;
    const std::string skip = skipFolder.empty() ? skipFolder : realPath(skipFolder);
    while (const dirent* entry = readdir(dir))
    {
        FoundPlugin p;
        p.folder = entry->d_name;
        if (p.folder[0] == '.') continue;       // also the "._" files macOS leaves on USB drives
        p.root = root;
        const std::string path = root + "/" + p.folder;
        std::string text;
        if (!readFile(path + "/plugin.json", text)) continue;
        const std::string real = realPath(path);
        if (real == skip) continue;
        ++result.folders;

        Manifest m;
        if (!m.parse(text) || !isEffect(m)) continue;
        p.name = m.text("name");
        p.manufacturer = m.text("manufacturer");
        const bool split = m.has("file32") || m.has("file64");
        std::string file = m.text(fileKey.c_str());
        if (file.empty() && !split) file = m.text("file");
        if (p.name.empty() || file.empty() || file[0] == '/') continue;
        p.file = realPath(path + "/" + file);
        struct stat st;
        // The library must lie inside the plugin folder, as the MPC demands too.
        if (p.file.compare(0, real.size() + 1, real + "/") != 0 || stat(p.file.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
        result.effects.push_back(p);
    }
    closedir(dir);
    std::sort(result.effects.begin(), result.effects.end(), [](const FoundPlugin& a, const FoundPlugin& b) {
        const int c = strcasecmp(a.name.c_str(), b.name.c_str());
        return c != 0 ? c < 0 : a.folder < b.folder;
    });
    return result;
}

} // namespace rack
