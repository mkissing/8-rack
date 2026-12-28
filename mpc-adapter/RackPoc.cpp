// MPC side of the proof of concept: one slot, one fixed child from Content/, eight macros, measurements.
// The parameter layout is a test layout, not the one of the product.

#include "mpc_plugin.h"
#include "Slot.h"

#include <ctime>
#if defined(__APPLE__)
#include <mach/mach.h>
#else
#include <unistd.h>
#endif

namespace {

#if defined(__APPLE__)
const char* const kChildFile = "child-native.so";
#elif defined(__aarch64__)
const char* const kChildFile = "child-arm64.so";
#elif defined(__arm__)
const char* const kChildFile = "child-arm32.so";
#else
const char* const kChildFile = "child-native.so";
#endif

uint64_t nowNs()
{
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}

double residentMb()     // whole process, i.e. the MPC software plus everything it has loaded
{
#if defined(__APPLE__)
    mach_task_basic_info info;
    mach_msg_type_number_t n = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, (task_info_t)&info, &n) != KERN_SUCCESS) return 0.0;
    return (double)info.resident_size / 1048576.0;
#else
    long total = 0, resident = 0;
    std::FILE* f = std::fopen("/proc/self/statm", "r");
    if (f == nullptr) return 0.0;
    if (std::fscanf(f, "%ld %ld", &total, &resident) != 2) resident = 0;
    std::fclose(f);
    return (double)resident * (double)sysconf(_SC_PAGESIZE) / 1048576.0;
#endif
}

} // namespace

class RackPoc : public mpc::Plugin, private rack::Services
{
public:
    // Parameter 0 is nudged by the MPC on every prepare: keep it without effect.
    enum { kGuard, kStatus, kCpu, kCpuMax, kMemory, kMacroFirst };

    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo i;
        i.name = "Rack PoC";
        i.vendor = "Multirack";
        i.uniqueId = MPC_FOURCC('M', 'r', 'P', '1');
        i.version = 100;
        return i;
    }

    RackPoc() : mpc::Plugin(makeInfo()), slot_(*this)
    {
        // Not mpc::contentPath(): it holds a static std::string.
        std::string error;
        const bool ok = slot_.load(mpc::detail::computePluginFolder() + "/Content/" + kChildFile, error);
        status_ = ok ? "OK loaded" : error.substr(0, 31);
        info_.latencySamples = slot_.latency();

        info("guard", "(unused)");
        info("status", "Status");
        info("cpu", "CPU Block");
        info("cpumax", "CPU Max");
        info("mem", "Memory");
        for (int i = 0; i < rack::kMacros; ++i)
        {
            char id[16], fallback[16];
            std::snprintf(id, sizeof(id), "macro%d", i + 1);
            std::snprintf(fallback, sizeof(fallback), "Macro %d", i + 1);
            const std::string name = slot_.macroName(i);
            addParam(mpc::floatParam(id, name.empty() ? fallback : name.c_str(), 0.0f, 1.0f, slot_.macroValue(i)));
        }
    }

    void prepare(double sampleRate, int maxBlockSize) override
    {
        slot_.prepare(sampleRate, maxBlockSize);
        lastNs_.store(0, std::memory_order_relaxed);
        maxNs_.store(0, std::memory_order_relaxed);
    }

    void process(mpc::ProcessContext& ctx) override
    {
        const uint64_t start = nowNs();
        slot_.process(const_cast<float**>(ctx.inputs), const_cast<float**>(ctx.outputs), ctx.numFrames);
        const uint32_t ns = (uint32_t)(nowNs() - start);
        lastNs_.store(ns, std::memory_order_relaxed);
        if (ns > maxNs_.load(std::memory_order_relaxed)) maxNs_.store(ns, std::memory_order_relaxed);
    }

    void parameterChanged(int index, float value) override { slot_.setMacro(index - kMacroFirst, value); }

    bool formatValue(int index, float, std::string& out) override
    {
        char text[32];
        switch (index)
        {
            case kGuard:  out = "-"; return true;
            case kStatus: out = status_; return true;
            case kCpu:    std::snprintf(text, sizeof(text), "%.1f us", lastNs_.load() / 1000.0); out = text; return true;
            case kCpuMax: std::snprintf(text, sizeof(text), "%.1f us", maxNs_.load() / 1000.0); out = text; return true;
            case kMemory: std::snprintf(text, sizeof(text), "%.0f MB", residentMb()); out = text; return true;
            default: break;
        }
        out = slot_.macroText(index - kMacroFirst);
        return !out.empty();
    }

    void saveExtraState(std::vector<uint8_t>& out) override { slot_.saveState(out); }

    void loadExtraState(const uint8_t* data, size_t size) override
    {
        if (!slot_.loadState(data, size) || !slot_.loaded()) return;
        for (int i = 0; i < rack::kMacros; ++i) setNormalised(kMacroFirst + i, slot_.macroValue(i));
    }

private:
    void info(const char* id, const char* name)
    {
        mpc::Param p = mpc::floatParam(id, name, 0.0f, 1.0f, 0.0f);
        p.automatable = false;
        addParam(p);
    }

    const VstTimeInfo* time(VstIntPtr flags) override
    {
        if (host_ == nullptr || effect_ == nullptr) return nullptr;
        return reinterpret_cast<const VstTimeInfo*>(host_(effect_, audioMasterGetTime, 0, flags, nullptr, 0.0f));
    }

    rack::Slot slot_;
    std::string status_;
    std::atomic<uint32_t> lastNs_{0}, maxNs_{0};
};

// Instead of MPC_PLUGIN_ENTRY: a rack inside a rack must be refused before its constructor loads anything.
extern "C" MPC_EXPORT AEffect* VSTPluginMain(audioMasterCallback host)
{
    if (rack::hostIsRack(host)) return nullptr;
    MPC_PLUGIN_ENTRY_BODY(RackPoc)
}
