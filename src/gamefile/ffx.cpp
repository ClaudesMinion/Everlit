// Stands in for FidelityFX's amd_fidelityfx_dx12.dll (FSR 3.1) and amd_fidelityfx_loader_dx12.dll (SDK 2): the same five functions, each handed
// on to the game's own file, kept beside this one. Only the upscaler's call is read, and only its named fields (the API's public header, MIT).
#include "hand.hpp"
#define API extern "C" __declspec(dllexport) uint32_t
namespace {
struct Header { uint64_t type; Header* next; };
struct Resource { void* resource; uint32_t kind, format, width, height, depth, mips, flags, usage, state; };
struct Create { Header header; uint32_t flags, max_render[2], max_shown[2]; void* message; };
struct Upscale {
    Header header; void* list; Resource colour, depth, motion, exposure, reactive, composition, output; float jitter[2], scale[2]; uint32_t render[2], shown[2];
    bool sharpen; float sharpness, delta, exposed; bool reset; float near_, far_, fov, metres; uint32_t flags;
};
static_assert(sizeof(Resource) == 48 && offsetof(Upscale, jitter) == 360 && offsetof(Upscale, reset) == 408 && offsetof(Upscale, flags) == 428);
constexpr uint64_t kCreateUpscale = 0x00010000, kDispatchUpscale = 0x00010001;
enum : uint32_t { kOk = 0, kError = 1, kNoProvider = 4 };
struct Known { void* context; uint32_t flags, shown[2]; } g_known[16]; SRWLOCK g_table = SRWLOCK_INIT;

template <class F> F of(const char* name) { return reinterpret_cast<F>(hand::original(name)); }
}  // namespace

API ffxCreateContext(void** context, Header* desc, const void* memory) {
    static const auto f = of<uint32_t (*)(void**, Header*, const void*)>("ffxCreateContext"); if (!f) return kNoProvider;
    const uint32_t r = f(context, desc, memory);
    if (r == kOk && context && *context && desc && desc->type == kCreateUpscale && (hand::g_major == 1 || hand::g_major == 2)) {   // another version: nothing is read
        const auto* c = reinterpret_cast<const Create*>(desc); AcquireSRWLockExclusive(&g_table);
        for (Known& k : g_known) if (!k.context || k.context == *context) { k = {*context, c->flags, {c->max_shown[0], c->max_shown[1]}}; break; }
        ReleaseSRWLockExclusive(&g_table);
    }
    return r;
}
API ffxDestroyContext(void** context, const void* memory) {
    static const auto f = of<uint32_t (*)(void**, const void*)>("ffxDestroyContext"); if (!f) return kError;
    if (context) { AcquireSRWLockExclusive(&g_table); for (Known& k : g_known) if (k.context == *context) k = {}; ReleaseSRWLockExclusive(&g_table); }
    return f(context, memory);
}
API ffxConfigure(void** context, const Header* desc) { static const auto f = of<uint32_t (*)(void**, const Header*)>("ffxConfigure"); return f ? f(context, desc) : uint32_t(kError); }
API ffxQuery(void** context, Header* desc) { static const auto f = of<uint32_t (*)(void**, Header*)>("ffxQuery"); return f ? f(context, desc) : uint32_t(kNoProvider); }
API ffxDispatch(void** context, const Header* desc) {
    static const auto f = of<uint32_t (*)(void**, const Header*)>("ffxDispatch"); if (!f) return kError;
    hand::Said s{}; bool say = false;
    if (context && *context && desc && desc->type == kDispatchUpscale) {
        Known k{}; AcquireSRWLockShared(&g_table); for (const Known& x : g_known) if (x.context == *context) k = x; ReleaseSRWLockShared(&g_table);
        if (k.context) {
            const auto& u = *reinterpret_cast<const Upscale*>(desc); say = true;
            s = {static_cast<ID3D12Resource*>(u.depth.resource), static_cast<ID3D12Resource*>(u.motion.resource), {u.scale[0], u.scale[1]}, {u.jitter[0], u.jitter[1]}, u.near_, u.far_, u.metres, {u.render[0], u.render[1]}, {u.shown[0], u.shown[1]}, u.reset ? uint32_t(kFileReset) : 0u};
            if (!s.shown[0] || !s.shown[1]) { s.shown[0] = k.shown[0]; s.shown[1] = k.shown[1]; }
            s.flags |= (k.flags & 1 << 3 ? kFileInverted : 0) | (k.flags & 1 << 4 ? kFileInfinite : 0) | (k.flags & 1 << 1 ? kFileShownMotion : 0) | (k.flags & 1 << 2 ? kFileJitteredMotion : 0);
        }
    }
    const hand::Turn turn(say ? &s : nullptr);
    return f(context, desc);
}
BOOL WINAPI DllMain(HINSTANCE self, DWORD why, void*) { if (why == DLL_PROCESS_ATTACH) { hand::g_self = self; DisableThreadLibraryCalls(self); } return TRUE; }
