// Deliberately odd plugins for the error tests. CASE selects one.
#include "mpc_vst2_abi.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

#define API extern "C" __attribute__((visibility("default")))

#if CASE == 12       // healthy, with more than 128 parameters
static float values[200] = {1.0f};
#else
static float values[3] = {0.25f, 0.5f, 0.75f};
#endif
static VstIntPtr dispatch(AEffect* e, VstInt32 op, VstInt32 i, VstIntPtr, void* p, float)
{
#if CASE == 8
    if (op == effClose) usleep(150000);     // slow to close
#endif
    if (op == effClose) std::free(e);
#if CASE == 12
    if (op == effGetParamName) { std::sprintf((char*)p, "Param %d", (int)i + 1); return 0; }
    if (op == effGetParamDisplay) { std::sprintf((char*)p, "%.2f", values[i]); return 0; }
#endif
    if (op == effGetParamName) std::sprintf((char*)p, "P%d", (int)i);
    if (op == effGetParamDisplay) { std::memset(p, 'x', 300); ((char*)p)[300] = 0; }    // far over the VST2 limit
    return 0;
}
static void setP(AEffect*, VstInt32 i, float v) { values[i] = v; }
static float getP(AEffect*, VstInt32 i) { return values[i]; }
static void run(AEffect*, float** in, float** out, VstInt32 n)
{
#if CASE == 6
    static void* volatile sink; sink = std::malloc(64); std::free(sink);    // proves that the audio thread check bites
#endif
#if CASE == 7
    static bool first = true; if (first) usleep(40000); first = false;      // slow first block, as seen in real effects
#endif
#if CASE == 9       // adds a constant, so its place before or after a gain is audible
    for (int c = 0; c < 2; ++c) for (int i = 0; i < n; ++i) out[c][i] = in[c][i] + 0.25f;
#elif CASE == 10    // nothing but 64 samples of reported latency
    static float line[2][64]; static int at = 0;
    for (int i = 0; i < n; ++i, at = (at + 1) % 64)
        for (int c = 0; c < 2; ++c) { const float x = in[c][i]; out[c][i] = line[c][at]; line[c][at] = x; }
#elif CASE == 11    // broken numbers
    for (int c = 0; c < 2; ++c) for (int i = 0; i < n; ++i) out[c][i] = in[c][i] / 0.0f - in[c][i] / 0.0f;
#else
    for (int c = 0; c < 2; ++c) for (int i = 0; i < n; ++i) out[c][i] = in[c][i] * values[0];
#endif
}

#if CASE == 1
API int somethingElse() { return 1; }
#else
API AEffect* VSTPluginMain(audioMasterCallback)
{
#if CASE == 2
    return nullptr;
#endif
#if CASE == 3
    static AEffect fixed;       // the host must not touch an object with a wrong magic, so nobody could free it
    AEffect* e = &fixed;
#else
    AEffect* e = (AEffect*)std::calloc(1, sizeof(AEffect));
#endif
    e->magic = CASE == 3 ? 0x1234 : kEffectMagic;
    e->dispatcher = dispatch; e->setParameter = setP; e->getParameter = getP; e->processReplacing = run;
    e->numParams = sizeof(values) / sizeof(values[0]); e->numPrograms = 1; e->numInputs = CASE == 4 ? 1 : 2; e->numOutputs = 2;
    e->flags = effFlagsCanReplacing; e->uniqueID = 0x42616400 + CASE; e->version = 1;
    if (CASE == 10) e->initialDelay = 64;
    return e;       // CASE 5: healthy, but without chunk support
}
#endif
