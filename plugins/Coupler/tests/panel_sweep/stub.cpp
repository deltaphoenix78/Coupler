// A stand-in for a hosted plugin: N parameters named X<n>, values kept, silent output.
#include "mpc_vst2_abi.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
struct Stub { AEffect fx; std::vector<float> v; };
static VstIntPtr disp(AEffect* e, VstInt32 op, VstInt32 idx, VstIntPtr, void* ptr, float)
{
    Stub* s = (Stub*)e->object;
    switch (op)
    {
        case effGetParamName: if (idx >= 0 && idx < (int)s->v.size()) std::snprintf((char*)ptr, 64, "X%d", idx); return 0;
        case effGetParamDisplay: if (idx >= 0 && idx < (int)s->v.size()) std::snprintf((char*)ptr, 64, "%.3f", s->v[(size_t)idx]); return 0;
        case effGetParamLabel: if (ptr) ((char*)ptr)[0] = 0; return 0;
        case effClose: delete s; return 0;
        default: return 0;
    }
}
static void setp(AEffect* e, VstInt32 i, float x) { Stub* s = (Stub*)e->object; if (i >= 0 && i < (int)s->v.size()) s->v[(size_t)i] = x; }
static float getp(AEffect* e, VstInt32 i) { Stub* s = (Stub*)e->object; return i >= 0 && i < (int)s->v.size() ? s->v[(size_t)i] : 0.0f; }
static void proc(AEffect*, float**, float** o, VstInt32 n) { std::memset(o[0], 0, sizeof(float) * n); std::memset(o[1], 0, sizeof(float) * n); }
extern "C" __attribute__((visibility("default"))) AEffect* VSTPluginMain(audioMasterCallback)
{
    Stub* s = new Stub();
    std::memset(&s->fx, 0, sizeof s->fx);
    const char* n = std::getenv("STUB_PARAMS");
    s->v.assign((size_t)(n ? std::atoi(n) : 64), 0.0f);
    s->fx.magic = kEffectMagic; s->fx.object = s; s->fx.dispatcher = disp; s->fx.setParameter = setp; s->fx.getParameter = getp;
    s->fx.processReplacing = proc; s->fx.numParams = (int)s->v.size(); s->fx.numOutputs = 2; s->fx.flags = effFlagsIsSynth | effFlagsCanReplacing;
    return &s->fx;
}
