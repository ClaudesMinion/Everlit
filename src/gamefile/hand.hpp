// The part every stand-in shares: the original beside us, and what one call of the upscaler says, handed to the layer.
// It is never the reason a game fails: whatever is not as expected, the call goes on to the original and nothing is said. It waits for
// nothing, writes no file, reads no setting, and allocates only in the first call.
#pragma once
#include <windows.h>
#include <d3d12.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#define VK_NO_PROTOTYPES
#include "vulkan/vulkan_core.h"
#include "share.h"

namespace hand {
inline HMODULE g_self, g_original; inline INIT_ONCE g_once = INIT_ONCE_STATIC_INIT; inline int g_major = 0;

inline BOOL CALLBACK load(PINIT_ONCE, void*, void**) {   // <name>.dll is ours, <name>.everlit-original.dll the game's own
    wchar_t p[1024]; const DWORD n = GetModuleFileNameW(g_self, p, 900);
    if (n < 5 || n >= 900) return TRUE;
    wcscpy(p + n - 4, L".everlit-original.dll");
    if (!(g_original = LoadLibraryExW(p, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH))) return TRUE;
    DWORD none = 0; const DWORD size = GetFileVersionInfoSizeW(p, &none); if (!size) return TRUE;
    if (void* b = HeapAlloc(GetProcessHeap(), 0, size)) {
        VS_FIXEDFILEINFO* f = nullptr; UINT l = 0;
        if (GetFileVersionInfoW(p, 0, size, b) && VerQueryValueW(b, L"\\", reinterpret_cast<void**>(&f), &l) && f && l >= sizeof *f) g_major = HIWORD(f->dwFileVersionMS);
        HeapFree(GetProcessHeap(), 0, b);
    }
    return TRUE;
}
inline void* original(const char* name) {
    InitOnceExecuteOnce(&g_once, load, nullptr, nullptr);
    return g_original ? reinterpret_cast<void*>(GetProcAddress(g_original, name)) : nullptr;
}

struct Interop : IUnknown {   // vkd3d-proton's ID3D12DXVKInteropDevice
    virtual HRESULT STDMETHODCALLTYPE GetDXGIAdapter(REFIID, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetInstanceExtensions(UINT*, const char**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceExtensions(UINT*, const char**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFeatures(const void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetVulkanHandles(VkInstance*, VkPhysicalDevice*, VkDevice*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetVulkanQueueInfo(ID3D12CommandQueue*, VkQueue*, UINT32*) = 0;
    virtual void STDMETHODCALLTYPE GetVulkanImageLayout(ID3D12Resource*, D3D12_RESOURCE_STATES, VkImageLayout*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetVulkanResourceInfo(ID3D12Resource*, UINT64*, UINT64*) = 0;
};
inline const GUID kInterop = {0x39da4e09, 0xbd1c, 0x4198, {0x9f, 0xae, 0x86, 0xbb, 0xe3, 0xbe, 0x41, 0xfd}};
inline const GUID kDevice = {0x189819f1, 0x1db6, 0x4b57, {0xbe, 0x54, 0x18, 0x21, 0x33, 0x9b, 0x85, 0xf7}};

inline SRWLOCK g_lock = SRWLOCK_INIT; inline EverlitFileBlock* g_block; inline ID3D12Device* g_device; inline Interop* g_interop; inline HMODULE g_theirs; inline volatile LONG g_quiet;

inline HMODULE home(const void* object) {   // whose code an object runs: only vkd3d-proton's own may be asked for its image
    HMODULE m = nullptr; const void* const code = **static_cast<const void* const* const*>(object);
    return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>(code), &m) ? m : nullptr;
}
inline bool introduce(VkDevice device) {   // the block's address, to the layer
    HMODULE vk = GetModuleHandleW(L"winevulkan.dll"); if (!vk) vk = GetModuleHandleW(L"vulkan-1.dll"); if (!vk) return false;
    const auto gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(GetProcAddress(vk, "vkGetDeviceProcAddr")); if (!gdpa) return false;
    const auto make = reinterpret_cast<PFN_vkCreateShaderModule>(gdpa(device, "vkCreateShaderModule")); const auto end = reinterpret_cast<PFN_vkDestroyShaderModule>(gdpa(device, "vkDestroyShaderModule"));
    if (!make || !end) return false;
    char t[64] = {}; snprintf(t, sizeof t, EVERLIT_FILE_TEXT "%016llx", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(g_block)));
    uint32_t c[64] = {0x07230203, 0x00010000, 0, 6, 0, 2 << 16 | 17, 1, 3 << 16 | 14, 0, 1, 5 << 16 | 15, 5, 1, 0x6e69616d, 0, 6 << 16 | 16, 1, 17, 1, 1, 1}, w = 21;   // a compute shader that does nothing, with the text as its OpString
    const uint32_t words = uint32_t(strlen(t)) / 4 + 1, rest[] = {2 << 16 | 19, 3, 3 << 16 | 33, 4, 3, 5 << 16 | 54, 3, 1, 0, 4, 2 << 16 | 248, 5, 1 << 16 | 253, 1 << 16 | 56};
    c[w++] = (2 + words) << 16 | 7; c[w++] = 2; memcpy(c + w, t, strlen(t)); w += words; memcpy(c + w, rest, sizeof rest); w += sizeof rest / 4;
    VkShaderModuleCreateInfo ci = {}; ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO; ci.codeSize = w * 4; ci.pCode = c; VkShaderModule m = VK_NULL_HANDLE;
    if (make(device, &ci, nullptr, &m) != VK_SUCCESS) return false;
    end(device, m, nullptr); return true;
}
inline bool known(ID3D12Resource* r) {   // of the device we know, which is found with the first one
    if (home(r) == nullptr || (g_theirs && home(r) != g_theirs)) return false;
    ID3D12Device* d = nullptr; if (FAILED(r->GetDevice(kDevice, reinterpret_cast<void**>(&d))) || !d) return false;
    const bool same = d == g_device;
    if (same) { d->Release(); return true; }
    Interop* io = nullptr; VkInstance vi; VkPhysicalDevice vp; VkDevice vd = VK_NULL_HANDLE;
    if (home(d) == home(r) && SUCCEEDED(d->QueryInterface(kInterop, reinterpret_cast<void**>(&io))) && io && home(io) == home(r) && SUCCEEDED(io->GetVulkanHandles(&vi, &vp, &vd)) && vd) {
        if (!g_block) {
            g_block = static_cast<EverlitFileBlock*>(VirtualAlloc(nullptr, sizeof *g_block, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));   // never freed: the layer reads it
            if (g_block) { memcpy(g_block->magic, EVERLIT_FILE_MAGIC, 8); g_block->version = kFileVersion; g_block->size = sizeof *g_block; }
        }
        if (g_block && introduce(vd)) { g_device = d; g_interop = io; g_theirs = home(r); io->Release(); d->Release(); return true; }   // compared by address only; asked only with a resource of its own in hand
    }
    if (io) io->Release();
    d->Release(); return false;
}

struct Said { ID3D12Resource *depth, *motion; float scale[2], jitter[2], near_, far_, metres; uint32_t render[2], shown[2], flags; };
struct Turn {   // around the original's call
    int at = -1;
    explicit Turn(const Said* s) {
        if (!s || g_quiet >= 8 || !s->motion) return;
        AcquireSRWLockExclusive(&g_lock);
        UINT64 im[2] = {}, off[2] = {};
        if ((s->depth && !known(s->depth)) || !known(s->motion) || (s->depth && FAILED(g_interop->GetVulkanResourceInfo(s->depth, &im[0], &off[0]))) || FAILED(g_interop->GetVulkanResourceInfo(s->motion, &im[1], &off[1])) || (s->depth && !im[0]) || !im[1]) { InterlockedIncrement(&g_quiet); ReleaseSRWLockExclusive(&g_lock); return; }
        const uint64_t n = g_block->latest + 1; EverlitFileFrame& f = g_block->ring[n % kFileRing];
        f.seq = 0; MemoryBarrier();
        f.depth = im[0]; f.motion = im[1]; memcpy(f.scale, s->scale, 8); memcpy(f.jitter, s->jitter, 8); f.near_ = s->near_; f.far_ = s->far_; f.metres = s->metres; memcpy(f.render, s->render, 8); memcpy(f.shown, s->shown, 8); f.flags = s->flags;
        MemoryBarrier(); f.seq = n; g_block->latest = n;
        for (int i = 0; i < kFileOpen && at < 0; ++i) if (!g_block->open[i].thread) { g_block->open[i].seq = n; MemoryBarrier(); g_block->open[i].thread = reinterpret_cast<uint64_t>(NtCurrentTeb()); at = i; }
        if (at >= 0) InterlockedIncrement(reinterpret_cast<volatile LONG*>(&g_block->opened));
        ReleaseSRWLockExclusive(&g_lock);
    }
    ~Turn() { if (at >= 0) { g_block->open[at].thread = 0; InterlockedDecrement(reinterpret_cast<volatile LONG*>(&g_block->opened)); } }
};
}  // namespace hand
