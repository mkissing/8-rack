// Runs the rack plugin the way the MPC does, inside the folder tree of make_tree.py. Usage: plugin_test <library> [dump folder]
#include "mpc_vst2_abi.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <string>
#include <thread>
#include <vector>

// Same numbers as in Plugin.cpp
enum { kGuard, kView, kSelect, kLevel, kMessage, kCount, kSkin, kItems, kOn, kMix = 16, kFill = 24, kPick = 32,
       kBrowse = 44, kCancel, kForward, kBack, kRemove, kPrev, kNext, kDirect = 51, kName = 179, kBand = 307, kCross = 315, kAlias = 317, kUse = 445, kFar = 456, kAliasMore = 1352, kFarName = 1544, kAll = 1928 };
enum { kEmpty, kLoaded, kMissing, kLoading };
static int failures = 0, checks = 0;
static std::atomic<int> redraws{0}, latencyNews{0};
static std::string dumps;

static void check(bool ok, const std::string& what)
{
    ++checks;
    if (!ok) ++failures;
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
}
static VstIntPtr host(AEffect*, VstInt32 op, VstInt32, VstIntPtr, void*, float)
{
    static VstTimeInfo t = [] { VstTimeInfo i{}; i.tempo = 120; i.sampleRate = 44100; i.timeSigNumerator = i.timeSigDenominator = 4;
                                i.flags = kVstTempoValid | kVstPpqPosValid | kVstTimeSigValid; return i; }();
    if (op == audioMasterUpdateDisplay) ++redraws;
    if (op == audioMasterIOChanged) ++latencyNews;
    return op == audioMasterVersion ? kVstVersion : op == audioMasterGetTime ? (VstIntPtr)&t : 0;
}
static VstIntPtr rackHost(AEffect* e, VstInt32 op, VstInt32 i, VstIntPtr v, void* p, float o)
{
    return op == audioMasterVendorSpecific && i == 0x5261636B ? i : host(e, op, i, v, p, o);
}

struct Plugin
{
    AEffect* e;
    std::atomic<bool> stop{false}, finite{true};
    std::atomic<double> change{0.0};    // energy of output minus input in the last 100 blocks
    std::thread audio;
    explicit Plugin(AEffect* (*entry)(audioMasterCallback)) : e(entry(host))
    {
        send(effOpen); send(effSetSampleRate, 0, 44100); send(effSetBlockSize, 128); send(effMainsChanged, 1); send(effStartProcess);
        audio = std::thread([this] {
            unsigned seed = 1;
            double sum = 0;
            for (int n = 1; !stop; ++n)
            {
                float l[128], r[128], in[128]; float* io[2] = {l, r};
                for (int i = 0; i < 128; ++i) { seed = seed * 1664525u + 1013904223u; in[i] = l[i] = r[i] = 0.2f * (float)(int)seed / 2147483648.0f; }
                e->processReplacing(e, io, io, 128);
                for (int i = 0; i < 128; ++i) { if (!std::isfinite(l[i])) finite = false; sum += ((double)l[i] - in[i]) * ((double)l[i] - in[i]); }
                if (n % 100 == 0) { change = sum; sum = 0; }
                std::this_thread::sleep_for(std::chrono::microseconds(100));
            }
        });
    }
    ~Plugin() { stop = true; audio.join(); send(effStopProcess); send(effMainsChanged, 0); send(effClose); }
    VstIntPtr send(int op, VstIntPtr v = 0, float o = 0, void* p = nullptr, int i = 0) { return e->dispatcher(e, op, i, v, p, o); }
    std::string text(int i) { char t[1024] = {0}; send(effGetParamDisplay, 0, 0, t, i); return t; }
    float get(int i) { return e->getParameter(e, i); }
    void set(int i, float v) { e->setParameter(e, i, v); }
    int state(int i, int count) { return (int)std::lround(get(i) * (float)(count - 1)); }
    int fill(int p) { return state(kFill + p, 4); }
    template <class F> bool until(F&& f) { for (int n = 0; n < 2000; ++n) { if (f()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(10)); } return false; }
    void rest() { std::this_thread::sleep_for(std::chrono::milliseconds(150)); }
    void tap(int i) { set(i, get(i) >= 0.5f ? 0.0f : 1.0f); rest(); }       // as the MPC's button does
    void select(int p) { set(kSelect, (float)p / 7.0f); rest(); }
    bool pick(const std::string& name)      // from the open list
    {
        for (int page = 0; page < 20; ++page)
        {
            for (int i = 0; i < 12; ++i) if (text(kPick + i) == name) { const int p = state(kSelect, 8); tap(kPick + i); return until([&] { return fill(p) == kLoaded; }); }
            tap(kNext);
        }
        return false;
    }
    std::vector<uint8_t> save()
    {
        void* data = nullptr;
        const VstIntPtr size = send(effGetChunk, 0, 0, &data);
        return std::vector<uint8_t>((uint8_t*)data, (uint8_t*)data + size);
    }
    void dump(const std::string& name)      // for the SDK's preview_ui.py
    {
        if (dumps.empty()) return;
        auto clean = [](const std::string& s) { std::string o; for (char c : s) if (c != '"' && c != '\\' && (unsigned char)c >= 32) o += c; return o; };
        std::FILE* f = std::fopen((dumps + "/" + name + ".json").c_str(), "w");
        if (f == nullptr) return;
        std::fprintf(f, "{\"name\":\"8-Rack\",\"params\":[");
        for (int i = 0; i < e->numParams; ++i)
            std::fprintf(f, "%s{\"index\":%d,\"id\":null,\"name\":\"p%d\",\"label\":\"\",\"display\":\"%s\",\"default\":%f,\"automatable\":true,\"kind\":\"float\",\"choices\":[]}",
                         i ? "," : "", i, i, clean(text(i)).c_str(), (double)get(i));
        std::fprintf(f, "]}");
        std::fclose(f);
    }
};

