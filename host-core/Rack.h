// SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE-EXCEPTIONS.md)
// Eight slots in series. Slots keep their number for good, so automation stays with its effect; only the order in
// which the audio passes through them changes.
#pragma once

#include "Slot.h"

#include <functional>

namespace rack {

constexpr int kSlots = 8;

class Rack
{
public:
    explicit Rack(Services& s) : slots_{Slot(s), Slot(s), Slot(s), Slot(s), Slot(s), Slot(s), Slot(s), Slot(s)} {}

    Slot& slot(int i) { return slots_[i]; }

    // ----- control ---------------------------------------------------------
    void prepare(double sampleRate, int blockSize) { for (Slot& s : slots_) s.prepare(sampleRate, blockSize); }
    void collect() { for (Slot& s : slots_) s.collect(); }
    int latency();      // samples, the same whether slots are on or off
    void saveState(std::vector<uint8_t>& out);
    // Loads all effects, which takes long: worker thread only, and no other load, unload or save meanwhile.
    // find: key to library path, empty if the effect is not there. Such a slot stays empty but keeps its key and its
    // saved settings; its number goes to missing. False: data damaged, nothing changed.
    bool loadState(const uint8_t* data, size_t size, const std::function<std::string(const std::string&)>& find,
                   std::vector<int>& missing);

    // ----- any thread, lock-free --------------------------------------------
    int slotAt(int position) const { return at(order_.load(std::memory_order_relaxed), position); }
    void swap(int positionA, int positionB);
    // Where bass, mids and highs meet, in Hz. One setting for the whole rack.
    void setCross(float low, float high);
    float crossLow() const { return low_.load(std::memory_order_relaxed); }
    float crossHigh() const { return high_.load(std::memory_order_relaxed); }

    // ----- audio ------------------------------------------------------------
    void process(float** in, float** out, int frames);

private:
    static int at(uint32_t order, int position) { return (int)(order >> (4 * position) & 15u); }

    Slot slots_[kSlots];
    std::atomic<uint32_t> order_{0x76543210u};  // four bits per position: the slot that plays there
    std::atomic<float> low_{kCrossLow}, high_{kCrossHigh};
    uint32_t playing_ = 0x76543210u;            // audio only: the order that is heard
    bool started_ = false;                      // audio only
};

} // namespace rack
