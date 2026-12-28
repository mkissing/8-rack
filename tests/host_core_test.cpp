// Native tests of host-core. Usage: host_core_test <folder with the test plugins>. Says nothing about a real MPC.
#include "Discovery.h"
#include "Rack.h"
#if defined(RT_CHECK)
#include "RtCheck.h"
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#if defined(__APPLE__)
#include <mach/mach.h>
#else
#include <unistd.h>
#endif
#include <thread>

using rack::Slot;

static int failures = 0, checks = 0;
static void check(bool ok, const std::string& what)
{
    ++checks;
    if (!ok) ++failures;
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
}

struct Clock : rack::Services
{
    VstTimeInfo info{};
    Clock() { info.tempo = 120; info.sampleRate = 44100; info.timeSigNumerator = info.timeSigDenominator = 4;
              info.flags = kVstTempoValid | kVstPpqPosValid | kVstTimeSigValid; }
    const VstTimeInfo* time(VstIntPtr) override { return &info; }
};
static Clock hostClock;

struct Noise
{
    uint32_t s = 1;
    void fill(std::vector<float>& a, std::vector<float>& b)
    {
        for (size_t i = 0; i < a.size(); ++i)
        {
            s = s * 1664525u + 1013904223u; a[i] = (float)(int32_t)s / 4294967296.0f;
            s = s * 1664525u + 1013904223u; b[i] = (float)(int32_t)s / 4294967296.0f;
        }
    }
};

template <class F> static std::vector<float> render(int block, int blocks, F&& process)
{
    std::vector<float> a((size_t)block), b((size_t)block), out;
    float* io[2] = {a.data(), b.data()};
    Noise noise;
    for (int n = 0; n < blocks; ++n)
    {
        noise.fill(a, b);
        process(io, block);
        out.insert(out.end(), a.begin(), a.end());
        out.insert(out.end(), b.begin(), b.end());
    }
    return out;
}

static double maxDiff(const std::vector<float>& a, const std::vector<float>& b)
{
    double m = a.size() == b.size() ? 0.0 : 1e9;
    for (size_t i = 0; m < 1e9 && i < a.size(); ++i) m = std::fmax(m, std::fabs((double)a[i] - b[i]));
    return m;
}
static double rms(const std::vector<float>& a) { double e = 0; for (float x : a) e += (double)x * x; return std::sqrt(e / (double)a.size()); }

static VstIntPtr directHost(AEffect*, VstInt32 op, VstInt32, VstIntPtr, void*, float)
{
    if (op == audioMasterVersion) return kVstVersion;
    return op == audioMasterGetTime ? (VstIntPtr)&hostClock.info : 0;
}

// The rack runs 100 ms of silence through a new effect, so the references do the same. Otherwise an LFO stands elsewhere.
static void warmUp(AEffect* e, int block)
{
    std::vector<float> a((size_t)block), b((size_t)block);
    float* io[2] = {a.data(), b.data()};
    for (int done = 0; done < 4410; done += block)
    {
        std::fill(a.begin(), a.end(), 0.0f); std::fill(b.begin(), b.end(), 0.0f);
        e->processReplacing(e, io, io, block);
    }
}

// Reference without any rack code. macros: eight values set directly; restore: carried over by the plugin's own chunk.
static std::vector<float> renderDirectState(const std::string& path, const std::vector<float>& macros, bool restore)
{
    void* lib = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
    auto entry = (AEffect * (*)(audioMasterCallback)) dlsym(lib, "VSTPluginMain");
    auto start = [&] {
        AEffect* e = entry(directHost);
        auto send = [&](int op, VstIntPtr v = 0, float o = 0) { e->dispatcher(e, op, 0, v, nullptr, o); };
        send(effOpen); send(effSetSampleRate, 0, 44100); send(effSetBlockSize, 128); send(effMainsChanged, 1); send(effStartProcess);
        warmUp(e, 128);
        return e;
    };
    AEffect* e = start();
    for (int i = 0; i < (int)macros.size() && i < e->numParams; ++i) e->setParameter(e, i, macros[(size_t)i]);
    if (restore)
    {
        void* data = nullptr;
        const VstIntPtr size = e->dispatcher(e, effGetChunk, 0, 0, &data, 0);
        AEffect* second = start();
        second->dispatcher(second, effSetChunk, 0, size, data, 0);
        e->dispatcher(e, effClose, 0, 0, nullptr, 0);
        e = second;
    }
    std::vector<float> out = render(128, 300, [&](float** io, int n) { e->processReplacing(e, io, io, n); });
    e->dispatcher(e, effClose, 0, 0, nullptr, 0);
    return out;
}

