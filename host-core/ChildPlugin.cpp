// SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE-EXCEPTIONS.md)
#include "ChildPlugin.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>

namespace rack {
namespace {

// Some plugins write far more than the VST2 text limits.
constexpr size_t kTextBuffer = 1024;

std::string shortReason(const char* text)
{
    std::string s = text != nullptr ? text : "unknown";
    const size_t i = s.find(".so: ");   // drop the path so that the reason fits on a small screen
    return i == std::string::npos ? s : s.substr(i + 5);
}

} // namespace

bool hostIsRack(audioMasterCallback host)
{
    return host != nullptr && host(nullptr, audioMasterVendorSpecific, kNestedQuery, 0, nullptr, 0.0f) == kNestedQuery;
}

std::unique_ptr<ChildPlugin> ChildPlugin::load(const std::string& path, Services& services, std::string& error)
{
    error.clear();
    // RTLD_NODELETE: a child must never be unmapped: its thread-local or static objects would be called after they are gone.
    void* library = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
    if (library == nullptr) { error = shortReason(dlerror()); return nullptr; }

    auto fail = [&](const char* why) { error = why; dlclose(library); return nullptr; };
    typedef AEffect* (*Entry)(audioMasterCallback);
    const Entry entry = reinterpret_cast<Entry>(dlsym(library, "VSTPluginMain"));
    if (entry == nullptr) return fail("no entry point");

    AEffect* e = entry(&ChildPlugin::callback);
    if (e == nullptr) return fail("plugin refused to load");
    if (e->magic != kEffectMagic || e->dispatcher == nullptr) return fail("not a VST2 effect");
    const char* why = nullptr;
    if (e->processReplacing == nullptr || (e->flags & effFlagsCanReplacing) == 0) why = "no audio callback";
    else if (e->flags & effFlagsIsSynth) why = "instrument, not an effect";
    else if (e->numInputs != 2 || e->numOutputs != 2) why = "not stereo in and out";
    else if (e->numParams > 0 && (e->setParameter == nullptr || e->getParameter == nullptr)) why = "no parameter access";
    if (why != nullptr)
    {
        e->dispatcher(e, effClose, 0, 0, nullptr, 0.0f);
        return fail(why);
    }
    return std::unique_ptr<ChildPlugin>(new ChildPlugin(e, services));
}

ChildPlugin::ChildPlugin(AEffect* effect, Services& services)
    : effect_(effect), services_(services)
{
    effect_->user = this;
    send(effOpen);
}

ChildPlugin::~ChildPlugin()
{
    if (running_)
    {
        send(effStopProcess);
        send(effMainsChanged, 0, 0);
    }
    send(effClose);     // frees effect_
    // No dlclose: the library stays loaded anyway, and on macOS every close and reopen leaks memory.
}

void ChildPlugin::prepare(double sampleRate, int blockSize)
{
    if (running_)
    {
        send(effStopProcess);
        send(effMainsChanged, 0, 0);
    }
    sampleRate_ = sampleRate;
    blockSize_ = blockSize;
    send(effSetSampleRate, 0, 0, nullptr, (float)sampleRate);
    send(effSetBlockSize, 0, blockSize);
    send(effMainsChanged, 0, 1);
    send(effStartProcess);
    running_ = true;
}

void ChildPlugin::warmUp()
{
    VstTimeInfo still{};
    still.sampleRate = sampleRate_;
    still.tempo = 120.0;
    still.timeSigNumerator = still.timeSigDenominator = 4;
    still.flags = kVstTempoValid | kVstPpqPosValid | kVstTimeSigValid;
    warmUpTime_ = &still;
    std::vector<float> left((size_t)blockSize_), right((size_t)blockSize_);
    float* io[2] = {left.data(), right.data()};
    for (int done = 0; done < (int)(sampleRate_ / 10.0); done += blockSize_)
    {
        std::fill(left.begin(), left.end(), 0.0f);
        std::fill(right.begin(), right.end(), 0.0f);
        process(io, io, blockSize_);
    }
    warmUpTime_ = nullptr;
}

std::string ChildPlugin::paramName(int i)
{
    char text[kTextBuffer] = {0};
    if (hasParam(i)) send(effGetParamName, i, 0, text);
    text[kTextBuffer - 1] = '\0';
    return text;
}

std::string withUnit(const std::string& text, const std::string& unit)
{
    const char* const digits = "0123456789";
    const size_t end = text.find_last_not_of(' '), from = unit.find_first_not_of(' ');
    if (end == std::string::npos || from == std::string::npos) return text;
    const std::string value = text.substr(0, end + 1);
    const size_t digit = value.find_last_of(digits);
    const size_t behind = digit == std::string::npos ? std::string::npos : value.find_first_not_of(" .,", digit + 1);
    const bool number = digit != std::string::npos && behind == std::string::npos;
    const bool kilo = digit != std::string::npos && behind == value.size() - 1 && (value.back() == 'k' || value.back() == 'K');
    const bool endless = value == "inf" || value == "-inf" || value == "-Inf" || value == "-INF";
    if (kilo && unit.substr(from) != "k" && unit.substr(from) != "K") return value + unit.substr(from);
    return number || endless ? value + " " + unit.substr(from) : text;
}

std::string ChildPlugin::paramText(int i)
{
    if (!hasParam(i)) return std::string();
    char text[kTextBuffer] = {0}, unit[kTextBuffer] = {0};
    send(effGetParamDisplay, i, 0, text);
    send(effGetParamLabel, i, 0, unit);
    text[kTextBuffer - 1] = unit[kTextBuffer - 1] = '\0';
    return withUnit(text, unit);
}

void ChildPlugin::saveState(std::vector<uint8_t>& out)
{
    out.clear();
    if (usesChunk())
    {
        void* data = nullptr;
        const VstIntPtr size = send(effGetChunk, 0, 0, &data);
        if (data != nullptr && size > 0)
            out.assign(static_cast<uint8_t*>(data), static_cast<uint8_t*>(data) + size);
        return;
    }
    // No chunk support: the parameter values are the state. Both targets are little endian.
    out.resize((size_t)numParams() * sizeof(float));
    for (int i = 0; i < numParams(); ++i)
    {
        const float v = get(i);
        std::memcpy(&out[(size_t)i * sizeof(float)], &v, sizeof(float));
    }
}

bool ChildPlugin::loadState(const uint8_t* data, size_t size)
{
    if (usesChunk())
    {
        // Return value ignored: many plugins return 0 although they accepted the data.
        if (size > 0) send(effSetChunk, 0, (VstIntPtr)size, const_cast<uint8_t*>(data));
        return true;
    }
    if (size % sizeof(float) != 0) return false;
    for (size_t i = 0; i < size / sizeof(float) && hasParam((int)i); ++i)
    {
        float v;
        std::memcpy(&v, data + i * sizeof(float), sizeof(float));
        if (!(v >= 0.0f && v <= 1.0f)) return false;
        set((int)i, v);
    }
    return true;
}

VstIntPtr ChildPlugin::callback(AEffect* effect, VstInt32 op, VstInt32 index, VstIntPtr value, void* ptr, float)
{
    // Questions that need no instance: a child may ask them while it is still being constructed.
    switch (op)
    {
        case audioMasterVersion: return kVstVersion;
        case audioMasterVendorSpecific: return index == kNestedQuery ? kNestedQuery : 0;
        case audioMasterGetVendorString: if (ptr) std::snprintf((char*)ptr, kVstMaxVendorStrLen, "nocolorsleft"); return 1;
        case audioMasterGetProductString: if (ptr) std::snprintf((char*)ptr, kVstMaxProductStrLen, "Rack"); return 1;
        default: break;
    }
    ChildPlugin* self = effect != nullptr ? static_cast<ChildPlugin*>(effect->user) : nullptr;
    if (self == nullptr) return 0;
    switch (op)
    {
        case audioMasterGetTime:
            if (self->warmUpTime_ != nullptr) return reinterpret_cast<VstIntPtr>(self->warmUpTime_);
            return reinterpret_cast<VstIntPtr>(self->services_.time(value));
        case audioMasterGetSampleRate: return (VstIntPtr)self->sampleRate_;
        case audioMasterGetBlockSize: return self->blockSize_;
        default: return 0;  // PoC: automate, UpdateDisplay and IOChanged of the child are not passed on yet
    }
}

} // namespace rack
