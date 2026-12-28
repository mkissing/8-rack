// SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE-EXCEPTIONS.md)
#include "Slot.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace rack {
namespace {

// State: "RKST" | u32 format | u32 slot count | per slot:
//   u32 plugin id | u32 plugin version | u32 kind (1 chunk, 0 parameter values) | u32 n, i32 mapping[n] | u32 size, bytes
constexpr uint8_t kMagic[4] = {'R', 'K', 'S', 'T'};
constexpr uint32_t kFormat = 1;

constexpr double kFade = 0.010;                 // seconds
constexpr double kSettle = 0.020;               // seconds the band filters run before they are heard
constexpr double kTailEnd = 2.0, kTailMax = 10.0;   // an effect that is off runs on silence until it is quiet that long
constexpr float kQuiet = 1e-4f;                 // -80 dB
constexpr int kMaxLatency = 192000;             // samples; more is a broken plugin

void put(std::vector<uint8_t>& out, uint32_t v) { for (int i = 0; i < 4; ++i) out.push_back((uint8_t)(v >> (8 * i))); }

struct Reader
{
    const uint8_t* data; size_t size; size_t pos = 0;
    bool get(uint32_t& v)
    {
        if (size - pos < 4) return false;
        v = 0;
        for (int i = 0; i < 4; ++i) v |= (uint32_t)data[pos + (size_t)i] << (8 * i);
        pos += 4;
        return true;
    }
    bool skip(size_t n) { if (size - pos < n) return false; pos += n; return true; }
};

struct SlotState { uint32_t id = 0, version = 0, kind = 0; const uint8_t* bytes = nullptr; uint32_t size = 0; };

bool parse(const uint8_t* data, size_t size, SlotState& s)
{
    if (data == nullptr || size < 4 || std::memcmp(data, kMagic, 4) != 0) return false;
    Reader r{data, size, 4};
    uint32_t format = 0, slots = 0, mapped = 0;
    if (!r.get(format) || format != kFormat || !r.get(slots) || slots != 1) return false;
    if (!r.get(s.id) || !r.get(s.version) || !r.get(s.kind) || s.kind > 1) return false;
    if (!r.get(mapped) || mapped != (uint32_t)kMacros) return false;
    for (uint32_t i = 0; i < mapped; ++i)       // the PoC only knows macro i -> parameter i
    {
        uint32_t target = 0;
        if (!r.get(target) || target != i) return false;
    }
    if (!r.get(s.size)) return false;
    s.bytes = data + r.pos;
    return r.skip(s.size) && r.pos == size;
}

bool fits(const SlotState& s, ChildPlugin& child) { return s.id == child.uniqueId() && (s.kind == 1) == child.usesChunk(); }

} // namespace

Slot::~Slot()
{
    delete pending_.load();
    delete retired_.load();
    delete active_;
}

void Slot::Instance::allocate(double sampleRate, int blockSize)
{
    rate = sampleRate;
    maxFrames = std::max(blockSize, 1);
    step = (float)(1.0 / (kFade * sampleRate));
    latency = child ? (size_t)std::min(std::max(child->latency(), 0), kMaxLatency) : 0;
    scratch.assign((size_t)(maxFrames * kChannels), 0.0f);
    ring.assign(latency * 6, 0.0f);
    split.setRate(sampleRate);
    split.reset(kCrossLow, kCrossHigh);
    ringPos = 0;
}

void Slot::Instance::feed(float** in, int band, float low, float high, int frames)
{
    const size_t bytes = sizeof(float) * (size_t)frames;
    float* part[2] = {channel(kPart), channel(kPart + 1)};
    float* rest[2] = {channel(kRest), channel(kRest + 1)};
    for (int c = 0; c < 2; ++c) std::memcpy(channel(kIn + c), in[c], bytes);
    if (band == kFull)
        for (int c = 0; c < 2; ++c) { std::memcpy(part[c], in[c], bytes); std::memset(rest[c], 0, bytes); }
    else
        split.process(band, low, high, in, part, rest, frames);
    for (int c = 0; c < 2; ++c) std::memcpy(channel(kWet + c), part[c], bytes);     // the effect gets it at once
    if (latency == 0) return;
    size_t pos = ringPos;
    for (int c = 0; c < 6; ++c)
    {
        float* now = channel(c);
        float* past = ring.data() + (size_t)c * latency;
        pos = ringPos;
        for (int i = 0; i < frames; ++i)
        {
            std::swap(now[i], past[pos]);
            if (++pos == latency) pos = 0;
        }
    }
    ringPos = pos;
}