static std::vector<float> renderDirect(const std::string& path, int block, int blocks, float first)
{
    void* lib = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
    AEffect* e = ((AEffect * (*)(audioMasterCallback)) dlsym(lib, "VSTPluginMain"))(directHost);
    auto send = [&](int op, VstIntPtr v = 0, float o = 0) { e->dispatcher(e, op, 0, v, nullptr, o); };
    send(effOpen); send(effSetSampleRate, 0, 44100); send(effSetBlockSize, block); send(effMainsChanged, 1); send(effStartProcess);
    warmUp(e, block);
    e->setParameter(e, 1, first);
    std::vector<float> out = render(block, blocks, [&](float** io, int n) { e->processReplacing(e, io, io, n); });
    send(effStopProcess); send(effMainsChanged, 0); send(effClose);
    return out;
}

static double residentKb()
{
#if defined(__APPLE__)
    mach_task_basic_info info;
    mach_msg_type_number_t n = MACH_TASK_BASIC_INFO_COUNT;
    task_info(mach_task_self(), MACH_TASK_BASIC_INFO, (task_info_t)&info, &n);
    return (double)info.resident_size / 1024.0;
#else
    long total = 0, resident = 0;
    std::FILE* f = std::fopen("/proc/self/statm", "r");
    if (f == nullptr || std::fscanf(f, "%ld %ld", &total, &resident) != 2) return 1e9;
    std::fclose(f);
    return (double)resident * (double)sysconf(_SC_PAGESIZE) / 1024.0;
#endif
}

static bool open(Slot& s, const std::string& path, int block = 128)
{
    std::string error;
    s.prepare(44100, block);
    const bool ok = s.load(path, error);
    if (!ok) std::printf("      load: %s\n", error.c_str());
    return ok;
}

