// SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE-EXCEPTIONS.md)
// One rack slot: owns a child, hands it to the audio thread without locks, maps macros, stores state, blends
// between the dry signal and the effect.
//
// Threads: "control" is every thread but the audio thread; control calls are serialised by a mutex the audio
// thread never touches. A child travels control -> pending_ -> active_ (audio) -> retired_ -> control, which
// frees it. So the audio thread neither creates nor frees anything.
//
// Every audible change (on, off, another effect, another place in the chain) goes through the same 10 ms fade to the
// dry signal and back. The dry signal is delayed by the latency of the effect, so both stay aligned and the latency
// of the slot does not depend on whether it is on. Before a fade to the effect starts, the effect has been fed long
// enough for its sound to have arrived.
//
// The effect may be limited to one frequency band. The other bands then pass by it, equally delayed.
#pragma once

#include "BandSplit.h"
#include "ChildPlugin.h"

#include <atomic>
#include <mutex>

namespace rack {

constexpr int kMacros = 8;
constexpr float kMaxLevel = 2.0f;   // +6 dB

class Slot
{
public:
    explicit Slot(Services& services) : services_(services) {}
    ~Slot();    // audio must have stopped

    // ----- control ---------------------------------------------------------
    // Replaces the current child once it is ready. key: how the caller finds this effect again, saved with the state.
    // state: from saveState(), applied before the audio thread gets the child. On failure nothing changes.
    bool load(const std::string& path, std::string& error, const std::string& key = std::string(),
              const std::vector<uint8_t>* state = nullptr);
    void unload(const std::string& key = std::string(), const std::vector<uint8_t>& orphan = {});    // orphan: state of a missing effect to keep
    std::string key();
    void prepare(double sampleRate, int blockSize);
    // Frees a child the audio thread has let go. Without the mutex: closing an effect can take long, and the host's
    // screen asks for texts meanwhile.
    void collect() { delete retired_.exchange(nullptr, std::memory_order_acq_rel); }
    bool loaded();
    int latency();
    std::string macroName(int i);
    std::string macroText(int i);
    int paramCount();
    std::string paramName(int i);
    std::string paramText(int i);
    float paramValue(int i);
    float macroValue(int i);                                    // as the child reports it
    void saveState(std::vector<uint8_t>& out, std::string* key = nullptr);
    static bool stateValid(const uint8_t* data, size_t size);
    bool loadState(const uint8_t* data, size_t size);           // false: data damaged or for another plugin, nothing changed

    // ----- any thread, lock-free --------------------------------------------
    void setMacro(int i, float v);
    // Any parameter of the effect. Only the newest move counts, and two parameters whose numbers differ by a multiple
    // of 64 share a place, so this is for fingers on one screen page, not for automation of hundreds of parameters.
    void setParam(int i, float v);
    void setOn(bool on) { on_.store(on, std::memory_order_relaxed); }
    void setMix(float v) { if (v >= 0.0f && v <= 1.0f) mix_.store(v, std::memory_order_relaxed); }
    void setLevel(float v) { if (v >= 0.0f && v <= kMaxLevel) level_.store(v, std::memory_order_relaxed); }     // factor
    void setBand(int band) { if (band >= kFull && band < kBands) band_.store(band, std::memory_order_relaxed); }
    void setCross(float low, float high)     // Hz
    {
        crossLow_.store(low, std::memory_order_relaxed);
        crossHigh_.store(upperCross(low, high), std::memory_order_relaxed);
    }
    int band() const { return band_.load(std::memory_order_relaxed); }
    bool on() const { return on_.load(std::memory_order_relaxed); }
    float mix() const { return mix_.load(std::memory_order_relaxed); }
    float level() const { return level_.load(std::memory_order_relaxed); }

    // ----- audio ------------------------------------------------------------
    void process(float** in, float** out, int frames, bool hold = false);   // hold: fade to dry and stay there
    bool dry() const { return gate_ == 0.0f || active_ == nullptr || !active_->child; }

private:
    struct Instance
    {
        std::unique_ptr<ChildPlugin> child; // null: the slot was emptied
        void allocate(double sampleRate, int blockSize);
        // Splits off the band and delays everything that passes the effect by its latency. Results are in scratch.
        void feed(float** in, int band, float low, float high, int frames);
        float* channel(int i) { return scratch.data() + (size_t)(i * maxFrames); }
        static constexpr int kIn = 0, kPart = 2, kRest = 4, kWet = 6, kChannels = 8;    // stereo pairs in scratch
        std::vector<float> scratch, ring;   // one block each; what waits for the latency (6 channels)
        BandSplit split;
        size_t ringPos = 0, latency = 0;
        int maxFrames = 0;
        float step = 1.0f;                  // of a fade, per sample
        double rate = 44100.0;
        float published[kMacros] = {};      // macro values at hand-over, to spot knob moves made meanwhile
    };
    void render(Instance& a, float** in, float** out, int frames, float target);
    void hand(Instance* next, std::unique_ptr<Instance>& unused);
    void applyMoves(ChildPlugin& child);
    void applyCells(ChildPlugin& child);
    void clearCells();
    void readMacros(ChildPlugin& child);

    Services& services_;
    std::mutex control_;
    Instance* latest_ = nullptr;            // control only; lives in pending_ or active_
    std::vector<uint8_t> orphan_;           // state of a plugin that is missing, kept byte for byte
    std::string key_;
    double sampleRate_ = 44100.0;
    int blockSize_ = 128;

    std::atomic<Instance*> pending_{nullptr};
    std::atomic<Instance*> retired_{nullptr};
    // Audio only.
    Instance* active_ = nullptr;
    bool started_ = false;
    float gate_ = 1.0f, mixNow_ = 1.0f, levelNow_ = 1.0f;   // where the fades stand; gate 0 is dry
    int bandNow_ = kFull;
    double fed_ = 0.0;                      // samples the effect has been fed since it was last silent
    double off_ = 0.0, quiet_ = 0.0;        // samples since switched off, and since the tail went silent

    std::atomic<bool> on_{true};
    std::atomic<int> band_{kFull};
    std::atomic<float> crossLow_{kCrossLow}, crossHigh_{kCrossHigh};
    std::atomic<float> mix_{1.0f}, level_{1.0f};
    std::atomic<float> macros_[kMacros] = {};
    static constexpr int kCells = 64;
    std::atomic<uint64_t> cells_[kCells] = {};  // moves of setParam: valid bit, parameter number, value
    std::atomic<bool> anyCell_{false};
    std::atomic<uint32_t> moved_{0};        // bit i: macro i was moved and not yet passed to the child
};

} // namespace rack
