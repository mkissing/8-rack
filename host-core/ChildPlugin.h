// SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE-EXCEPTIONS.md)
// One loaded VST2 effect. No MPC dependency; the only outside header is the plain VST2 ABI.
#pragma once

#include "mpc_vst2_abi.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace rack {

// What a child may ask its host for. Called from whatever thread the child calls us on.
struct Services
{
    virtual ~Services() = default;
    virtual const VstTimeInfo* time(VstIntPtr flagsWanted) = 0;
};

// A rack asks its host this question before it does anything else. A host that is itself a rack answers
// with the same number, and the inner rack then refuses to load (rack in rack recurses until it crashes).
constexpr VstInt32 kNestedQuery = 0x5261636B;   // 'Rack', index of audioMasterVendorSpecific
bool hostIsRack(audioMasterCallback host);

// Value and unit as one text. Many effects already write the unit, or a word such as "OPEN", into the value: only a
// bare number gets the unit.
std::string withUnit(const std::string& text, const std::string& unit);

class ChildPlugin
{
public:
    // Not from the audio thread. Returns null and a short reason on failure.
    static std::unique_ptr<ChildPlugin> load(const std::string& path, Services& services, std::string& error);
    ~ChildPlugin();
    ChildPlugin(const ChildPlugin&) = delete;
    ChildPlugin& operator=(const ChildPlugin&) = delete;

    // Not from the audio thread.
    void prepare(double sampleRate, int blockSize);
    // Runs 100 ms of silence. The first block can take a hundred times longer than the rest (tables, first touch of
    // memory), which would be a dropout on the audio thread. Only before the audio thread knows this child.
    void warmUp();
    std::string paramName(int i);
    std::string paramText(int i);
    bool usesChunk() const { return (effect_->flags & effFlagsProgramChunks) != 0; }
    void saveState(std::vector<uint8_t>& out);
    bool loadState(const uint8_t* data, size_t size);

    // Audio thread.
    void process(float** in, float** out, int frames) { effect_->processReplacing(effect_, in, out, frames); }

    // Any thread, as with a plugin the host loads directly.
    float get(int i) const { return hasParam(i) ? effect_->getParameter(effect_, i) : 0.0f; }
    void set(int i, float v) { if (hasParam(i)) effect_->setParameter(effect_, i, v); }

    bool hasParam(int i) const { return i >= 0 && i < effect_->numParams; }
    int numParams() const { return effect_->numParams; }
    int latency() const { return effect_->initialDelay; }
    uint32_t uniqueId() const { return (uint32_t)effect_->uniqueID; }
    uint32_t version() const { return (uint32_t)effect_->version; }

private:
    ChildPlugin(AEffect* effect, Services& services);
    VstIntPtr send(int op, int index = 0, VstIntPtr value = 0, void* ptr = nullptr, float opt = 0.0f)
    {
        return effect_->dispatcher(effect_, op, index, value, ptr, opt);
    }
    static VstIntPtr callback(AEffect*, VstInt32, VstInt32, VstIntPtr, void*, float);

    AEffect* effect_;
    Services& services_;
    double sampleRate_ = 44100.0;
    int blockSize_ = 128;
    bool running_ = false;
    const VstTimeInfo* warmUpTime_ = nullptr;   // set while warming up: the real clock belongs to the audio thread
};

} // namespace rack