// Effects in series. bad5 is a gain of 0.25, bad9 adds 0.25, bad10 is 64 samples of latency, bad11 outputs broken numbers.
static void rackTests(const std::string& dir)
{
    using rack::Rack;
    const std::string delay = dir + "StereoDelay.so", bloom = dir + "Bloom.so", gain = dir + "bad5.so", offset = dir + "bad9.so";
    auto put = [](Rack& r, int slot, const std::string& path) {
        std::string error;
        const bool ok = r.slot(slot).load(path, error, path);
        if (!ok) std::printf("      load: %s\n", error.c_str());
        return ok;
    };
    auto run = [](Rack& r) { return [&r](float** io, int n) { r.process(io, io, n); }; };
    auto find = [](const std::string& key) { return key; };
    // Constant input of 0.5, 128 samples per block. Returns the last value; step is the largest jump between samples.
    float last = 0.0f;
    auto play = [&](Rack& r, int blocks, float& step) {
        step = 0.0f;
        for (int n = 0; n < blocks; ++n)
        {
            float a[128], b[128]; float* io[2] = {a, b};
            for (int i = 0; i < 128; ++i) a[i] = b[i] = 0.5f;
            r.process(io, io, 128);
            for (float x : a) { step = std::fmax(step, std::fabs(x - last)); last = x; }
            r.collect();
        }
        return last;
    };
    float step = 0.0f;
    const float smooth = 0.004f;    // 10 ms fade: 1/441 of the difference per sample

    {   // series and order
        auto direct = [&](const std::string& first, const std::string& second) {
            Slot a(hostClock), b(hostClock);
            open(a, first); open(b, second);
            return render(128, 300, [&](float** io, int n) { a.process(io, io, n); b.process(io, io, n); });
        };
        Rack r(hostClock), turned(hostClock), empty(hostClock);
        r.prepare(44100, 128); turned.prepare(44100, 128);
        bool ok = put(r, 0, delay) && put(r, 1, bloom) && put(turned, 0, delay) && put(turned, 1, bloom);
        turned.swap(0, 1);
        const std::vector<float> forward = render(128, 300, run(r)), backward = render(128, 300, run(turned));
        check(ok && maxDiff(forward, direct(delay, bloom)) == 0.0, "rack: two effects in series, bit-identical");
        check(maxDiff(backward, direct(bloom, delay)) == 0.0 && maxDiff(forward, backward) > 1e-3, "rack: other order, bit-identical and different");
        check(maxDiff(render(128, 50, run(empty)), render(128, 50, [](float**, int) {})) == 0.0, "rack: empty rack passes audio through");
    }

    {   // changes while audio runs
        Rack r(hostClock);
        r.prepare(44100, 128);
        last = 0.5f;
        play(r, 2, step);
        bool ok = put(r, 0, gain);
        r.slot(0).setMacro(0, 0.25f);
        check(ok && play(r, 20, step) == 0.125f && step < smooth, "rack: effect loaded into a running rack fades in");
        r.slot(0).setOn(false);
        check(play(r, 20, step) == 0.5f && step < smooth, "rack: off is the dry signal, no jump");
        r.slot(0).setOn(true);
        check(play(r, 20, step) == 0.125f && step < smooth, "rack: on again, no jump");
        r.slot(0).setMix(0.5f); r.slot(0).setLevel(2.0f);
        check(std::fabs(play(r, 20, step) - 0.625f) < 1e-6f && step < smooth, "rack: mix and level, no jump");
        r.slot(0).setMix(1.0f); r.slot(0).setLevel(1.0f);
        ok = put(r, 1, offset);
        check(ok && play(r, 20, step) == 0.375f && step < smooth, "rack: second effect behind it");
        r.swap(0, 1);
        check(play(r, 20, step) == 0.1875f && step < smooth, "rack: order changed while running, no jump");
        ok = put(r, 1, gain);
        check(ok && play(r, 20, step) == 0.03125f && step < smooth, "rack: effect replaced while running, no jump");
        r.slot(1).unload(); r.slot(0).unload();
        check(play(r, 20, step) == 0.5f && step < smooth && !r.slot(0).loaded(), "rack: effects removed while running, no jump");
        put(r, 3, dir + "bad11.so"); put(r, 4, delay);
        play(r, 20, step);
        r.slot(3).unload();
        play(r, 20, step);
        check(std::isfinite(last) && last != 0.0f, "rack: broken numbers of one effect do not reach the next");
    }

    {   // latency
        Rack r(hostClock);
        r.prepare(44100, 128);
        const bool ok = put(r, 2, dir + "bad10.so");
        auto delayed = [&](const char* what) {
            const std::vector<float> in = render(128, 40, [](float**, int) {}), out = render(128, 40, run(r));
            double worst = 0.0;
            auto left = [](const std::vector<float>& v, int i) { return (double)v[(size_t)(i / 128 * 256 + i % 128)]; };
            for (int i = 1024; i < 40 * 128; ++i) worst = std::fmax(worst, std::fabs(left(out, i) - left(in, i - 64)));
            check(ok && worst < 1e-6, what);
        };
        r.slot(2).setMix(0.5f);
        delayed("rack: dry and wet stay aligned with an effect that has latency");
        r.slot(2).setOn(false);
        delayed("rack: an effect that is off keeps its latency");
        check(r.latency() == 64, "rack: latency of all slots added up");
    }

    {   // an effect with latency is only faded in when its sound has arrived
        Rack r(hostClock);
        r.prepare(44100, 32);
        put(r, 0, dir + "bad10.so");
        last = 0.5f;
        play(r, 20, step);
        r.slot(0).setOn(false); play(r, 20, step);
        r.slot(0).setOn(true);
        check(play(r, 20, step) == 0.5f && step < 1e-6f, "rack: switching on an effect with latency leaves no gap");
    }

    {   // bands
        auto tone = [&](Rack& r, double hz, int band, float gainValue, float mix) {     // level of the output against the input, in dB
            r.slot(0).setBand(band); r.slot(0).setMacro(0, gainValue); r.slot(0).setMix(mix);
            double in = 0, out = 0;
            for (int n = 0, t = 0; n < 700; ++n)
            {
                float a[128], b[128]; float* io[2] = {a, b};
                for (int i = 0; i < 128; ++i, ++t) a[i] = b[i] = (float)(0.5 * std::sin(2.0 * M_PI * hz * t / 44100.0));
                if (n >= 300) for (float x : a) in += (double)x * x;
                r.process(io, io, 128);
                if (n >= 300) for (float x : a) out += (double)x * x;
            }
            return 10.0 * std::log10(out / in + 1e-12);
        };
        const double low = 50, mid = 700, high = 12000;
        for (const char* effect : {"bad5.so", "bad10.so"}) for (float shift : {1.0f, 0.3f, 4.0f})
        {
            Rack r(hostClock);
            r.setCross(rack::kCrossLow * shift, rack::kCrossHigh * shift);
            r.prepare(44100, 128);
            bool ok = put(r, 0, dir + effect);
            double worst = 0.0;
            for (int band : {rack::kBass, rack::kMids, rack::kHighs})
                for (double hz : {40.0, 100.0, 200.0, 350.0, 700.0, 1500.0, 2500.0, 4000.0, 12000.0})
                    for (float mix : {0.0f, 0.5f, 1.0f}) worst = std::fmax(worst, std::fabs(tone(r, hz, band, 1.0f, mix)));
            check(ok && worst < 0.05, std::string("rack: bands add up to the full level, ") + (effect[3] == '5' ? "no latency" : "with latency") + ", crossovers x" + std::to_string(shift).substr(0, 3) + " (" + std::to_string(worst) + " dB off)");
        }
        Rack r(hostClock);
        r.prepare(44100, 128);
        bool ok = put(r, 0, gain);
        auto only = [&](int band, double in, double out1, double out2) {
            return tone(r, in, band, 0.0f, 1.0f) < -25.0 && std::fabs(tone(r, out1, band, 0.0f, 1.0f)) < 0.3 && std::fabs(tone(r, out2, band, 0.0f, 1.0f)) < 0.3;
        };
        ok = only(rack::kBass, low, mid, high) && only(rack::kMids, mid, low, high) && only(rack::kHighs, high, low, mid) && ok;
        check(ok, "rack: an effect in one band leaves the other bands alone");
        const double before = tone(r, 350, rack::kBass, 0.0f, 1.0f);
        r.setCross(900, 5000);
        const double after = tone(r, 350, rack::kBass, 0.0f, 1.0f);
        check(before > -3.0 && after < -15.0, "rack: 350 Hz becomes bass when the crossover moves up");
        {
            float low = 40, jump = 0, last = 0; double t = 0;
            r.slot(0).setMacro(0, 1.0f);
            for (int n = 0; n < 600; ++n)
            {
                float a[128], b[128]; float* io[2] = {a, b};
                for (int i = 0; i < 128; ++i) { a[i] = b[i] = (float)(0.5 * std::sin(t)); t += 2.0 * M_PI * 100.0 / 44100.0; }
                if (n > 100) { low = n % 20 < 10 ? 40.0f : 1000.0f; r.setCross(low, 400); }
                r.process(io, io, 128);
                for (float x : a) { if (n > 20) jump = std::fmax(jump, std::fabs(x - last)); last = x; }
            }
            check(jump < 0.02f, "rack: crossovers turned back and forth at full range, no jump (" + std::to_string(jump) + ")");
        }
        r.setCross(rack::kCrossLow, rack::kCrossHigh);
        r.slot(0).setBand(rack::kFull); r.slot(0).setMix(1.0f); r.slot(0).setMacro(0, 0.25f);
        play(r, 40, step);
        r.slot(0).setBand(rack::kHighs);
        check(std::fabs(play(r, 40, step) - 0.5f) < 1e-3f && step < smooth, "rack: band changed while running, no jump");
        r.slot(0).setBand(rack::kBass);
        check(std::fabs(play(r, 40, step) - 0.125f) < 1e-3f && step < smooth, "rack: from one band to another, no jump");
    }

    {   // the tail of an effect that is off
        Rack r(hostClock);
        r.prepare(44100, 128);
        const bool ok = put(r, 0, delay);
        render(128, 100, run(r));
        r.slot(0).setOn(false);
        auto silence = [&](int blocks) {
            float loudest = 0.0f;
            for (int n = 0; n < blocks; ++n)
            {
                float a[128] = {}, b[128] = {}; float* io[2] = {a, b};
                r.process(io, io, 128);
                for (float x : a) loudest = std::fmax(loudest, std::fabs(x));
            }
            return loudest;
        };
        silence(4000);
        r.slot(0).setOn(true);
        check(ok && silence(400) < 1e-3f, "rack: no old echoes after switching on again");
    }

    {   // state
        Rack r(hostClock);
        r.prepare(44100, 128);
        bool ok = put(r, 0, delay) && put(r, 5, bloom) && put(r, 7, gain);
        r.slot(0).setMacro(1, 0.3f); r.slot(5).setMacro(0, 0.8f); r.slot(5).setMix(0.4f); r.slot(5).setBand(rack::kMids); r.setCross(90, 7000); r.slot(7).setLevel(1.5f); r.slot(7).setOn(false);
        r.slot(0).setParam(3, 0.7f);
        r.swap(0, 5);
        std::vector<uint8_t> state, again;
        r.saveState(state);
        Rack other(hostClock);
        other.prepare(44100, 128);
        std::vector<int> missing;
        ok = other.loadState(state.data(), state.size(), find, missing) && ok;
        other.saveState(again);
        check(std::fabs(other.slot(0).paramValue(3) - 0.7f) < 0.01f && other.slot(0).paramCount() == r.slot(0).paramCount()
              && !other.slot(0).paramText(3).empty(), "rack: any parameter of an effect can be moved and is saved");
        const char* const units[][3] = {{"1.00", "ms", "1.00 ms"}, {"1.00 ms", "ms", "1.00 ms"}, {"0 %", "%", "0 %"}, {"0%", "%", "0%"}, {"35 ", " %", "35 %"}, {"-6.0", "dB", "-6.0 dB"},
            {"-6.0 DB", "dB", "-6.0 DB"}, {"-inf", "dB", "-inf dB"}, {"OPEN", "Hz", "OPEN"}, {"1.2 kHz", "Hz", "1.2 kHz"}, {"2.5k", "Hz", "2.5kHz"}, {"2.86 K", "K", "2.86 K"}, {"7", "", "7"}, {"", "ms", ""}, {"1/8", "", "1/8"}};
        for (const auto& u : units) check(rack::withUnit(u[0], u[1]) == u[2], (std::string("unit once: \"") + u[0] + "\" and \"" + u[1] + "\"").c_str());
        check(ok && missing.empty() && again == state && other.slotAt(0) == 5, "rack state: everything back, byte for byte");

        Rack same(hostClock);
        same.prepare(44100, 128);
        ok = same.loadState(state.data(), state.size(), find, missing);
        check(ok && maxDiff(render(128, 300, run(other)), render(128, 300, run(same))) == 0.0, "rack state: sounds the same every time");

        Rack partly(hostClock);
        partly.prepare(44100, 128);
        ok = partly.loadState(state.data(), state.size(), [&](const std::string& key) { return key == bloom ? std::string() : key; }, missing);
        partly.saveState(again);
        check(ok && missing == std::vector<int>{5} && again == state && !partly.slot(5).loaded() && partly.slot(0).loaded(),
              "rack state: missing effect kept byte for byte, the others play");

        // Format 1 (Multirack 0.1.0) had no band: take it out of every slot.
        std::vector<uint8_t> old = state;
        old[4] = 1;
        for (size_t slot = 0, pos = 16; slot < 8; ++slot)
        {
            pos += 12;
            old.erase(old.begin() + (long)pos, old.begin() + (long)pos + 4);
            for (int part = 0; part < 2; ++part) pos += 4u + old[pos] + 256u * old[pos + 1];
        }
        old.resize(old.size() - 8);
        Rack earlier(hostClock);
        earlier.prepare(44100, 128);
        ok = earlier.loadState(old.data(), old.size(), find, missing);
        check(ok && earlier.slot(5).band() == rack::kFull && earlier.slot(5).mix() == 0.4f && earlier.slot(5).loaded() && other.slot(5).band() == rack::kMids
              && other.crossLow() == 90.0f && other.crossHigh() == 7000.0f && earlier.crossLow() == rack::kCrossLow,
              "rack state: chains saved by 0.1.0 still load");

        bool refused = true;
        for (size_t n = 0; n < state.size(); ++n) refused = !other.loadState(state.data(), n, find, missing) && refused;
        for (size_t at : {0u, 4u, 8u, 12u, 16u})
        {
            std::vector<uint8_t> broken = state;
            broken[at] = 0xFF;
            refused = !other.loadState(broken.data(), broken.size(), find, missing) && refused;
        }
        std::vector<uint8_t> longer = state; longer.push_back(0);
        refused = !other.loadState(longer.data(), longer.size(), find, missing) && refused;
        other.saveState(again);
        check(refused && again == state, "rack state: damaged data refused, nothing changed");
    }

    {   // everything at once while audio runs
        Rack r(hostClock);
        r.prepare(44100, 128);
        std::atomic<bool> stop{false}, finite{true};
        std::atomic<long> blocks{0};
#if defined(RT_CHECK)
        std::atomic<int> hits{0};
#endif
        std::thread audio([&] {
            std::vector<float> a(128), b(128);
            float* io[2] = {a.data(), b.data()};
            Noise noise;
            while (!stop)
            {
                noise.fill(a, b);
#if defined(RT_CHECK)
                rtEnter(); r.process(io, io, 128); hits += rtLeave();
#else
                r.process(io, io, 128);
#endif
                for (float x : a) if (!std::isfinite(x)) finite = false;
                ++blocks;
                std::this_thread::sleep_for(std::chrono::microseconds(50));
            }
        });
        bool ok = true;
        std::vector<uint8_t> state;
        std::vector<int> missing;
        for (int n = 0; n < 150; ++n)
        {
            Slot& s = r.slot(n * 3 % rack::kSlots);
            if (n % 7 == 6) s.unload(); else ok = put(r, n * 3 % rack::kSlots, n % 2 ? delay : bloom) && ok;
            s.setOn(n % 5 != 0); s.setMix((float)(n % 11) / 10.0f); s.setLevel((float)(n % 21) / 10.0f); s.setBand(n % 4); r.setCross(40.0f + (float)(n % 900), 400.0f + (float)(n % 9000));
            s.setMacro(n % rack::kMacros, (float)(n % 97) / 97.0f);
            s.setParam(n % 5, (float)(n % 89) / 89.0f);
            r.swap(n % rack::kSlots, n * 5 % rack::kSlots);
            r.saveState(state);
            if (n % 50 == 49) ok = r.loadState(state.data(), state.size(), find, missing) && missing.empty() && ok;
            std::this_thread::sleep_for(std::chrono::microseconds(n % 3 * 200));
            r.collect();
        }
        const long seen = blocks;
        while (blocks < seen + 20) std::this_thread::yield();
        stop = true;
        audio.join();
        check(ok && finite, "rack: 150 changes of all kinds while audio runs");
#if defined(RT_CHECK)
        check(hits == 0, "rack: audio thread without allocation, lock or file access (" + std::to_string(hits) + " calls)");
#endif
    }
}