bool Slot::load(const std::string& path, std::string& error, const std::string& key, const std::vector<uint8_t>* state)
{
    // Loading may take long, so it happens outside the lock: the screen keeps reading the current child meanwhile.
    collect();
    double sampleRate; int blockSize;
    {
        std::lock_guard<std::mutex> lock(control_);
        sampleRate = sampleRate_; blockSize = blockSize_;
    }
    std::unique_ptr<ChildPlugin> child = ChildPlugin::load(path, services_, error);
    if (!child) return false;
    child->prepare(sampleRate, blockSize);
    if (state != nullptr)
    {
        SlotState s;
        if (!parse(state->data(), state->size(), s) || !fits(s, *child) || !child->loadState(s.bytes, s.size))
        {
            error = "saved settings do not fit";
            return false;
        }
    }
    child->warmUp();

    std::unique_ptr<Instance> unused;       // declared before the lock, so freed after it is released
    std::lock_guard<std::mutex> lock(control_);
    if (sampleRate != sampleRate_ || blockSize != blockSize_) child->prepare(sampleRate_, blockSize_);

    Instance* next = new Instance;
    moved_.store(0, std::memory_order_relaxed);
    clearCells();       // they were meant for the effect before
    readMacros(*child);
    for (int i = 0; i < kMacros; ++i) next->published[i] = child->get(i);
    next->child = std::move(child);
    key_ = key;
    orphan_.clear();
    latest_ = next;
    hand(next, unused);
    return true;
}

void Slot::unload(const std::string& key, const std::vector<uint8_t>& orphan)
{
    collect();
    std::unique_ptr<Instance> unused;
    std::lock_guard<std::mutex> lock(control_);
    key_ = key;
    orphan_ = orphan;
    if (latest_ == nullptr) return;
    latest_ = nullptr;
    moved_.store(0, std::memory_order_relaxed);
    clearCells();
    hand(new Instance, unused);
}

void Slot::hand(Instance* next, std::unique_ptr<Instance>& unused)
{
    next->allocate(sampleRate_, blockSize_);
    unused.reset(pending_.exchange(next, std::memory_order_acq_rel));   // one the audio thread never picked up
}

std::string Slot::key()
{
    std::lock_guard<std::mutex> lock(control_);
    return key_;
}

void Slot::prepare(double sampleRate, int blockSize)
{
    collect();
    std::lock_guard<std::mutex> lock(control_);
    sampleRate_ = sampleRate;
    blockSize_ = blockSize;
    if (latest_ == nullptr) return;
    latest_->child->prepare(sampleRate, blockSize);
    latest_->allocate(sampleRate, blockSize);
}

bool Slot::loaded()
{
    std::lock_guard<std::mutex> lock(control_);
    return latest_ != nullptr;
}

int Slot::latency()
{
    std::lock_guard<std::mutex> lock(control_);
    return latest_ != nullptr ? latest_->child->latency() : 0;
}

std::string Slot::macroName(int i)
{
    std::lock_guard<std::mutex> lock(control_);
    return latest_ != nullptr ? latest_->child->paramName(i) : std::string();
}

std::string Slot::macroText(int i)
{
    std::lock_guard<std::mutex> lock(control_);
    if (latest_ == nullptr) return std::string();
    applyMoves(*latest_->child);
    return latest_->child->paramText(i);
}

float Slot::macroValue(int i)
{
    std::lock_guard<std::mutex> lock(control_);
    if (latest_ == nullptr) return 0.0f;
    applyMoves(*latest_->child);
    return latest_->child->get(i);
}

bool Slot::stateValid(const uint8_t* data, size_t size)
{
    SlotState s;
    return parse(data, size, s);
}

void Slot::saveState(std::vector<uint8_t>& out, std::string* key)
{
    std::lock_guard<std::mutex> lock(control_);
    out.clear();
    if (key != nullptr) *key = key_;
    if (latest_ == nullptr) { out = orphan_; return; }
    ChildPlugin& child = *latest_->child;
    applyMoves(child);
    applyCells(child);
    std::vector<uint8_t> state;
    child.saveState(state);
    out.assign(kMagic, kMagic + 4);
    put(out, kFormat);
    put(out, 1);
    put(out, child.uniqueId());
    put(out, child.version());
    put(out, child.usesChunk() ? 1 : 0);
    put(out, (uint32_t)kMacros);
    for (int i = 0; i < kMacros; ++i) put(out, (uint32_t)i);
    put(out, (uint32_t)state.size());
    out.insert(out.end(), state.begin(), state.end());
}

