// SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE-EXCEPTIONS.md)
#include "Strip.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace rack {
namespace {

using Bytes = std::vector<uint8_t>;
constexpr size_t kMaxPicture = 256u << 20;

constexpr uint16_t kLengthBase[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
constexpr uint8_t kLengthBits[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
constexpr uint16_t kFarBase[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
constexpr uint8_t kFarBits[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};

unsigned reversed(unsigned code, int bits)
{
    unsigned r = 0;
    for (int i = 0; i < bits; ++i) r |= (code >> i & 1u) << (bits - 1 - i);
    return r;
}

struct Code     // Huffman code: a table for all codes, 15 bits at most
{
    static constexpr int kBits = 15;
    std::vector<uint16_t> table;        // symbol << 4 | length; 0: no such code
    int bits = 0;
    bool build(const uint8_t* lengths, int count)
    {
        int number[kBits + 1] = {0};
        bits = 0;
        for (int i = 0; i < count; ++i) if (lengths[i] != 0) { ++number[lengths[i]]; bits = std::max(bits, (int)lengths[i]); }
        if (bits == 0) { bits = 1; table.assign(2, 0); return true; }
        unsigned next[kBits + 2] = {0}, code = 0;
        for (int b = 1; b <= kBits; ++b)
        {
            next[b] = code;
            code += (unsigned)number[b];
            if (code > 1u << b) return false;
            code <<= 1;
        }
        table.assign((size_t)1 << bits, 0);
        for (int i = 0; i < count; ++i)
        {
            const int n = lengths[i];
            if (n == 0) continue;
            for (size_t at = reversed(next[n]++, n); at < table.size(); at += (size_t)1 << n) table[at] = (uint16_t)(i << 4 | n);
        }
        return true;
    }
};

class Inflater
{
public:
    Inflater(const Bytes& in, Bytes& out) : in_(in), out_(out) {}
    bool run()      // zlib data that fills out exactly
    {
        if (in_.size() < 6 || (in_[0] & 15) != 8 || (in_[0] << 8 | in_[1]) % 31 != 0 || (in_[1] & 32) != 0) return false;
        pos_ = 2;
        for (bool last = false; !last;)
        {
            last = take(1) != 0;
            const unsigned kind = take(2);
            if (kind == 0 ? !stored() : kind == 1 ? !fixed() : kind == 2 ? !dynamic() : true) return false;
            if (over_) return false;
        }
        return at_ == out_.size();
    }

private:
    void fill()
    {
        while (count_ <= 56)
        {
            if (pos_ < in_.size()) hold_ |= (uint64_t)in_[pos_] << count_;
            else if (pos_ > in_.size() + 16) { over_ = true; return; }
            ++pos_;
            count_ += 8;
        }
    }
    unsigned take(int n)
    {
        if (count_ < n) fill();
        const unsigned v = (unsigned)(hold_ & ((1ull << n) - 1));
        hold_ >>= n;
        count_ -= n;
        return v;
    }
    int symbol(const Code& c)
    {
        if (count_ < Code::kBits) fill();
        const uint16_t e = c.table[(size_t)(hold_ & ((1ull << c.bits) - 1))];
        const int n = e & 15;
        if (n == 0 || over_) return -1;
        hold_ >>= n;
        count_ -= n;
        return e >> 4;
    }
    bool stored()
    {
        take(count_ & 7);
        const unsigned n = take(16), check = take(16);
        if ((n ^ check) != 0xFFFF || n > out_.size() - at_) return false;
        for (unsigned i = 0; i < n; ++i) out_[at_++] = (uint8_t)take(8);
        return !over_;
    }
    bool fixed()
    {
        uint8_t l[288], d[30];
        for (int i = 0; i < 288; ++i) l[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
        std::memset(d, 5, sizeof(d));
        return literal_.build(l, 288) && far_.build(d, 30) && block();
    }
    bool dynamic()
    {
        static constexpr uint8_t order[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
        const int nl = (int)take(5) + 257, nd = (int)take(5) + 1, nc = (int)take(4) + 4;
        uint8_t lengths[320] = {0}, small[19] = {0};
        for (int i = 0; i < nc; ++i) small[order[i]] = (uint8_t)take(3);
        Code c;
        if (nl > 286 || nd > 30 || !c.build(small, 19)) return false;
        for (int i = 0; i < nl + nd;)
        {
            const int s = symbol(c);
            if (s < 0) return false;
            if (s < 16) { lengths[i++] = (uint8_t)s; continue; }
            if (s == 16 && i == 0) return false;
            const uint8_t v = s == 16 ? lengths[i - 1] : 0;
            int n = s == 16 ? 3 + (int)take(2) : s == 17 ? 3 + (int)take(3) : 11 + (int)take(7);
            if (i + n > nl + nd) return false;
            while (n-- > 0) lengths[i++] = v;
        }
        return literal_.build(lengths, nl) && far_.build(lengths + nl, nd) && block();
    }
    bool block()
    {
        uint8_t* const out = out_.data();
        const size_t size = out_.size();
        for (;;)
        {
            const int s = symbol(literal_);
            if (s < 0) return false;
            if (s < 256) { if (at_ == size) return false; out[at_++] = (uint8_t)s; continue; }
            if (s == 256) return true;
            if (s > 285) return false;
            const size_t n = kLengthBase[s - 257] + (size_t)take(kLengthBits[s - 257]);
            const int d = symbol(far_);
            if (d < 0 || d > 29) return false;
            const size_t back = kFarBase[d] + (size_t)take(kFarBits[d]);
            if (back > at_ || n > size - at_) return false;
            if (back >= n) std::memcpy(out + at_, out + at_ - back, n);
            else for (size_t i = 0; i < n; ++i) out[at_ + i] = out[at_ + i - back];
            at_ += n;
        }
    }

    const Bytes& in_;
    Bytes& out_;
    size_t pos_ = 0, at_ = 0;
    uint64_t hold_ = 0;
    int count_ = 0;
    bool over_ = false;
    Code literal_, far_;
};

class Deflater      // one block with the fixed codes; quick, and good enough for pictures with much empty space
{
public:
    static std::string run(const Bytes& in)
    {
        Deflater d;
        d.out_ = "\x78\x01";
        d.put(1, 1);
        d.put(1, 2);
        std::vector<int64_t> last((size_t)1 << kHash, -1), before(kWindow, -1);
        const size_t n = in.size();
        auto slot = [&](size_t i) { return (uint32_t)((uint32_t)in[i] | (uint32_t)in[i + 1] << 8 | (uint32_t)in[i + 2] << 16 | (uint32_t)in[i + 3] << 24) * 2654435761u >> (32 - kHash); };
        auto enter = [&](size_t i) { if (i + 4 <= n) { const uint32_t h = slot(i); before[i % kWindow] = last[h]; last[h] = (int64_t)i; } };
        for (size_t i = 0; i < n;)
        {
            size_t best = 0, back = 0;
            if (i + 4 <= n)
            {
                const size_t most = std::min<size_t>(258, n - i);
                int64_t c = last[slot(i)];
                for (int tries = 0; tries < 6 && c >= 0 && i - (size_t)c <= kWindow - 1; ++tries)
                {
                    size_t len = 0;
                    while (len < most && in[(size_t)c + len] == in[i + len]) ++len;
                    if (len > best) { best = len; back = i - (size_t)c; }
                    if (len == most) break;
                    c = before[(size_t)c % kWindow];
                }
            }
            if (best < 4) { d.literal(in[i]); enter(i++); continue; }
            d.match((int)best, (int)back);
            for (size_t k = 0; k < best; ++k) if (k < 8 || k + 8 >= best) enter(i + k);      // not all of a long run
            i += best;
        }
        d.literal(256);
        while (d.count_ > 0) { d.out_ += (char)(d.hold_ & 255); d.hold_ >>= 8; d.count_ -= 8; }
        uint32_t a = 1, b = 0;
        for (size_t i = 0; i < n;)
        {
            for (const size_t end = std::min(n, i + 5552); i < end; ++i) { a += in[i]; b += a; }
            a %= 65521; b %= 65521;
        }
        for (const int shift : {24, 16, 8, 0}) d.out_ += (char)((b << 16 | a) >> shift);
        return std::move(d.out_);
    }

private:
    static constexpr int kHash = 16;
    static constexpr size_t kWindow = 32768;
    void put(unsigned v, int bits)
    {
        hold_ |= (uint64_t)v << count_;
        count_ += bits;
        while (count_ >= 8) { out_ += (char)(hold_ & 255); hold_ >>= 8; count_ -= 8; }
    }
    void literal(int s)
    {
        if (s < 144) put(reversed(0x30u + (unsigned)s, 8), 8);
        else if (s < 256) put(reversed(0x190u + (unsigned)s - 144, 9), 9);
        else if (s < 280) put(reversed((unsigned)s - 256, 7), 7);
        else put(reversed(0xC0u + (unsigned)s - 280, 8), 8);
    }
    void match(int length, int back)
    {
        int l = 28, f = 29;
        while (kLengthBase[l] > length) --l;
        while (kFarBase[f] > back) --f;
        literal(257 + l);
        put((unsigned)(length - kLengthBase[l]), kLengthBits[l]);
        put(reversed((unsigned)f, 5), 5);
        put((unsigned)(back - kFarBase[f]), kFarBits[f]);
    }
    std::string out_;
    uint64_t hold_ = 0;
    int count_ = 0;
};

uint32_t big(const char* p) { const auto* u = (const uint8_t*)p; return (uint32_t)u[0] << 24 | (uint32_t)u[1] << 16 | (uint32_t)u[2] << 8 | u[3]; }
void putBig(std::string& out, uint32_t v) { for (int s = 24; s >= 0; s -= 8) out += (char)(v >> s); }

void chunk(std::string& out, const char* kind, const std::string& data)
{
    putBig(out, (uint32_t)data.size());
    const size_t from = out.size();
    out += kind;
    out += data;
    uint32_t table[256], crc = ~0u;
    for (uint32_t i = 0; i < 256; ++i) { uint32_t c = i; for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ c >> 1 : c >> 1; table[i] = c; }
    for (size_t i = from; i < out.size(); ++i) crc = table[(crc ^ (uint8_t)out[i]) & 255] ^ crc >> 8;
    putBig(out, ~crc);
}

int paeth(int a, int b, int c)
{
    const int pa = std::abs(b - c), pb = std::abs(a - c), pc = std::abs(a + b - 2 * c);
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}
int guess(int filter, int left, int up, int corner)
{
    return filter == 0 ? 0 : filter == 1 ? left : filter == 2 ? up : filter == 3 ? (left + up) / 2 : paeth(left, up, corner);
}

} // namespace

bool pngInfo(const std::string& png, PngInfo& info)
{
    if (png.size() < 33 || std::memcmp(png.data(), "\x89PNG\r\n\x1a\n\0\0\0\rIHDR", 16) != 0) return false;
    info.width = big(png.data() + 16);
    info.height = big(png.data() + 20);
    info.simple = png[24] == 8 && png[28] == 0;
    return info.width > 0 && info.height > 0;
}

int fewerFrames(int frames) { return frames < 64 ? frames : (frames / (frames / 32) - 1) | 1; }

bool thinStrip(const std::string& png, int frames, int keep, std::string& out)
{
    PngInfo info;
    if (!pngInfo(png, info) || !info.simple || frames < 2 || keep < 2 || keep > frames || info.height % (unsigned)frames != 0) return false;
    const int colour = png[25];
    const size_t pixel = colour == 0 || colour == 3 ? 1 : colour == 2 ? 3 : colour == 4 ? 2 : colour == 6 ? 4 : 0;
    if (pixel == 0 || (unsigned long long)info.width * info.height * 4 > kMaxPicture) return false;
    Bytes packed;
    std::string extra;                      // palette and transparency
    for (size_t at = 8;;)
    {
        if (png.size() - at < 12) return false;
        const size_t n = big(png.data() + at);
        if (n > png.size() - at - 12) return false;
        const std::string kind = png.substr(at + 4, 4);
        if (kind == "IEND") break;
        if (kind == "IDAT") packed.insert(packed.end(), png.begin() + (long)at + 8, png.begin() + (long)(at + 8 + n));
        else if (kind == "PLTE" || kind == "tRNS" || kind == "sRGB" || kind == "gAMA") extra += png.substr(at, n + 12);
        at += n + 12;
    }
    const size_t row = info.width * pixel + 1, tall = info.height / (unsigned)frames;     // each row starts with its filter
    Bytes raw(row * info.height);
    if (!Inflater(packed, raw).run()) return false;
    for (size_t y = 0; y < info.height; ++y)        // take the filters off
    {
        uint8_t* const r = raw.data() + y * row + 1;
        const uint8_t* const up = y > 0 ? r - row : nullptr;
        const int filter = r[-1];
        if (filter > 4) return false;
        if (filter == 0) continue;
        for (size_t x = 0; x < row - 1; ++x)
            r[x] = (uint8_t)(r[x] + guess(filter, x >= pixel ? r[x - pixel] : 0, up ? up[x] : 0, up && x >= pixel ? up[x - pixel] : 0));
    }
    Bytes thin(row * tall * (size_t)keep);
    const uint8_t* up = nullptr;
    for (int k = 0; k < keep; ++k)
    {
        const size_t frame = ((size_t)k * (size_t)(frames - 1) * 2 + (size_t)(keep - 1)) / ((size_t)(keep - 1) * 2);     // rounded
        for (size_t y = 0; y < tall; ++y)       // and on again, as the maker chose them
        {
            const uint8_t* const r = raw.data() + (frame * tall + y) * row + 1;
            uint8_t* const to = thin.data() + ((size_t)k * tall + y) * row + 1;
            const int filter = to[-1] = r[-1];
            for (size_t x = 0; x < row - 1; ++x)
                to[x] = (uint8_t)(r[x] - guess(filter, x >= pixel ? r[x - pixel] : 0, up ? up[x] : 0, up && x >= pixel ? up[x - pixel] : 0));
            up = r;
        }
    }
    raw = Bytes();
    out = png.substr(0, 8);
    std::string head = png.substr(16, 13);
    const uint32_t height = (uint32_t)(tall * (size_t)keep);
    for (int i = 0; i < 4; ++i) head[4 + (size_t)i] = (char)(height >> (24 - 8 * i));
    chunk(out, "IHDR", head);
    out += extra;
    chunk(out, "IDAT", Deflater::run(thin));
    chunk(out, "IEND", "");
    return true;
}

} // namespace rack
