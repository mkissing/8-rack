// SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE-EXCEPTIONS.md)
// The rack as an MPC plugin: chain of eight effects, chosen, ordered and controlled on the touch screen.
//
// What the screen shows are parameter values and texts; skins/ is made by make_skin.py, which uses the same numbers.
// On, dry/wet and the tiles belong to a position in the chain. The knobs ("direct") are the first 128 parameters of
// the effect in the selected position. Knob moves arrive on the audio thread and go to the core without locks;
// everything slow (loading, closing, files, redraw requests) is done by the worker.
// The parameter layout is fixed since 0.9.0: never move or remove a parameter, only add new ones at the end.

#include "mpc_plugin.h"
#include "../../host-core/Discovery.h"
#include "../../host-core/Rack.h"
#include "Screens.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <dirent.h>
#include <fstream>
#include <thread>
#include <sys/resource.h>
#include <unistd.h>

namespace {
#if defined(__linux__) && defined(__aarch64__)
const char* const kFileKey = "file64";
#elif defined(__linux__) && defined(__arm__)
const char* const kFileKey = "file32";
#else
const char* const kFileKey = "fileNative";  // tests on the computer only
#endif
constexpr const char* kVersion = "0.9.10";
constexpr const char* kName = "8-Rack";         // also in plugin.json, from where the pictures and scripts take it
constexpr const char* kLogName = "8-Rack-Log.txt";
constexpr const char* kBlockedName = "8-Rack-Blocked.txt";      // effects that crashed while loading, one folder per line
constexpr const char* kJournal = ".8-rack-loading-";              // exists only while an effect is being loaded
constexpr int kPageSize = 12;       // effects per page of the list
constexpr int kDirectCount = 128;
constexpr int kSkinCount = 64;
constexpr int kFarCount = 896;        // parameters of an effect behind the first 128, for its own screen
constexpr int kFarNamed = 384;        // how many of them can show their names

std::string parentOf(const std::string& path) { return path.substr(0, path.find_last_of('/')); }
long long nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
}