int main(int argc, char** argv)
{
    if (argc < 2) return 2;
    if (argc > 2) dumps = argv[2];
    void* library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (library == nullptr) { std::printf("FAIL  %s\n", dlerror()); return 1; }
    const auto entry = (AEffect * (*)(audioMasterCallback)) dlsym(library, "VSTPluginMain");
    check(entry(rackHost) == nullptr, "refuses to run inside a rack");
    const std::string one = argc > 3 ? argv[3] : "Stereo Delay", two = argc > 4 ? argv[4] : "Bloom";

    {   // the very first start: the screens of the installed effects are taken over
        Plugin p(entry);
        const bool ready = p.until([&] { return p.state(kMessage, 8) == 6; });
        check(ready, "original screens taken over in the background, the display says so");
        if (argc <= 3) check(p.text(kMessage) == "1 screens, 1 more when used", "and that a large one waits");
        p.dump("ready");
        std::this_thread::sleep_for(std::chrono::milliseconds(3200));
        p.select(1);
        check(p.until([&] { return p.state(kMessage, 8) == 0; }), "the note goes with a tap");
    }
    {
        Plugin p(entry);
        p.tap(kBrowse); p.pick(one);
        const int first = p.state(kSkin, 64);
        std::this_thread::sleep_for(std::chrono::seconds(3));
        check(first > 0 && p.state(kMessage, 8) == 0, "inserted again: the effect has its own screen, nothing is done twice");
        if (argc <= 3)
        {
            const float before = p.get(kDirect + 1);
            p.set(kAlias, before > 0.5f ? 0.0f : 1.0f);     // the made-up screen has a list of choices for parameter 1
            check(p.until([&] { return std::fabs(p.get(kDirect + 1) - before) > 0.3f; }), "a list of choices on it moves the effect");
            check(p.text(kFar) == " " && p.text(kFarName) == " ", "nothing behind the last parameter of a small effect");
        }
    }
    if (argc <= 3)
    {
        Plugin p(entry);
        p.tap(kBrowse);
        const bool loaded = p.pick("Many");
        p.set(kFar + 22, 0.75f);
        const bool moved = p.until([&] { return p.text(kFar + 22) == "0.75"; });
        p.set(kAliasMore, 1.0f);
        p.rest();
        check(loaded && moved && p.text(kFarName + 22) == "Param 151" && p.text(kFar + 21) != "0.75", "parameters behind the first 128 can be moved and have names");
        check(p.state(kSkin, 64) == 0 && p.until([&] { return p.state(kMessage, 8) == 6; }) && p.text(kMessage).find("2 of 2 screens in") == 0, "the effect with the large screen is used: now that is taken over too");
        {
            Plugin q(entry);
            std::vector<uint8_t> kept = p.save();
            q.send(effSetChunk, (VstIntPtr)kept.size(), 0, kept.data());
            check(q.until([&] { return q.text(kFar + 22) == "0.75"; }), "and are saved with the project");
            check(q.state(kSkin, 64) > 0, "and the large screen is there");
        }
    }

    std::vector<uint8_t> state;
    std::string chain, knobs;
    auto names = [](Plugin& p) { std::string s; for (int i = 0; i < 8; ++i) s += p.text(kFill + i) + "|"; return s; };
    auto values = [](Plugin& p) { std::string s; for (int i = 0; i < 128; ++i) s += p.text(kDirect + i) + "|"; return s; };
    {
        Plugin p(entry);
        check(p.e->numParams == kAll, "1928 parameters, as the screen expects");
        check(p.until([&] { return p.change == 0.0; }) && p.fill(0) == kEmpty, "empty rack: sound unchanged");
        p.dump("leer");
        p.tap(kBrowse);
        check(p.state(kView, 2) == 1 && p.state(kMessage, 8) == 0 && p.state(kItems, 13) > 1, "list opens and says what to do");
        p.dump("auswahl");
        p.set(kMix, 0.3f); p.rest();
        check(p.text(kMix) == "locked" && p.get(kMix) == 1.0f, "list open: dry/wet is locked and says so");
        const int before = redraws;
        check(p.pick(one) && p.text(kFill) == one && p.state(kView, 2) == 0, "effect chosen, chain is back");
        check(p.until([&] { return p.change > 0.01; }) && p.until([&] { return redraws > before + 1; }), "effect is heard, screen redrawn");
        check(p.until([&] { return p.text(kDirect) != " " && p.text(kName) != " " && p.state(kCount, 129) > 3; }), "its knobs show names and values");
        p.set(kDirect + 1, 0.75f);
        check(p.until([&] { return std::fabs(p.get(kDirect + 1) - 0.75f) < 0.02f; }), "knob moved");
        const std::string knob = p.text(kDirect + 1);
        p.tap(kBrowse);
        p.set(kDirect + 1, 0.1f); p.set(kMix, 0.3f); p.rest();
        const bool locked = p.text(kDirect + 1) == "locked" && p.text(kMix) == "locked";
        p.tap(kCancel); p.rest();
        check(locked && p.text(kDirect + 1) == knob && p.text(kMix) == "100 %" && std::fabs(p.get(kDirect + 1) - 0.75f) < 0.02f, "Q-Links behind the open list change nothing");
        p.set(kDirect + 1, 0.6f); p.set(kMix, 0.5f); p.rest();
        check(p.text(kMix) == "50 %" && std::fabs(p.get(kDirect + 1) - 0.6f) < 0.02f, "list closed: they work again");
        p.set(kMix, 1.0f); p.set(kDirect + 1, 0.75f); p.rest();
        p.select(1);
        check(p.state(kView, 2) == 1, "tapping an empty slot opens the list");
        p.tap(kCancel);
        check(p.state(kView, 2) == 0 && p.fill(1) == kEmpty, "cancel leaves the slot empty");
        p.set(kMix + 1, 0.3f); p.rest();
        check(p.text(kMix + 1) == "100 %", "dry/wet of an empty slot stays at 100 %");
        p.tap(kBrowse);
        check(p.pick(two) && p.text(kFill + 1) == two, "second effect behind it");
        p.set(kMix + 1, 0.4f); p.set(kBand + 1, 2.0f / 3.0f); p.set(kOn, 0.0f); p.set(kLevel, 0.25f);
        check(p.text(kMix + 1) == "40 %" && p.text(kLevel) == "-6.0 dB", "dry/wet and level show their values");
        const std::string delayKnobs = [&] { p.select(0); return values(p); }();
        p.select(1);
        const std::string bloomKnobs = values(p);
        check(delayKnobs != bloomKnobs, "knobs follow the selected slot");
        p.tap(kForward);
        check(p.text(kFill) == two && p.text(kFill + 1) == one && p.state(kSelect, 8) == 0 && values(p) == bloomKnobs, "moved to the front, selection and knobs go along");
        check(p.text(kMix) == "40 %" && p.text(kBand) == "MID" && p.text(kBand + 1) == "FULL" && p.get(kOn) > 0.5f && p.get(kOn + 1) < 0.5f, "dry/wet, band and on/off go along");
        p.tap(kForward);
        check(p.text(kFill) == two, "first one cannot go further");
        p.dump("kette");
        auto place = [](double hz, double low, double high) { return (float)(std::log(hz / low) / std::log(high / low)); };
        const bool start = p.text(kCross) == "200 Hz" && p.text(kCross + 1) == "2.50 kHz";
        p.set(kCross, 1.0f); p.set(kCross + 1, 0.0f);
        const bool apart = p.text(kCross) == "1.00 kHz" && p.text(kCross + 1) == "1.50 kHz";
        p.set(kCross, place(120, 40, 1000)); p.set(kCross + 1, place(4000, 400, 16000));
        check(start && apart && p.text(kCross) == "120 Hz" && p.text(kCross + 1) == "4.00 kHz", "crossover frequencies: adjustable, never cross each other");
        const bool mids = p.state(kUse, 2) == 0 && p.state(kUse + 1, 2) == 1 && p.state(kUse + 2, 2) == 0;
        p.set(kBand + 1, 1.0f); p.rest();
        check(mids && p.state(kUse, 2) == 0 && p.state(kUse + 1, 2) == 1 && p.state(kUse + 2, 2) == 1, "display shows which bands are in use");
        p.dump("band");
        p.set(kBand + 1, 0.0f);
        std::string log = argv[1];
        for (int i = 0; i < 4; ++i) log = log.substr(0, log.find_last_of('/'));
        check(p.until([&] {
            std::string all; char line[512];
            if (std::FILE* f = std::fopen((log + "/8-Rack-Log.txt").c_str(), "r")) { while (std::fgets(line, sizeof(line), f)) all += line; std::fclose(f); }
            return all.find("CPU ") != std::string::npos && all.find(" MID > ") != std::string::npos;
        }), "log: share of the available time, with the chain it was measured for");
        for (int i = 0; i < 9; ++i) p.tap(kBack);
        check(p.text(kFill) == one && p.text(kFill + 7) == two && p.state(kSelect, 8) == 7, "moved to the very end");
        state = p.save();
        chain = names(p); knobs = values(p);
        check(p.finite, "no broken numbers");
    }
    {
        Plugin p(entry);
        p.send(effSetChunk, (VstIntPtr)state.size(), 0, state.data());
        check(names(p) == chain && values(p) != knobs, "project: chain is back at once");
        p.select(7);
        check(values(p) == knobs && p.text(kMix + 7) == "40 %" && p.text(kBand + 7) == "MID" && p.text(kCross) == "120 Hz" && p.text(kCross + 1) == "4.00 kHz" && p.text(kLevel) == "-6.0 dB" && p.get(kOn) < 0.5f, "project: all values are back");
        p.rest();
        check(names(p) == chain && p.state(kView, 2) == 0, "project: nothing happened that nobody tapped");
        p.tap(kRemove);
        check(p.fill(7) == kEmpty && p.text(kMix + 7) == "100 %" && p.text(kBand + 7) == "FULL", "effect removed");
        p.set(kOn, 1.0f);
        check(p.until([&] { return p.change > 0.01; }), "the other effect plays on");
        p.select(0);
        p.tap(kBrowse);
        const bool there = [&] { for (int i = 0; i < 12; ++i) if (p.text(kPick + i) == "broken library") { p.tap(kPick + i); return true; } return false; }();
        if (there) check(p.until([&] { return p.state(kMessage, 8) == 1; }) && p.text(kFill) == one && p.change > 0.01, "effect that cannot be loaded: message, the old one stays");
        p.send(effSetChunk, (VstIntPtr)state.size(), 0, state.data());
        p.send(effSetChunk, (VstIntPtr)state.size(), 0, state.data());
        check(names(p) == chain, "project loaded again into a running rack");
    }
    {   // a missing effect: its name is changed inside the saved state
        std::vector<uint8_t> other = state;
        const std::string part = argc > 3 ? one.substr(0, 5) : "Stereo Delay";
        for (size_t i = 0; i + part.size() <= other.size(); ++i) if (std::memcmp(&other[i], part.data(), part.size()) == 0) other[i] = 'X';
        Plugin p(entry);
        p.send(effSetChunk, (VstIntPtr)other.size(), 0, other.data());
        check(p.fill(0) == kMissing && p.text(kFill).find("MISSING") == 0 && p.fill(7) == kLoaded && p.state(kMessage, 8) == 2, "missing effect is named, the other one plays");
        p.dump("fehlt");
    }
    {   // an effect that took the MPC down while it was loaded: its name was left behind
        std::string drive = argv[1];
        for (int i = 0; i < 4; ++i) drive = drive.substr(0, drive.find_last_of('/'));
        const std::string journal = drive + "/.8-rack-loading-1-1", list = drive + "/8-Rack-Blocked.txt";
        const std::string key = [&] { std::string s(state.begin(), state.end()); const size_t end = s.find(one) + one.size(); size_t from = end; while (from > 0 && (unsigned char)s[from - 1] >= 32) --from; return s.substr(from, end - from); }();
        auto there = [](const std::string& path) { std::FILE* f = std::fopen(path.c_str(), "r"); if (f) std::fclose(f); return f != nullptr; };
        check(!there(list), "nothing blocked so far, although an effect could not be loaded");
        if (std::FILE* f = std::fopen(journal.c_str(), "w")) { std::fprintf(f, "another run:1\n%s\n", key.c_str()); std::fclose(f); }
        {
            Plugin p(entry);
            check(!there(journal) && there(list), "crash while loading is noticed at the next start");
            p.send(effSetChunk, (VstIntPtr)state.size(), 0, state.data());
            check(p.fill(0) == kMissing && p.fill(7) == kLoaded && p.state(kMessage, 8) == 4, "project opens without the blocked effect and says so");
            p.select(1);
            bool found = false;
            for (int page = 0; page < 20 && !found; ++page)
            {
                for (int i = 0; i < 12 && !found; ++i) if (p.text(kPick + i).compare(0, 24, ("BLOCKED: " + one).substr(0, 24)) == 0) { p.tap(kPick + i); found = true; }
                if (!found) p.tap(kNext);
            }
            check(found && p.until([&] { return p.state(kMessage, 8) == 4; }) && p.fill(1) == kEmpty, "blocked effect is marked in the list and not loaded");
            const std::vector<uint8_t> kept = p.save();
            std::remove(list.c_str());
            Plugin q(entry);
            q.send(effSetChunk, (VstIntPtr)kept.size(), 0, const_cast<uint8_t*>(kept.data()));
            check(q.fill(0) == kLoaded && q.fill(7) == kLoaded, "list deleted: the effect is back with the project");
        }
    }
    {
        Plugin p(entry);
        p.tap(kBrowse);
        std::this_thread::sleep_for(std::chrono::seconds(50));
        const bool open = p.state(kView, 2) == 1;
        p.tap(kNext);
        std::this_thread::sleep_for(std::chrono::seconds(20));
        check(open && p.state(kView, 2) == 1, "a tap keeps the list open");
        std::this_thread::sleep_for(std::chrono::seconds(42));
        check(p.state(kView, 2) == 0 && p.text(kMix) == "100 %", "list left open: closes after a minute, the lock ends");
    }
    if (argc > 3)       // with real effects: their own screens
    {
        Plugin p(entry);
        p.tap(kBrowse); p.pick(one); p.dump("effekt1");
        p.select(1); p.pick(two); p.dump("effekt2");
        check(p.state(kSkin, 64) > 0, "own screen chosen");
    }
    for (int n = 0; n < 5; ++n) { Plugin p(entry); p.send(effSetChunk, (VstIntPtr)state.size(), 0, state.data()); }
    check(true, "created, loaded and closed five times");
    std::printf("Result: %d of %d passed\n", checks - failures, checks);
    return failures == 0 ? 0 : 1;
}