bool Slot::loadState(const uint8_t* data, size_t size)
{
    std::lock_guard<std::mutex> lock(control_);
    SlotState s;
    if (!parse(data, size, s)) return false;
    if (latest_ == nullptr) { orphan_.assign(data, data + size); return true; }
    ChildPlugin& child = *latest_->child;
    if (!fits(s, child)) return false;
    if (!child.loadState(s.bytes, s.size)) return false;
    moved_.store(0, std::memory_order_relaxed);     // the restored state wins over older knob moves
    readMacros(child);      // published stays untouched: the audio thread may be reading it right now
    return true;
}

void Slot::setMacro(int i, float v)
{
    if (i < 0 || i >= kMacros) return;
    macros_[i].store(v, std::memory_order_relaxed);
    moved_.fetch_or(1u << i, std::memory_order_release);
}

void Slot::setParam(int i, float v)
{
    if (i < 0) return;
    uint32_t bits;
    std::memcpy(&bits, &v, 4);
    cells_[i % kCells].store(1ull << 63 | (uint64_t)i << 32 | bits, std::memory_order_relaxed);
    anyCell_.store(true, std::memory_order_release);
}

void Slot::applyCells(ChildPlugin& child)
{
    if (!anyCell_.exchange(false, std::memory_order_acquire)) return;
    for (std::atomic<uint64_t>& cell : cells_)
    {
        const uint64_t move = cell.exchange(0, std::memory_order_relaxed);
        if (move == 0) continue;
        const uint32_t bits = (uint32_t)move;
        float v;
        std::memcpy(&v, &bits, 4);
        child.set((int)(move >> 32 & 0x7FFFFFFFu), v);
    }
}

void Slot::clearCells()
{
    anyCell_.store(false, std::memory_order_relaxed);
    for (std::atomic<uint64_t>& cell : cells_) cell.store(0, std::memory_order_relaxed);
}

int Slot::paramCount()
{
    std::lock_guard<std::mutex> lock(control_);
    return latest_ != nullptr ? latest_->child->numParams() : 0;
}

std::string Slot::paramName(int i)
{
    std::lock_guard<std::mutex> lock(control_);
    return latest_ != nullptr ? latest_->child->paramName(i) : std::string();
}

std::string Slot::paramText(int i)
{
    std::lock_guard<std::mutex> lock(control_);
    if (latest_ == nullptr) return std::string();
    applyMoves(*latest_->child);
    applyCells(*latest_->child);
    return latest_->child->paramText(i);
}

float Slot::paramValue(int i)
{
    std::lock_guard<std::mutex> lock(control_);
    if (latest_ == nullptr) return 0.0f;
    applyMoves(*latest_->child);
    applyCells(*latest_->child);
    return latest_->child->get(i);
}

void Slot::readMacros(ChildPlugin& child)
{
    for (int i = 0; i < kMacros; ++i) macros_[i].store(child.get(i), std::memory_order_relaxed);
}

void Slot::applyMoves(ChildPlugin& child)
{
    const uint32_t moved = moved_.exchange(0, std::memory_order_acquire);
    for (int i = 0; moved != 0 && i < kMacros; ++i)
        if (moved & (1u << i)) child.set(i, macros_[i].load(std::memory_order_relaxed));
}