class EightRack : public mpc::Plugin, private rack::Services
{
public:
    // Parameter 0 is nudged by the MPC on every prepare: keep it without effect.
    enum { kGuard, kView, kSelect, kLevel, kMessage, kCount, kSkin, kItems,
           kOn, kMix = kOn + rack::kSlots, kFill = kMix + rack::kSlots, kPick = kFill + rack::kSlots,
           kBrowse = kPick + kPageSize, kCancel, kForward, kBack, kRemove, kPrev, kNext,
           kDirect, kDirectName = kDirect + kDirectCount, kBand = kDirectName + kDirectCount,
           kCross = kBand + rack::kSlots, kAlias = kCross + 2, kAliasCount = 128, kUse = kAlias + kAliasCount, kShort = kUse + 3,
           kFar = kShort + rack::kSlots, kAliasMore = kFar + kFarCount, kAliasMoreCount = 192,
           kFarName = kAliasMore + kAliasMoreCount, kAll = kFarName + kFarNamed };       // only add at the end
    enum { kChain, kList };                             // values of kView
    enum { kFine, kFailed, kAbsent, kNoEffects, kCrashed, kTaking, kReady, kNotTaken, kMessages };    // values of kMessage, texts in make_skin.py
    enum { kEmpty, kLoaded, kMissing, kLoading };       // values of kFill

    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo i;
        i.name = kName;
        i.vendor = "nocolorsleft";
        i.uniqueId = MPC_FOURCC('N', 'l', '8', 'R');
        i.version = 910;     // 1.2.3 is 10203
        return i;
    }

    EightRack() : mpc::Plugin(makeInfo()), rack_(*this)
    {
        scan();
        const char* const infos[] = {"(unused)", "View", "Selected", "Level", "Message", "Count", "Skin", "Items"};
        for (int i = kGuard; i < kOn; ++i)
            add(infos[i], i == kLevel ? 0.5f : 0.0f, i == kLevel);
        numbered("Slot %d On", rack::kSlots, 1.0f, true, true);
        numbered("Slot %d Dry/Wet", rack::kSlots, 1.0f, true);
        numbered("Slot %d", rack::kSlots, 0.0f, false);
        numbered("Pick %d", kPageSize, 0.0f, false, true);
        for (const char* name : {"Browse", "Cancel", "Forward", "Back", "Remove", "Previous", "Next"}) add(name, 0.0f, false, true);
        numbered("Knob %d", kDirectCount, 0.0f, true);
        numbered("Name %d", kDirectCount, 0.0f, false);
        for (int i = 0; i < rack::kSlots; ++i)
        {
            const std::string number = std::to_string(i + 1);
            addParam(mpc::choiceParam(("p" + std::to_string(kBand + i)).c_str(), ("Slot " + number + " Band").c_str(), {"FULL", "LOW", "MID", "HIGH"}));
        }
        addParam(mpc::logParam(("p" + std::to_string(kCross)).c_str(), "Low/Mid", rack::kLowMin, rack::kLowMax, rack::kCrossLow, "Hz", 0));
        addParam(mpc::logParam(("p" + std::to_string(kCross + 1)).c_str(), "Mid/High", rack::kHighMin, rack::kHighMax, rack::kCrossHigh, "Hz", 0));
        numbered("Choice %d", kAliasCount, 0.0f, false);
        for (const char* name : {"Low In Use", "Mid In Use", "High In Use"}) add(name, 0.0f, false);
        numbered("Short %d", rack::kSlots, 0.0f, false);
        numbered("Far %d", kFarCount, 0.0f, false);
        numbered("More Choice %d", kAliasMoreCount, 0.0f, false);
        numbered("Far Name %d", kFarNamed, 0.0f, false);
        for (auto& p : pressed_) p.store(false);
        publish();
        worker_ = std::thread([this] { work(); });
    }

    ~EightRack() override
    {
        quit_.store(true);
        worker_.join();
        if (taker_.joinable()) taker_.join();
        if (trial_) rack::trialPassed(own_);        // removed in good order: the screens did no harm
    }

    void prepare(double sampleRate, int maxBlockSize) override
    {
        rack_.prepare(sampleRate, maxBlockSize);
        prepared_.store(true);
    }

    void process(mpc::ProcessContext& ctx) override
    {
        const auto began = std::chrono::steady_clock::now();
        rack_.process(const_cast<float**>(ctx.inputs), const_cast<float**>(ctx.outputs), ctx.numFrames);
        if (!measuring_.load(std::memory_order_acquire)) return;
        busy_ += std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
        heard_ += ctx.numFrames / sampleRate();
        if (heard_ < 5.0) return;
        load_.store((float)(busy_ / heard_), std::memory_order_relaxed);
        busy_ = heard_ = 0.0;
        measuring_.store(false, std::memory_order_release);
    }

    void parameterChanged(int index, float value) override      // any thread, also the audio thread
    {
        if (publisher_.load(std::memory_order_relaxed) == std::this_thread::get_id()) return;  // our own update of the screen
        if (index >= kFarName) return;
        if ((index >= kAlias && index < kUse) || index >= kAliasMore)       // a control on an effect's own screen that has a list of choices
        {
            const int skin = skin_.load(std::memory_order_acquire);
            if (skin > 0) for (const auto& a : skins_[(size_t)skin - 1].aliases) if (aliasAt(a.first) == index) setNormalised(knob(a.second), value);
        }
        else if (index >= kFar)
        {
            const int s = focus_.load(std::memory_order_acquire);
            if (s >= 0) rack_.slot(s).setParam(index - kFar + kDirectCount, value);
            turnedAt_.store(nowMs());
        }
        else if (index >= kCross && index < kAlias)
        {
            if (index == kCross) rack_.setCross(value, rack_.crossHigh());
            else rack_.setCross(rack_.crossLow(), value);
        }
        else if (index >= kBand && index < kCross)
        {
            at(index - kBand).setBand((int)std::lround(value));
            again_.store(true);
            changedAt_.store(nowMs());
        }
        else if (index >= kDirect && index < kDirectName)
        {
            if (locked_.load(std::memory_order_relaxed) && index < kDirect + kLinked) return;     // follow() puts the value back
            const int s = focus_.load(std::memory_order_acquire);
            if (s >= 0) rack_.slot(s).setParam(index - kDirect, value);
            turnedAt_.store(nowMs());
        }
        else if (index >= kPick && index < kDirect)
        {
            const bool on = value >= 0.5f;
            if (pressed_[index - kPick].exchange(on) == on) return;
            tappedAt_.store(nowMs());       // before the tap itself, see tick()
            tap_.store(index);
        }
        else if (index >= kFill || index == kView || (index >= kMessage && index <= kItems))
        {   // display only: whoever moved it, the screen must go on telling the truth
            const float truth = index < kPick || index >= kUse ? shown_[index].load(std::memory_order_relaxed) : value;
            if (value != truth) setNormalised(index, truth);
        }
        else if (index >= kMix)
        {   // a Q-Link reaches empty slots too; the next effect there must not start with a forgotten dry/wet
            const bool empty = shown_[kFill + index - kMix].load(std::memory_order_relaxed) < 0.2f;
            if (!empty && !locked_.load(std::memory_order_relaxed)) at(index - kMix).setMix(value);
            else if (value != at(index - kMix).mix()) setNormalised(index, at(index - kMix).mix());
        }
        else if (index >= kOn) at(index - kOn).setOn(value >= 0.5f);
        else if (index == kLevel) at(selected_.load()).setLevel(value * rack::kMaxLevel);
        else if (index == kSelect)
        {
            tappedAt_.store(nowMs());
            wanted_.store((int)std::lround(value * (float)(rack::kSlots - 1)));
        }
    }

    bool formatValue(int index, float value, std::string& out) override      // answers at once, never waits for loading
    {
        const long long now = nowMs();      // the MPC asks for every text when it opens the screen, see opened()
        if (askedFor_.fetch_add(1, std::memory_order_relaxed) == 0) askedFrom_.store(now, std::memory_order_relaxed);
        askedLast_.store(now, std::memory_order_relaxed);
        char text[32];
        if (index >= kFar)
        {
            if (index >= kAliasMore && index < kFarName) return false;      // the MPC writes the names of the choices
            const int s = focus_.load(std::memory_order_acquire);
            if (s >= 0) out = index >= kFarName ? rack_.slot(s).paramName(index - kFarName + kDirectCount) : rack_.slot(s).paramText(index - kFar + kDirectCount);
            if (s < 0 || out.empty()) out = " ";
            return true;
        }
        if (index >= kShort)
        {
            std::lock_guard<std::mutex> lock(texts_);
            out = shorts_[index - kShort];
            return true;
        }
        if (index >= kAlias) return false;      // the MPC writes the names of the choices
        if (index >= kCross)
        {
            const float hz = index == kCross ? rack_.crossLow() : rack::upperCross(rack_.crossLow(), rack_.crossHigh());    // what is heard
            if (hz < 999.5f) std::snprintf(text, sizeof(text), "%.0f Hz", (double)hz);
            else std::snprintf(text, sizeof(text), hz < 9995.0f ? "%.2f kHz" : "%.1f kHz", (double)hz / 1000.0);
            out = text;
            return true;
        }
        if (index >= kBand) return false;       // the names of the choices
        if (index >= kDirect)
        {
            const int s = focus_.load(std::memory_order_acquire);
            if (s < 0) out = "";
            else if (index < kDirect + kLinked && locked_.load(std::memory_order_relaxed)) out = "locked";
            else if (index >= kDirectName) out = rack_.slot(s).paramName(index - kDirectName);
            else out = rack_.slot(s).paramText(index - kDirect);
            if (out.empty()) out = " ";
            return true;
        }
        if (index >= kMix && index < kFill)
        {
            std::snprintf(text, sizeof(text), "%d %%", (int)std::lround(value * 100.0f));
            out = locked_.load(std::memory_order_relaxed) ? "locked" : text;
            return true;
        }
        if (index == kLevel)
        {
            if (value < 0.0005f) out = "off";
            else { std::snprintf(text, sizeof(text), "%+.1f dB", 20.0 * std::log10((double)value * rack::kMaxLevel)); out = text; }
            return true;
        }
        std::lock_guard<std::mutex> lock(texts_);
        if (index == kItems) out = pageText_;
        else if (index == kMessage) out = noteText_;
        else if (index >= kFill && index < kPick) out = names_[index - kFill];
        else if (index >= kPick && index < kBrowse) out = picks_[index - kPick];
        else return false;
        if (out.empty()) out = " ";
        return true;
    }

    void saveExtraState(std::vector<uint8_t>& out) override { rack_.saveState(out); }

    // Loads the effects right here: when the MPC goes on, the project sounds as it was saved.
    void loadExtraState(const uint8_t* data, size_t size) override
    {
        std::lock_guard<std::mutex> lock(loading_);
        tap_.store(kNone);      // restoring the parameters looked like taps
        wanted_.store(selected_.load());
        std::vector<int> missing;
        const bool ok = rack_.loadState(data, size, [this](const std::string& key) {
            for (const rack::FoundPlugin& p : effects_)
                if (p.folder == key && !blocked(key)) { begin(key); return p.file; }
            return std::string();
        }, missing);
        end();
        log(ok ? "PROJECT LOADED: " + chain() : std::string("PROJECT: saved chain unreadable, nothing loaded"));
        for (int s = 0; s < rack::kSlots; ++s) if (rack_.slot(s).loaded()) useScreen(rack_.slot(s).key());
        for (int s : missing) log("  MISSING or not fitting: " + rack_.slot(s).key());
        view_ = kChain;
        message_ = missing.empty() ? kFine : kAbsent;
        for (int s : missing) if (blocked(rack_.slot(s).key())) message_ = kCrashed;
        publish();
        dirty_ = true;
    }

