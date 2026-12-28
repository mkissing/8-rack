// SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE-EXCEPTIONS.md)
#include "Rack.h"

#include <cstring>

namespace rack {
namespace {

// State: "RKCH" | u32 format | u32 slot count | u32 order | per slot:
//   u32 on | f32 mix | f32 level | u32 band (from format 2 on) | u32 size, key | u32 size, state of the slot (see Slot.cpp)
// and from format 2 on: f32 lower crossover | f32 upper crossover, in Hz
constexpr uint8_t kMagic[4] = {'R', 'K', 'C', 'H'};
constexpr uint32_t kFormat = 2;

void put(std::vector<uint8_t>& out, uint32_t v) { for (int i = 0; i < 4; ++i) out.push_back((uint8_t)(v >> (8 * i))); }
void put(std::vector<uint8_t>& out, float v) { uint32_t bits; std::memcpy(&bits, &v, 4); put(out, bits); }
template <class T> void putBytes(std::vector<uint8_t>& out, const T& bytes)
{
    put(out, (uint32_t)bytes.size());
    out.insert(out.end(), bytes.begin(), bytes.end());
}

struct Reader
{
    const uint8_t* data; size_t size; size_t pos;
    bool get(uint32_t& v)
    {
        if (size - pos < 4) return false;
        v = 0;
        for (int i = 0; i < 4; ++i) v |= (uint32_t)data[pos + (size_t)i] << (8 * i);
        pos += 4;
        return true;
    }
    bool get(float& v, float most)
    {
        uint32_t bits;
        if (!get(bits)) return false;
        std::memcpy(&v, &bits, 4);
        return v >= 0.0f && v <= most;
    }
    template <class T> bool getBytes(T& bytes)
    {
        uint32_t n;
        if (!get(n) || size - pos < n) return false;
        bytes.assign(data + pos, data + pos + n);
        pos += n;
        return true;
    }
};

struct Saved { uint32_t on = 1; float mix = 1.0f, level = 1.0f; uint32_t band = kFull; std::string key; std::vector<uint8_t> state; };

bool permutation(uint32_t order)
{
    uint32_t seen = 0;
    for (int p = 0; p < kSlots; ++p) seen |= 1u << (order >> (4 * p) & 15u);
    return seen == (1u << kSlots) - 1u;
}

} // namespace

int Rack::latency()
{
    int sum = 0;
    for (Slot& s : slots_) sum += s.latency();
    return sum;
}

void Rack::saveState(std::vector<uint8_t>& out)
{
    out.assign(kMagic, kMagic + 4);
    put(out, kFormat);
    put(out, (uint32_t)kSlots);
    put(out, order_.load(std::memory_order_relaxed));
    for (Slot& s : slots_)
    {
        std::string key;
        std::vector<uint8_t> state;
        s.saveState(state, &key);
        put(out, s.on() ? 1u : 0u);
        put(out, s.mix());
        put(out, s.level());
        put(out, (uint32_t)s.band());
        putBytes(out, key);
        putBytes(out, state);
    }
    put(out, crossLow());
    put(out, crossHigh());
}

bool Rack::loadState(const uint8_t* data, size_t size, const std::function<std::string(const std::string&)>& find,
                     std::vector<int>& missing)
{
    missing.clear();
    // Read and check everything before anything changes.
    if (data == nullptr || size < 4 || std::memcmp(data, kMagic, 4) != 0) return false;
    Reader r{data, size, 4};
    uint32_t format = 0, count = 0, order = 0;
    if (!r.get(format) || format < 1 || format > kFormat || !r.get(count) || count != (uint32_t)kSlots) return false;
    if (!r.get(order) || !permutation(order)) return false;
    Saved saved[kSlots];
    for (Saved& s : saved)
    {
        if (!r.get(s.on) || s.on > 1 || !r.get(s.mix, 1.0f) || !r.get(s.level, kMaxLevel)) return false;
        if (format >= 2 && (!r.get(s.band) || s.band >= (uint32_t)kBands)) return false;
        if (!r.getBytes(s.key) || !r.getBytes(s.state)) return false;
        if (!s.state.empty() && !Slot::stateValid(s.state.data(), s.state.size())) return false;
    }
    float low = kCrossLow, high = kCrossHigh;
    if (format >= 2 && (!r.get(low, kLowMax) || low < kLowMin || !r.get(high, kHighMax) || high < kHighMin)) return false;
    if (r.pos != size) return false;

    setCross(low, high);
    order_.store(order, std::memory_order_relaxed);
    for (int i = 0; i < kSlots; ++i)
    {
        const Saved& s = saved[i];
        slots_[i].setOn(s.on != 0);
        slots_[i].setMix(s.mix);
        slots_[i].setLevel(s.level);
        slots_[i].setBand((int)s.band);
        if (s.state.empty()) { slots_[i].unload(); continue; }
        const std::string path = find(s.key);
        std::string error;
        if (!path.empty() && slots_[i].load(path, error, s.key, &s.state)) continue;
        slots_[i].unload(s.key, s.state);
        missing.push_back(i);
    }
    return true;
}

void Rack::setCross(float low, float high)
{
    low_.store(low, std::memory_order_relaxed);
    high_.store(high, std::memory_order_relaxed);
    for (Slot& s : slots_) s.setCross(low, high);
}

void Rack::swap(int a, int b)
{
    if (a < 0 || b < 0 || a >= kSlots || b >= kSlots || a == b) return;
    uint32_t now = order_.load(std::memory_order_relaxed), next;
    do
    {
        const uint32_t differ = (uint32_t)(at(now, a) ^ at(now, b));
        next = now ^ (differ << (4 * a)) ^ (differ << (4 * b));
    } while (!order_.compare_exchange_weak(now, next, std::memory_order_relaxed));
}

void Rack::process(float** in, float** out, int frames)
{
    const uint32_t wanted = order_.load(std::memory_order_relaxed);
    uint32_t hold = 0;      // slots that change their place are first faded to dry, then the order changes unheard
    if (started_ && wanted != playing_)
    {
        bool silent = true;
        for (int p = 0; p < kSlots; ++p)
            if (at(wanted, p) != at(playing_, p))
            {
                hold |= 1u << at(playing_, p);
                silent = silent && slots_[at(playing_, p)].dry();
            }
        if (silent) hold = 0;
    }
    if (hold == 0) playing_ = wanted;
    started_ = true;

    for (int p = 0; p < kSlots; ++p)
    {
        const int i = at(playing_, p);
        slots_[i].process(p == 0 ? in : out, out, frames, (hold >> i & 1u) != 0);
        // One broken number would stay in the echoes of every effect after this one for good.
        float sum = 0.0f;
        for (int c = 0; c < 2; ++c) for (int n = 0; n < frames; ++n) sum += out[c][n] * 0.0f;
        if (sum != 0.0f)
            for (int c = 0; c < 2; ++c) std::memset(out[c], 0, sizeof(float) * (size_t)frames);
    }
}

} // namespace rack