void Slot::process(float** in, float** out, int frames, bool hold)
{
    const bool first = !started_;
    started_ = true;
    if (first)      // nothing was heard yet, so nothing has to be faded
    {
        gate_ = on() ? 1.0f : 0.0f;
        mixNow_ = mix();
        levelNow_ = level();
        bandNow_ = band();
        fed_ = 1e18;
    }
    // Take a new child only when the place for the old one is free, and only while the old one is not heard.
    bool waiting = pending_.load(std::memory_order_relaxed) != nullptr && retired_.load(std::memory_order_acquire) == nullptr;
    if (waiting && (first || dry()))
    {
        if (Instance* next = pending_.exchange(nullptr, std::memory_order_acq_rel))
        {
            retired_.store(active_, std::memory_order_release);
            active_ = next;
            if (!first) gate_ = 0.0f;
            off_ = quiet_ = 0.0;
            if (!first) fed_ = 0.0;
            for (int i = 0; next->child && i < kMacros; ++i)    // moves that went to the old child during the hand-over
            {
                const float v = macros_[i].load(std::memory_order_relaxed);
                if (v != next->published[i]) next->child->set(i, v);
            }
        }
        waiting = false;
    }
    if (active_ == nullptr || !active_->child)
    {
        for (int c = 0; c < 2; ++c)
            if (in[c] != out[c]) std::memcpy(out[c], in[c], sizeof(float) * (size_t)frames);
        return;
    }
    applyMoves(*active_->child);
    if (pending_.load(std::memory_order_relaxed) == nullptr) applyCells(*active_->child);   // else they are for the next one
    if (bandNow_ != band() && gate_ == 0.0f)
    {
        bandNow_ = band();
        active_->split.reset(crossLow_.load(std::memory_order_relaxed), crossHigh_.load(std::memory_order_relaxed));
        fed_ = 0.0;
    }
    const float target = on() && !hold && !waiting && bandNow_ == band() ? 1.0f : 0.0f;
    for (int done = 0; done < frames; done += active_->maxFrames)
    {
        float* from[2] = {in[0] + done, in[1] + done};
        float* to[2] = {out[0] + done, out[1] + done};
        render(*active_, from, to, std::min(frames - done, active_->maxFrames), target);
    }
}

void Slot::render(Instance& a, float** in, float** out, int frames, float target)
{
    const float mix = this->mix(), level = this->level();
    const size_t bytes = sizeof(float) * (size_t)frames;
    if (gate_ == 1.0f && target == 1.0f && mixNow_ == 1.0f && mix == 1.0f && levelNow_ == 1.0f && level == 1.0f
        && bandNow_ == kFull && a.latency == 0)
    {
        a.child->process(in, out, frames);
        return;
    }
    a.feed(in, bandNow_, crossLow_.load(std::memory_order_relaxed), crossHigh_.load(std::memory_order_relaxed), frames);
    float* const dry[2] = {a.channel(Instance::kIn), a.channel(Instance::kIn + 1)};
    float* const part[2] = {a.channel(Instance::kPart), a.channel(Instance::kPart + 1)};
    float* const rest[2] = {a.channel(Instance::kRest), a.channel(Instance::kRest + 1)};
    float* wet[2] = {a.channel(Instance::kWet), a.channel(Instance::kWet + 1)};
    const double needed = (double)a.latency + (bandNow_ == kFull ? 0.0 : kSettle * a.rate);
    if (gate_ == 0.0f && (target == 0.0f || fed_ < needed))
    {
        for (int c = 0; c < 2; ++c) std::memcpy(out[c], dry[c], bytes);
        mixNow_ = mix;
        levelNow_ = level;
        if (target == 1.0f)     // about to be heard: wait until its sound has arrived
        {
            a.child->process(wet, wet, frames);
            fed_ += frames;
            off_ = quiet_ = 0.0;
            return;
        }
        fed_ = 0.0;
        // Let the tail run out unheard, otherwise old echoes would come back when the effect is switched on again.
        if (off_ >= kTailMax * a.rate || quiet_ >= kTailEnd * a.rate) return;
        for (int c = 0; c < 2; ++c) std::memset(wet[c], 0, bytes);
        a.child->process(wet, wet, frames);
        bool silent = true;
        for (int c = 0; c < 2; ++c) for (int i = 0; i < frames; ++i) silent = silent && std::fabs(wet[c][i]) < kQuiet;
        off_ += frames;
        quiet_ = silent ? quiet_ + frames : 0.0;
        return;
    }
    off_ = quiet_ = 0.0;
    a.child->process(wet, wet, frames);
    auto toward = [&](float& now, float goal) { now = now < goal ? std::min(now + a.step, goal) : std::max(now - a.step, goal); };
    for (int i = 0; i < frames; ++i)
    {
        toward(gate_, target);
        toward(mixNow_, mix);
        toward(levelNow_, level);
        const float wetGain = gate_ * levelNow_ * mixNow_, partGain = gate_ * levelNow_ * (1.0f - mixNow_);
        for (int c = 0; c < 2; ++c)
            out[c][i] = (1.0f - gate_) * dry[c][i] + gate_ * rest[c][i] + partGain * part[c][i] + wetGain * wet[c][i];
    }
}

} // namespace rack