private:
    static constexpr int kNone = -1, kLinked = 8;      // kLinked: effect knobs on the Q-Links of CHAIN
    static constexpr long long kListTime = 60000, kTrialTime = 20000;     // ms

    void add(const char* name, float value, bool automatable, bool button = false)
    {
        char id[16];
        std::snprintf(id, sizeof(id), "p%d", numParams());
        mpc::Param p = button ? mpc::boolParam(id, name, value >= 0.5f) : mpc::floatParam(id, name, 0.0f, 1.0f, value);
        p.automatable = automatable;
        addParam(p);
    }
    void numbered(const char* pattern, int count, float value, bool automatable, bool button = false)
    {
        for (int i = 0; i < count; ++i)
        {
            std::string name = pattern;
            name.replace(name.find("%d"), 2, std::to_string(i + 1));
            add(name.c_str(), value, automatable, button);
        }
    }

    static int knob(int n) { return n < kDirectCount ? kDirect + n : kFar + n - kDirectCount; }       // of the effect's parameter n
    static int aliasAt(int n) { return n < kAliasCount ? kAlias + n : kAliasMore + n - kAliasCount; }

    rack::Slot& at(int position) { return rack_.slot(rack_.slotAt(position)); }

    // Own drive first, then everything else the MPC has mounted.
    void scan()
    {
        const std::string own = mpc::detail::computePluginFolder();   // not mpc::pluginFolder(), it is cached for the whole process
        own_ = own;
        ownRoot_ = parentOf(own);
        recover();
        std::vector<std::string> roots{ownRoot_};
        auto addRoot = [&](const std::string& r) { if (std::find(roots.begin(), roots.end(), r) == roots.end()) roots.push_back(r); };
        if (DIR* media = opendir("/media"))
        {
            while (const dirent* e = readdir(media)) if (e->d_name[0] != '.') addRoot(std::string("/media/") + e->d_name + "/VST2 Plugins");
            closedir(media);
        }
        addRoot("/nvme/VST2 Plugins");
        for (const std::string& root : roots)
            for (const rack::FoundPlugin& p : rack::scanFolder(root, kFileKey, own).effects)
                if (p.manufacturer != "Multirack" && p.name.compare(0, 6, kName) != 0      // its own test builds and other copies of itself
                    && std::none_of(effects_.begin(), effects_.end(), [&](const rack::FoundPlugin& e) { return e.folder == p.folder; }))
                    effects_.push_back(p);
        log(std::string("=== ") + kName + " " + kVersion + " started, " + std::to_string(effects_.size()) + " effects");
        if (!rack::startScreens(own_, runId())) this->log("SCREENS withdrawn: the MPC stopped soon after they were new. The next ones need half the memory.");
        trial_ = ::access((own_ + "/Content/screens.trial").c_str(), F_OK) == 0;
        skins_ = rack::readScreens(own_);
        if (skins_.size() > (size_t)kSkinCount - 1) skins_.clear();
        for (auto& s : skins_)
            for (const auto& a : s.aliases)
                if (a.first < 0 || a.first >= kAliasCount + kAliasMoreCount || a.second < 0 || a.second >= kDirectCount + kFarCount) { s.aliases.clear(); break; }
    }

    // ----- An effect that crashes takes the whole MPC software with it. So its name is written down before it is loaded
    // and struck out afterwards. A name that is still there at the next start is blocked, or the project would crash
    // the MPC each time it is opened. Not from the audio thread.
    std::string drive(const std::string& name) const { return parentOf(ownRoot_) + "/" + name; }

    static std::string runId()      // this run of the MPC software: another rack in it may be loading right now
    {
        std::string boot;
        std::ifstream f("/proc/sys/kernel/random/boot_id");
        std::getline(f, boot);
        return boot + ":" + std::to_string((long)getpid());
    }

    void begin(const std::string& folder)
    {
        std::FILE* f = std::fopen(journal_.c_str(), "w");
        if (f == nullptr) return;
        std::fprintf(f, "%s\n%s\n", runId().c_str(), folder.c_str());
        std::fflush(f);
        fsync(fileno(f));
        std::fclose(f);
    }
    void end() { std::remove(journal_.c_str()); }

    bool blocked(const std::string& folder) const { return std::find(blocked_.begin(), blocked_.end(), folder) != blocked_.end(); }

    void recover()
    {
        static std::atomic<int> count{0};
        journal_ = drive(kJournal + std::to_string((long)getpid()) + "-" + std::to_string(++count));
        const std::string log = drive(kLogName);
        std::ifstream size(log, std::ios::ate | std::ios::binary);
        if (size && size.tellg() > 512 * 1024) std::remove(log.c_str());     // the log must not grow for ever
        std::ifstream list(drive(kBlockedName));
        for (std::string line; std::getline(list, line);)
        {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (!line.empty()) blocked_.push_back(line);
        }
        std::vector<std::string> left;
        if (DIR* dir = opendir(parentOf(ownRoot_).c_str()))
        {
            while (const dirent* e = readdir(dir)) if (std::string(e->d_name).find(kJournal) == 0) left.push_back(drive(e->d_name));
            closedir(dir);
        }
        for (const std::string& path : left)
        {
            std::string run, folder;
            { std::ifstream f(path); std::getline(f, run); std::getline(f, folder); }
            if (run == runId()) continue;
            if (!folder.empty() && !blocked(folder))
            {
                blocked_.push_back(folder);
                if (std::FILE* f = std::fopen(drive(kBlockedName).c_str(), "a"))
                {
                    std::fprintf(f, "%s\n", folder.c_str());
                    std::fflush(f);
                    fsync(fileno(f));
                    std::fclose(f);
                }
                this->log("BLOCKED, the MPC stopped while loading it: " + folder);
            }
            std::remove(path.c_str());
        }
    }

    // Not from the audio thread. Written through to the drive, so the last line survives a crash.
    void log(const std::string& line)
    {
        const std::time_t t = std::time(nullptr);
        std::tm tm{};
        localtime_r(&t, &tm);
        char when[32];
        std::snprintf(when, sizeof(when), "%02d.%02d. %02d:%02d:%02d  ", tm.tm_mday % 100, (tm.tm_mon + 1) % 100, tm.tm_hour % 100, tm.tm_min % 100, tm.tm_sec % 100);
        std::FILE* f = std::fopen(drive(kLogName).c_str(), "a");
        if (f == nullptr) return;
        std::fprintf(f, "%s%s\n", when, line.c_str());
        std::fclose(f);
    }

    std::string label(const std::string& folder) const
    {
        for (const rack::FoundPlugin& p : effects_) if (p.folder == folder) return p.name;
        const size_t i = folder.find(" - VST - ");      // "maker - VST - name"
        return i == std::string::npos ? folder : folder.substr(i + 9);
    }
    // The MPC gets 31 bytes of a text. Cut before that, and never inside a character.
    static std::string fit(std::string s)
    {
        if (s.size() <= 31) return s;
        size_t n = 28;
        while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) --n;
        return s.substr(0, n) + "...";
    }

    void show(int index, int state, int count)      // a little above the step, so that rounding cannot miss it
    {
        const float v = std::min(1.0f, ((float)state + 0.1f) / (float)(count - 1));
        if (index != kSelect) shown_[index].store(v, std::memory_order_relaxed);
        setNormalised(index, v);
    }

    // Brings everything on the screen in line with the rack. loading_ is held.
    void publish()
    {
        publisher_.store(std::this_thread::get_id());
        const int sel = selected_.load();
        rack::Slot& slot = at(sel);
        const bool loaded = slot.loaded();
        const int pages = std::max(1, ((int)effects_.size() + kPageSize - 1) / kPageSize);
        page_ = std::min(std::max(page_, 0), pages - 1);
        const int items = std::min(kPageSize, (int)effects_.size() - page_ * kPageSize);
        int skin = 0;
        for (size_t i = 0; loaded && i < skins_.size(); ++i) if (skins_[i].folder == slot.key()) skin = (int)i + 1;
        {
            std::lock_guard<std::mutex> lock(texts_);
            for (int p = 0; p < rack::kSlots; ++p)
            {
                const std::string key = at(p).key();
                const int fill = p == loadingAt_ ? kLoading : at(p).loaded() ? kLoaded : key.empty() ? kEmpty : kMissing;
                names_[p] = fit(fill == kLoading ? "loading ..." : fill == kEmpty ? "+  ADD EFFECT" : (fill == kMissing ? "MISSING: " : "") + label(key));
                shorts_[p] = fill == kEmpty ? " " : label(key);
                shorts_[p] = shorts_[p].substr(0, std::min(shorts_[p].find(" - "), (size_t)11));    // "ABC - Compressor"
                show(kFill + p, fill, 4);
            }
            for (int i = 0; i < kPageSize; ++i) 
            {
                if (i >= items) { picks_[i].clear(); continue; }
                const rack::FoundPlugin& e = effects_[(size_t)(page_ * kPageSize + i)];
                picks_[i] = fit((blocked(e.folder) ? "BLOCKED: " : "") + e.name);
            }
            pageText_ = "Page " + std::to_string(page_ + 1) + " of " + std::to_string(pages) + ",  " + std::to_string(effects_.size()) + " effects";
        }
        for (int p = 0; p < rack::kSlots; ++p)
        {
            setNormalised(kOn + p, at(p).on() ? 1.0f : 0.0f);
            setNormalised(kMix + p, at(p).mix());
            set(kBand + p, (float)at(p).band());
        }
        set(kCross, rack_.crossLow());
        set(kCross + 1, rack_.crossHigh());
        for (int b = 0; b < 3; ++b)
        {
            bool used = false;
            for (int p = 0; p < rack::kSlots; ++p) used = used || (at(p).loaded() && at(p).band() == rack::kBass + b);
            show(kUse + b, used, 2);
        }
        setNormalised(kLevel, slot.level() / rack::kMaxLevel);
        focus_.store(kNone);        // knob moves between here and the new values would belong to the wrong effect
        const int all = std::min(slot.paramCount(), kDirectCount + kFarCount), count = std::min(all, kDirectCount);
        for (int i = 0; i < kDirectCount + kFarCount; ++i) setNormalised(knob(i), i < all ? slot.paramValue(i) : 0.0f);
        skin_.store(skin, std::memory_order_release);
        alias();
        focus_.store(loaded ? rack_.slotAt(sel) : kNone, std::memory_order_release);
        show(kView, view_, 2);
        locked_.store(view_ == kList);
        show(kMessage, message_ != kFine ? message_ : effects_.empty() ? (int)kNoEffects : note_, kMessages);
        show(kSelect, sel, rack::kSlots);
        show(kCount, count, kDirectCount + 1);
        show(kSkin, skin, kSkinCount);
        show(kItems, items, kPageSize + 1);
        publisher_.store(std::thread::id());
    }

    void alias()        // the aliases of the screen that is shown follow their parameters
    {
        const int skin = skin_.load();
        if (skin > 0) for (const auto& a : skins_[(size_t)skin - 1].aliases) setNormalised(aliasAt(a.first), getNormalised(knob(a.second)));
    }

    // Effects move their own parameters too: a preset sets many at once, a meter never rests. loading_ is held.
    void follow()
    {
        if (nowMs() - followedAt_ < 300 || nowMs() - turnedAt_.load() < 400) return;    // not against a hand on the knob
        followedAt_ = nowMs();
        rack::Slot& slot = at(selected_.load());
        if (focus_.load() == kNone || !slot.loaded()) return;
        publisher_.store(std::this_thread::get_id());
        bool moved = false;
        for (int i = 0; i < std::min(slot.paramCount(), kDirectCount + kFarCount); ++i)
        {
            const float v = slot.paramValue(i);
            if (std::fabs(v - getNormalised(knob(i))) < 0.002f) continue;
            setNormalised(knob(i), v);
            moved = true;
        }
        const int skin = skin_.load();
        if (skin > 0) for (const auto& a : skins_[(size_t)skin - 1].aliases)
            moved = moved || getNormalised(knob(a.second)) != getNormalised(aliasAt(a.first));
        if (moved) alias();
        publisher_.store(std::thread::id());
        dirty_ = dirty_ || moved;
    }

    void redraw()       // loading_ is held
    {
        dirty_ = false;
        redrawnAt_ = nowMs();
        requestDisplayUpdate();
    }

    void load(int i)
    {
        const rack::FoundPlugin& p = effects_[(size_t)i];
        const int sel = selected_.load();
        rack::Slot& slot = at(sel);
        view_ = kChain;
        if (blocked(p.folder)) { message_ = kCrashed; return; }
        loadingAt_ = sel;
        publish();
        redraw();
        log("LOAD " + p.name + " into slot " + std::to_string(sel + 1));
        const long long start = nowMs();
        std::string error;
        begin(p.folder);
        const bool ok = slot.load(p.file, error, p.folder);
        end();
        loadingAt_ = kNone;
        log(ok ? "  loaded in " + std::to_string(nowMs() - start) + " ms, latency " + std::to_string(slot.latency()) : "  ERROR " + error);
        if (!ok) message_ = kFailed;
        else useScreen(p.folder);
    }

    // Some screens come along only when their effect is used, because they make opening the rack slow.
    void useScreen(const std::string& folder)       // loading_ is held
    {
        if (!rack::useScreen(own_, folder)) return;
        log("  its own screen comes along from now on");
        asked_ = false;
    }

    // How long the MPC takes to build the screen: from the first to the last text of a burst.
    void opened()
    {
        if (askedFor_.load() == 0 || nowMs() - askedLast_.load() < 500) return;
        const int texts = askedFor_.exchange(0);
        if (texts < 200 || openings_ >= 20) return;
        ++openings_;
        log("OPENED in " + std::to_string(askedLast_.load() - askedFrom_.load()) + " ms, " + std::to_string(texts) + " texts");
    }

    void tick()         // loading_ is held
    {
        const int sel = selected_.load();
        bool changed = again_.exchange(false);
        // A project being restored first looks like taps and clears them a moment later. The time is read last and
        // written first, so a fresh tap is never taken for an old one.
        int tap = tap_.load();
        const int want = wanted_.load();
        if (nowMs() - tappedAt_.load() >= 60)
        {
            if (tap != kNone) tap_.compare_exchange_strong(tap, kNone);
            if (tap != kNone || want != sel)
            {
                changed = true;
                message_ = kFine;
                listAt_ = nowMs();
                if (note_ != kTaking && view_ == kChain && nowMs() - notedAt_ > 3000) note_ = kFine;     // it was there to be read
            }
            if (want != sel)
            {
                selected_.store(want);
                view_ = at(want).key().empty() ? kList : kChain;
            }
            else if (tap >= kPick && tap < kBrowse)
            {
                const int i = page_ * kPageSize + tap - kPick;
                if (view_ == kList && i < (int)effects_.size()) load(i);
            }
            else if (tap == kBrowse) view_ = kList;
            else if (tap == kCancel) view_ = kChain;
            else if (tap == kPrev) --page_;
            else if (tap == kNext) ++page_;
            else if ((tap == kForward && sel > 0) || (tap == kBack && sel < rack::kSlots - 1))
            {
                const int to = tap == kForward ? sel - 1 : sel + 1;
                rack_.swap(sel, to);
                selected_.store(to);        // the selection stays with the effect
                wanted_.store(to);
            }
            else if (tap == kRemove)
            {
                rack::Slot& slot = at(sel);
                log("REMOVED from slot " + std::to_string(sel + 1) + ": " + slot.key());
                slot.unload();
                slot.setOn(true);
                slot.setMix(1.0f);
                slot.setLevel(1.0f);
                slot.setBand(rack::kFull);
            }
        }
        // Someone may have left the list open and gone to another page: the lock must not last.
        if (view_ == kList && nowMs() - listAt_ >= kListTime) { view_ = kChain; changed = true; }
        if (taking_.exchange(false))
        {
            std::lock_guard<std::mutex> lock(texts_);
            noteText_ = std::to_string(screensDone_.load()) + " of " + std::to_string(screensAll_.load()) + ", " + std::to_string((nowMs() - takingSince_ + 500) / 1000) + " s";
            if (note_ != kTaking) { note_ = kTaking; changed = true; }
            dirty_ = true;
        }
        if (changed) { publish(); dirty_ = true; changedAt_.store(nowMs()); }
        follow();
        measure();
        opened();
        screens();
        if (rack_.latency() != info().latencySamples) setLatency(rack_.latency());
        if (dirty_ && nowMs() - redrawnAt_ >= 300) redraw();
    }

    std::string chain()
    {
        std::string all;
        const char* const bands[] = {"", " LOW", " MID", " HIGH"};
        for (int p = 0; p < rack::kSlots; ++p)
            if (at(p).loaded()) all += (all.empty() ? "" : " > ") + label(at(p).key()) + bands[at(p).band()] + (at(p).on() ? "" : " (off)");
        return all.empty() ? "empty" : all;
    }

    // The original screens of the installed effects: taken over in a thread of its own, soon after the start and only
    // when effects have come, gone or changed. The MPC reads the result when a rack is inserted the next time.
    void screens()      // loading_ is held
    {
        static std::atomic<bool> busy{false};       // one rack at a time
        if (trial_ && nowMs() - startedAt_ > kTrialTime) { trial_ = false; rack::trialPassed(own_); }
        const int took = took_.exchange(kNone);
        if (took != kNone)
        {
            taker_.join();
            busy.store(false);
            if (took == (int)rack::Screens::kReady)
            {
                trial_ = false;     // what is on trial now are the new ones, and this rack does not show them
                const size_t waiting = rack::waitingScreens(own_).size();
                const std::string time = " in " + std::to_string((nowMs() - takingSince_ + 500) / 1000) + " s", done = std::to_string(screensDone_.load());
                const std::string result = waiting > 0 ? done + " screens, " + std::to_string(waiting) + " more when used" : done + " of " + std::to_string(screensAll_.load()) + " screens" + time;
                log("  " + result + (waiting > 0 ? time : ""));
                for (int s = 0; s < rack::kSlots; ++s) if (rack_.slot(s).loaded()) useScreen(rack_.slot(s).key());     // loaded meanwhile
                std::lock_guard<std::mutex> lock(texts_);
                noteText_ = result;
            }
            note_ = took == (int)rack::Screens::kReady ? kReady : took == (int)rack::Screens::kFailed ? kNotTaken : kFine;
            notedAt_ = nowMs();
            publish();
            dirty_ = true;
        }
        if (asked_ || quit_.load() || nowMs() - startedAt_ < 1500 || busy.exchange(true)) return;
        asked_ = true;
        rack::ScreenJob job;
        job.direct = kDirect;
        job.directs = kDirectCount;
        job.names = kDirectName;
        job.far = kFar;
        job.fars = kFarCount;
        job.farNames = kFarName;
        job.farNamed = kFarNamed;
        job.skin = kSkin;
        job.skins = kSkinCount;
        for (int i = 0; i < kAliasCount + kAliasMoreCount; ++i) job.aliases.push_back(aliasAt(i));
        job.rack = own_;
        for (const rack::FoundPlugin& p : effects_) job.effects.push_back(p.root + "/" + p.folder);
        job.run = runId();
        job.memory = pictureMemory();
        job.stop = [this] { return quit_.load(); };
        job.log = [this](const std::string& line) { log(line); };
        job.progress = [this](int done, int all) { screensDone_.store(done); screensAll_.store(all); taking_.store(true); };
        takingSince_ = nowMs();
        taker_ = std::thread([this, job] {
#if defined(__linux__)
            setpriority(PRIO_PROCESS, 0, 10);       // of this thread only: the MPC comes first
#endif
            int result = (int)rack::Screens::kFailed;
            try { result = (int)rack::takeScreens(job); } catch (...) {}
            took_.store(result);
        });
    }

    static unsigned long long pictureMemory()       // 30 % of what is free, 1600 MB at most
    {
        std::ifstream all("/proc/meminfo");
        unsigned long long most = 1600ull << 20, kb = 0;
        for (std::string line; std::getline(all, line);)
            if (std::sscanf(line.c_str(), "MemAvailable: %llu", &kb) == 1) most = std::min(most, kb * 1024 / 10 * 3);
        return most;
    }

    // Two seconds after the last change, for five seconds: how much of the available time does the chain need?
    void measure()
    {
        const long long change = changedAt_.load();
        if (change != measuredFor_ && !measuring_.load() && nowMs() - change >= 2000)
        {
            measuredFor_ = change;
            load_.store(0.0f);
            measuring_.store(true, std::memory_order_release);
        }
        const float load = load_.load(std::memory_order_relaxed);
        if (load <= 0.0f || measuring_.load(std::memory_order_acquire)) return;
        load_.store(0.0f);
        char text[32];
        std::snprintf(text, sizeof(text), "CPU %.2f %%: ", (double)load * 100.0);
        if (chain() != "empty") log(text + chain());
        std::ifstream status("/proc/self/status"), all("/proc/meminfo");
        std::string memory;
        for (std::string line; std::getline(status, line);) if (line.find("VmRSS") == 0) memory += line;
        for (std::string line; std::getline(all, line);) if (line.find("MemAvailable") == 0 || line.find("MemTotal") == 0) memory += "  " + line;
        if (!memory.empty()) log("  " + memory);
    }

    void work()
    {
        // The SDK hands host and effect over after the constructor. Before the first prepare there is nobody to talk to.
        while (!quit_.load() && !prepared_.load()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        while (!quit_.load())
        {
            { std::lock_guard<std::mutex> lock(loading_); tick(); }
            rack_.collect();
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }

    const VstTimeInfo* time(VstIntPtr flags) override
    {
        if (host_ == nullptr || effect_ == nullptr) return nullptr;
        return reinterpret_cast<const VstTimeInfo*>(host_(effect_, audioMasterGetTime, 0, flags, nullptr, 0.0f));
    }

    std::string ownRoot_;                       // these are fixed after the constructor
    std::vector<rack::FoundPlugin> effects_;
    std::string own_;                           // the rack's folder
    std::vector<rack::TakenScreen> skins_;
    std::vector<std::string> blocked_;
    std::string journal_;
    rack::Rack rack_;

    std::mutex loading_;                        // worker and project loading; never taken for a text or for saving
    long long listAt_ = 0;                     // last tap while the list was open
    // The Q-Links belong to the page and go on turning the chain behind the list. The plugin cannot tell them from
    // automation, so while the list is open it takes neither for what they reach: dry/wet and the first knobs.
    std::atomic<bool> locked_{false};
    int view_ = kChain, page_ = 0, loadingAt_ = kNone;
    int message_ = kFine, note_ = kFine;        // the note stands where the message does, and gives way to it
    long long notedAt_ = 0, startedAt_ = nowMs();
    bool trial_ = false;                        // the screens are new, see Screens.h
    bool dirty_ = false;
    long long redrawnAt_ = 0, followedAt_ = 0;

    std::mutex texts_;                          // held for moments only
    std::string pageText_, noteText_, names_[rack::kSlots], shorts_[rack::kSlots], picks_[kPageSize];

    std::atomic<std::thread::id> publisher_{};
    std::atomic<int> selected_{0}, wanted_{0};  // positions
    std::atomic<bool> again_{false};            // a change that other parts of the screen depend on
    std::atomic<int> skin_{0};                  // number of the own screen that is shown, from 1
    std::atomic<long long> turnedAt_{0};        // last move of a knob
    std::atomic<int> focus_{kNone};             // slot that the knobs belong to
    std::atomic<int> tap_{kNone};
    std::atomic<long long> tappedAt_{0};
    std::atomic<float> shown_[kAll] = {};      // what the display parameters have to say
    std::atomic<bool> pressed_[kDirect - kPick];
    std::atomic<long long> changedAt_{0};
    long long measuredFor_ = 0;                 // worker only
    std::atomic<bool> measuring_{false};        // while true, the next two belong to the audio thread
    double busy_ = 0.0, heard_ = 0.0;           // seconds
    std::atomic<float> load_{0.0f};             // result, share of real time
    std::atomic<bool> quit_{false}, prepared_{false};
    bool asked_ = false;
    std::atomic<int> askedFor_{0};              // texts since the last pause
    std::atomic<long long> askedFrom_{0}, askedLast_{0};
    int openings_ = 0;
    std::atomic<bool> taking_{false};
    std::atomic<int> screensDone_{0}, screensAll_{0};
    long long takingSince_ = 0;
    std::atomic<int> took_{kNone};              // result of taker_
    std::thread worker_, taker_;
};

// Instead of MPC_PLUGIN_ENTRY: a rack inside a rack must be refused before its constructor does anything.
extern "C" MPC_EXPORT AEffect* VSTPluginMain(audioMasterCallback host)
{
    if (rack::hostIsRack(host)) return nullptr;
    MPC_PLUGIN_ENTRY_BODY(EightRack)
}
