// Stands in for Intel's libxess.dll. The Direct3D 12 path is read (Init, SetVelocityScale, Execute); all its other functions are jumped to in
// the game's own file, kept beside this one.
#include "hand.hpp"
#define API extern "C" __declspec(dllexport) int32_t
namespace {
struct InitParams { uint32_t shown[2]; int32_t quality; uint32_t flags; };
struct ExecuteParams { ID3D12Resource *colour, *motion, *depth, *exposure, *mask, *output; float jitter[2], exposed; uint32_t reset, render[2]; };
static_assert(offsetof(ExecuteParams, jitter) == 48 && offsetof(ExecuteParams, reset) == 60 && offsetof(ExecuteParams, render) == 64);
enum : uint32_t { kHighRes = 1, kInverted = 2, kNdc = 1 << 4, kJittered = 1 << 7 };
constexpr int32_t kUnknown = -1000;
struct Known { void* context; uint32_t flags, shown[2]; float scale[2]; } g_known[16]; SRWLOCK g_table = SRWLOCK_INIT;
int32_t missing() { return kUnknown; }
template <class F> F of(const char* name) { return reinterpret_cast<F>(hand::original(name)); }
const char* const kNames[] = {
#define X(i, n) #n,
#include "xess_names.inc"
#undef X
};
}  // namespace
extern "C" { void* everlit_to[sizeof kNames / sizeof *kNames]; void* everlit_find(uint32_t i) { void* p = hand::original(kNames[i]); if (!p) p = reinterpret_cast<void*>(&missing); return everlit_to[i] = p; } }
// The first call of each finds it, with every register an argument may be in kept
asm(".text\n.globl everlit_first\neverlit_first:\n push %rcx\n push %rdx\n push %r8\n push %r9\n sub $0x68, %rsp\n movdqu %xmm0, 0x20(%rsp)\n movdqu %xmm1, 0x30(%rsp)\n movdqu %xmm2, 0x40(%rsp)\n movdqu %xmm3, 0x50(%rsp)\n mov %eax, %ecx\n call everlit_find\n"
    " movdqu 0x20(%rsp), %xmm0\n movdqu 0x30(%rsp), %xmm1\n movdqu 0x40(%rsp), %xmm2\n movdqu 0x50(%rsp), %xmm3\n add $0x68, %rsp\n pop %r9\n pop %r8\n pop %rdx\n pop %rcx\n jmp *%rax\n");
#define X(i, n) asm(".text\n.globl " #n "\n" #n ":\n mov everlit_to+8*" #i "(%rip), %rax\n test %rax, %rax\n jz 1f\n jmp *%rax\n1: mov $" #i ", %eax\n jmp everlit_first\n.section .drectve\n.ascii \" -export:" #n "\"\n.text\n");
#include "xess_names.inc"
#undef X

API xessD3D12Init(void* context, const InitParams* p) {
    static const auto f = of<int32_t (*)(void*, const InitParams*)>("xessD3D12Init"); if (!f) return kUnknown;
    const int32_t r = f(context, p);
    if (r >= 0 && context && p && (hand::g_major == 1 || hand::g_major == 2)) {   // above 0: a warning
        AcquireSRWLockExclusive(&g_table); Known* at = nullptr; for (Known& k : g_known) if (k.context == context) at = &k; if (!at) for (Known& k : g_known) if (!k.context) { at = &k; at->scale[0] = at->scale[1] = 1; break; }
        if (at) { at->context = context; at->flags = p->flags; at->shown[0] = p->shown[0]; at->shown[1] = p->shown[1]; }
        ReleaseSRWLockExclusive(&g_table);
    }
    return r;
}
API xessSetVelocityScale(void* context, float x, float y) {
    static const auto f = of<int32_t (*)(void*, float, float)>("xessSetVelocityScale"); if (!f) return kUnknown;
    const int32_t r = f(context, x, y);
    if (r >= 0 && context) { AcquireSRWLockExclusive(&g_table); Known* at = nullptr; for (Known& k : g_known) if (k.context == context) at = &k; if (!at) for (Known& k : g_known) if (!k.context) { at = &k; *at = {context, ~0u, {}, {}}; break; } if (at) { at->scale[0] = x; at->scale[1] = y; } ReleaseSRWLockExclusive(&g_table); }   // may come before Init
    return r;
}
API xessDestroyContext(void* context) {
    static const auto f = of<int32_t (*)(void*)>("xessDestroyContext"); if (!f) return kUnknown;
    AcquireSRWLockExclusive(&g_table); for (Known& k : g_known) if (context && k.context == context) k = {}; ReleaseSRWLockExclusive(&g_table);
    return f(context);
}
API xessD3D12Execute(void* context, void* list, const ExecuteParams* p) {
    static const auto f = of<int32_t (*)(void*, void*, const ExecuteParams*)>("xessD3D12Execute"); if (!f) return kUnknown;
    hand::Said s{}; Known k{}; if (context && p) { AcquireSRWLockShared(&g_table); for (const Known& x : g_known) if (x.context == context) k = x; ReleaseSRWLockShared(&g_table); }
    const bool say = k.context && k.flags != ~0u && k.shown[0] && k.shown[1];
    if (say) {
        s.depth = p->depth; s.motion = p->motion; memcpy(s.jitter, p->jitter, 8); memcpy(s.render, p->render, 8); memcpy(s.shown, k.shown, 8);
        const uint32_t* const of = k.flags & kHighRes ? s.shown : s.render;   // in pixels, or in the -1 to 1 across the frame, up being up
        s.scale[0] = k.scale[0] * (k.flags & kNdc ? 0.5f * float(of[0]) : 1.0f); s.scale[1] = k.scale[1] * (k.flags & kNdc ? -0.5f * float(of[1]) : 1.0f);
        s.flags = (k.flags & kInverted ? kFileInverted : 0) | (k.flags & kHighRes ? kFileShownMotion : 0) | (k.flags & kJittered ? kFileJitteredMotion : 0) | (p->reset ? kFileReset : 0);   // near and far are not told
    }
    const hand::Turn turn(say ? &s : nullptr);
    return f(context, list, p);
}
BOOL WINAPI DllMain(HINSTANCE self, DWORD why, void*) { if (why == DLL_PROCESS_ATTACH) { hand::g_self = self; DisableThreadLibraryCalls(self); } return TRUE; }