int main(int argc, char** argv)
{
    if (argc < 2) return 2;
    const std::string dir = std::string(argv[1]) + "/";
    const std::string delay = dir + "StereoDelay.so", bloom = dir + "Bloom.so";
    auto run = [](Slot& s) { return [&s](float** io, int n) { s.process(io, io, n); }; };

    for (const char* name : {"StereoDelay", "Bloom", "Cathedral", "Sympathy"})
        for (int block : {32, 128, 512})
        {
            Slot s(hostClock);
            if (!open(s, dir + name + ".so", block)) { check(false, std::string(name) + " loads"); continue; }
            s.setMacro(1, 0.7f);
            const auto nested = render(block, 40000 / block, run(s));
            const auto direct = renderDirect(dir + name + ".so", block, 40000 / block, 0.7f);
            check(maxDiff(nested, direct) == 0.0 && rms(nested) > 1e-4,
                  std::string(name) + ", block " + std::to_string(block) + ": sample identical to direct loading");
        }

    {   // state round trip, chunk
        std::vector<uint8_t> state;
        std::vector<float> values, before, after;
        {
            Slot s(hostClock); open(s, delay);
            for (int i = 0; i < rack::kMacros; ++i) s.setMacro(i, 0.1f + 0.1f * (float)i);
            s.saveState(state);
            for (int i = 0; i < rack::kMacros; ++i) values.push_back(s.macroValue(i));
            before = render(128, 300, run(s));
        }
        Slot s(hostClock); open(s, delay);
        for (int i = 0; i < rack::kMacros; ++i) s.setMacro(i, 0.9f);    // like the SDK: parameters first, then state
        check(s.loadState(state.data(), state.size()), "state: accepted");
        bool same = true;
        for (int i = 0; i < rack::kMacros; ++i) same = same && s.macroValue(i) == values[(size_t)i];
        after = render(128, 300, run(s));
        check(same, "state: all values back");
        // Not compared with "before": there the plugin still glides from its defaults to the new values,
        // while a restored plugin starts at them. The direct plugin shows the same difference.
        std::vector<float> set;
        for (int i = 0; i < rack::kMacros; ++i) set.push_back(0.1f + 0.1f * (float)i);
        std::printf("INFO  moved vs restored, max difference: rack %g, direct %g\n", maxDiff(before, after),
                    maxDiff(renderDirectState(delay, set, false), renderDirectState(delay, set, true)));
        check(maxDiff(before, renderDirectState(delay, set, false)) == 0.0, "state: moved macros sound identical to direct loading");
        check(maxDiff(after, renderDirectState(delay, set, true)) == 0.0, "state: restored sound identical to a directly restored plugin");

        // damaged data
        bool refused = true;
        std::vector<uint8_t> now, again;
        s.saveState(now);
        for (size_t n = 0; n < state.size(); ++n) refused = !s.loadState(state.data(), n) && refused;
        for (size_t i = 0; i < 24; ++i) { auto bad = state; bad[i] ^= 0xFF; if (i >= 16 && i < 20) continue; refused = !s.loadState(bad.data(), bad.size()) && refused; }
        s.saveState(again);
        check(refused && now == again, "state: truncated and damaged headers refused, nothing changed");
        Slot other(hostClock); open(other, bloom);
        check(!other.loadState(state.data(), state.size()), "state: of another plugin refused");
        for (size_t i = 72; i < state.size(); ++i) { auto bad = state; bad[i] ^= 0xFF; s.loadState(bad.data(), bad.size()); }
        render(128, 10, run(s));
        check(true, "state: damaged child data does not crash");

        Slot missing(hostClock); open(missing, dir + "not-there.so");
        std::vector<uint8_t> kept;
        check(missing.loadState(state.data(), state.size()), "missing plugin: state accepted");
        missing.saveState(kept);
        check(kept == state, "missing plugin: state kept byte for byte");
        std::vector<float> in(128, 0.5f), out(128, 0.0f);
        float* i2[2] = {in.data(), in.data()}; float* o2[2] = {out.data(), out.data()};
        missing.process(i2, o2, 128);
        check(out == in, "missing plugin: audio passes through");
    }

    {   // a plugin without chunk support that writes overlong texts
        Slot a(hostClock), b(hostClock);
        check(open(a, dir + "bad5.so"), "no chunk support: loads");
        a.setMacro(0, 0.125f);
        std::vector<uint8_t> state;
        a.saveState(state);
        a.setMacro(0, 0.9f);
        check(a.macroValue(0) == 0.9f && a.loadState(state.data(), state.size()) && a.macroValue(0) == 0.125f, "no chunk support: values restored");
        check(a.macroText(0).size() == 300, "overlong text from a plugin is survived");
    }

    {   // a slow first block must not reach the audio thread
        Slot s(hostClock);
        const bool ok = open(s, dir + "bad7.so");
        float a[128] = {}, b[128] = {}; float* io[2] = {a, b};
        const auto start = std::chrono::steady_clock::now();
        s.process(io, io, 128);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        check(ok && ms < 20.0, "slow first block of an effect is run before hand-over");
    }

    {   // while an old effect is being freed, the screen must get its texts at once
        Slot s(hostClock);
        float a[128] = {}, b[128] = {}; float* io[2] = {a, b};
        bool ok = open(s, dir + "bad8.so");
        s.process(io, io, 128);
        ok = open(s, delay) && ok;
        s.process(io, io, 128);         // lets go of the slow one
        std::thread worker([&] { s.collect(); });
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        const auto start = std::chrono::steady_clock::now();
        const std::string name = s.macroName(0);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        worker.join();
        check(ok && !name.empty() && ms < 50.0, "freeing a slow effect does not hold up the screen");
    }

    {   // load errors
        const std::pair<const char*, const char*> cases[] = {
            {"not-there.so", "file missing"}, {"wrong-arch.so", "wrong architecture"}, {"text.so", "not a library"}, {"bad1.so", "no entry point"},
            {"bad2.so", "entry returns null"}, {"bad3.so", "wrong magic"}, {"bad4.so", "mono input"}, {"synth.so", "instrument"},
            {"rack/VST/rack-poc.so", "rack in rack"}};
        for (const auto& c : cases)
        {
            Slot s(hostClock);
            std::string error;
            const bool loaded = s.load(dir + c.first, error);
            check(!loaded && !error.empty(), std::string("refused: ") + c.second + " (" + error.substr(0, 40) + ")");
        }
    }

    {   // finding plugins, in the folder tree made by make_tree.py
        const std::string root = dir + "tree/VST2 Plugins";
        const rack::ScanResult r = rack::scanFolder(root, "file64", root + "/Self - VST - Self");
        std::string names;
        for (const auto& p : r.effects) names += p.name + "|";
        std::printf("INFO  found: %s of %d folders\n", names.c_str(), r.folders);
        check(names == "Bloom|broken library|K\xC3\xB6nig \xF0\x9F\x8E\xB9 \"FX\"|Single File|Stereo Delay|", "discovery: exactly the usable effects, sorted");
        check(r.folders == 18, "discovery: every plugin folder counted once, own folder left out");
        check(rack::scanFolder(dir + "nowhere", "file64", "").folders == 0, "discovery: missing folder");
        Slot s(hostClock);
        std::string error;
        bool loads = false;
        for (const auto& p : r.effects) if (p.name == "Stereo Delay") loads = s.load(p.file, error);
        check(loads, "discovery: found effect loads");
    }

    rackTests(dir);

#if defined(RT_CHECK)
    {   // forbidden calls on the audio thread, across a hand-over and knob moves
        Slot s(hostClock);
        int hits = 0;
        bool loaded = true;
        std::vector<float> a(128), b(128);
        float* io[2] = {a.data(), b.data()};
        Noise noise;
        for (int n = 0; n < 2000; ++n)
        {
            if (n % 500 == 0) loaded = open(s, n % 1000 == 0 ? delay : bloom) && loaded;
            s.setMacro(n % rack::kMacros, (float)(n % 97) / 97.0f);
            noise.fill(a, b);
            rtEnter(); s.process(io, io, 128); hits += rtLeave();
        }
        check(loaded && hits == 0, "audio thread: no allocation, lock or file access (" + std::to_string(hits) + " calls)");
        Slot bad(hostClock); open(bad, dir + "bad6.so");
        rtEnter(); bad.process(io, io, 128); hits = rtLeave();
        check(hits > 0, "audio thread: the check itself notices an allocating plugin");
    }
#endif

    {   // hand-over while audio runs, with knob moves, display reads and saving from the control side
        Slot s(hostClock);
        std::atomic<bool> stop{false}, finite{true};
        std::atomic<long> blocks{0};
        bool ok = open(s, delay);
        std::thread audio([&] {
            std::vector<float> a(128), b(128);
            float* io[2] = {a.data(), b.data()};
            Noise noise;
            while (!stop)
            {
                noise.fill(a, b);
                s.process(io, io, 128);
                for (float x : a) if (!std::isfinite(x)) finite = false;
                ++blocks;
                std::this_thread::sleep_for(std::chrono::microseconds(50));
            }
        });
        std::vector<uint8_t> state;
        for (int n = 0; n < 200; ++n)
        {
            std::string error;
            ok = s.load(n % 2 ? delay : bloom, error) && ok;
            for (int i = 0; i < rack::kMacros; ++i) s.setMacro(i, (float)((n * 7 + i) % 100) / 100.0f);
            s.macroText(n % rack::kMacros);
            s.saveState(state);
            if (n % 10 == 0) ok = s.loadState(state.data(), state.size()) && ok;
            std::this_thread::sleep_for(std::chrono::microseconds(n % 3 * 200));
            s.collect();
        }
        s.setMacro(2, 0.625f);
        const long seen = blocks;
        while (blocks < seen + 20) std::this_thread::yield();
        const bool arrived = std::fabs(s.macroValue(2) - 0.625f) < 1e-4f;
        stop = true;
        audio.join();
        check(ok && finite, "200 plugin changes while audio runs");
        check(arrived, "last knob move reaches the new plugin");
    }

    {   // 1000 instances, three times: a leak grows in every round, noise of the system does not
        auto cycle = [&](int count) {
            for (int n = 0; n < count; ++n)
            {
                Slot s(hostClock);
                open(s, delay);
                float a[128] = {}, b[128] = {}; float* io[2] = {a, b};
                s.process(io, io, 128);
            }
        };
        cycle(100);
        double least = 1e9;
        for (int round = 0; round < 3; ++round)
        {
            const double base = residentKb();
            cycle(1000);
            least = std::fmin(least, residentKb() - base);
        }
#if defined(SANITIZED)
        std::printf("INFO  1000 instances: %.0f KB growth (not judged under a sanitizer)\n", least);
#else
        check(least < 256, "1000 instances created and freed, growth " + std::to_string((int)least) + " KB");
#endif
    }

    std::printf("Result: %d of %d passed\n", checks - failures, checks);
    return failures == 0 ? 0 : 1;
}
