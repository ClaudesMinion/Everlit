// The "game's own file" of the tests: FidelityFX's five functions. Every call is written down, and the upscaler's does work that depends on all it is given
#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define API extern "C" __declspec(dllexport) uint32_t
struct Header { uint64_t type; Header* next; };
struct Resource { ID3D12Resource* resource; uint32_t kind, format, width, height, depth, mips, flags, usage, state; };
struct Upscale {
    Header header; ID3D12GraphicsCommandList* list; Resource colour, depth, motion, exposure, reactive, composition, output; float jitter[2], scale[2]; uint32_t render[2], shown[2];
    bool sharpen; float sharpness, delta, exposed; bool reset; float near_, far_, fov, metres; uint32_t flags;
};
static FILE* g_log; static int g_calls; static ID3D12RootSignature* g_root; static ID3D12PipelineState* g_pipe; static ID3D12DescriptorHeap* g_heap; static ID3D12Device* g_dev; static int g_at;
static void say(const char* f, const void* bytes, size_t n) {
    if (!g_log) { char p[MAX_PATH]; if (!GetEnvironmentVariableA("CALLS", p, MAX_PATH)) return; g_log = fopen(p, "w"); if (!g_log) return; }
    uint64_t h = 1469598103934665603ull; for (size_t i = 0; i < n; ++i) h = (h ^ static_cast<const uint8_t*>(bytes)[i]) * 1099511628211ull;
    fprintf(g_log, "%d %s %016llx\n", ++g_calls, f, static_cast<unsigned long long>(h)); fflush(g_log);
}
static const char* kShader = "Texture2D<float4> c:register(t0); Texture2D<float> d:register(t1); Texture2D<float2> m:register(t2); RWTexture2D<float4> o:register(u0);"
    "cbuffer k:register(b0){float2 jitter,scale; uint2 render,shown;} [numthreads(8,8,1)] void main(uint3 i:SV_DispatchThreadID){ if(any(i.xy>=shown))return; uint2 p=i.xy*render/shown;"
    "float4 v=c[p]; v.b=saturate(v.b+0.02*d[p]+0.001*m[p].x*scale.x+0.01*jitter.x); v.a=1; o[i.xy]=v; }";
static bool ready(ID3D12Device* d) {
    if (g_pipe) return true;
    g_dev = d; ID3DBlob *cs = nullptr, *err = nullptr, *sig = nullptr;
    if (FAILED(D3DCompile(kShader, strlen(kShader), nullptr, nullptr, nullptr, "main", "cs_5_0", 0, 0, &cs, &err))) { printf("ORIGINAL shader: %s\n", err ? static_cast<char*>(err->GetBufferPointer()) : "?"); return false; }
    D3D12_DESCRIPTOR_RANGE r[2] = {{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 3, 0, 0, 0}, {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 3}}; D3D12_ROOT_PARAMETER p[2] = {};
    p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; p[0].DescriptorTable = {2, r}; p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; p[1].Constants = {0, 0, 8};
    D3D12_ROOT_SIGNATURE_DESC rd = {2, p, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err)) || FAILED(d->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&g_root)))) return false;
    D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {}; pd.pRootSignature = g_root; pd.CS = {cs->GetBufferPointer(), cs->GetBufferSize()}; D3D12_DESCRIPTOR_HEAP_DESC hd = {D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 256, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    return SUCCEEDED(d->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&g_heap))) && SUCCEEDED(d->CreateComputePipelineState(&pd, IID_PPV_ARGS(&g_pipe)));
}
API ffxCreateContext(void** c, Header* d, const void*) { say("create", &d->type, 8); say("create.flags", d + 1, 20); static int n; *c = reinterpret_cast<void*>(uintptr_t(0x1000 + ++n)); return 0; }
API ffxDestroyContext(void** c, const void*) { say("destroy", c, 8); *c = nullptr; return 0; }
API ffxConfigure(void**, const Header* d) { say("configure", &d->type, 8); return 3; }
API ffxQuery(void**, Header* d) { say("query", &d->type, 8); return 2; }
static uint32_t work(const Upscale& u);
API ffxDispatch(void**, const Header* d) { say("dispatch", &d->type, 8); return d->type == 0x00010001 ? work(*reinterpret_cast<const Upscale*>(d)) : 7; }
#ifndef FSR_ONLY
// and XeSS's
struct Init { uint32_t shown[2]; int32_t quality; uint32_t flags; }; static Init g_init; static float g_scale[2];
struct Execute { ID3D12Resource *colour, *motion, *depth, *exposure, *mask, *output; float jitter[2], exposed; uint32_t reset, render[2]; };
API xessD3D12CreateContext(ID3D12Device*, void** c) { say("xess.create", "", 0); *c = &g_init; return 0; }
API xessD3D12Init(void*, const Init* p) { say("xess.init", p, sizeof *p); g_init = *p; return 0; }
API xessSetVelocityScale(void*, float x, float y) { const float v[2] = {x, y}; say("xess.scale", v, 8); g_scale[0] = x; g_scale[1] = y; return 0; }
API xessGetJitterScale(void*, float* x, float* y) { say("xess.jitter", "", 0); *x = 0.25f; *y = 0.75f; return 0; }
API xessDestroyContext(void*) { say("xess.destroy", "", 0); return 0; }
API xessD3D12Execute(void*, ID3D12GraphicsCommandList* list, const Execute* p) {
    Upscale u = {}; u.list = list; u.colour.resource = p->colour; u.depth.resource = p->depth; u.motion.resource = p->motion; u.output.resource = p->output; memcpy(u.jitter, p->jitter, 8); memcpy(u.scale, g_scale, 8); memcpy(u.render, p->render, 8); memcpy(u.shown, g_init.shown, 8); u.reset = p->reset; return work(u);
}
#endif
static uint32_t work(const Upscale& u) { say("dispatch.said", u.jitter, sizeof u - offsetof(Upscale, jitter)); say("dispatch.colour", &u.colour.kind, 36);
    ID3D12Device* dev = nullptr; if (FAILED(u.list->GetDevice(IID_PPV_ARGS(&dev)))) return 3; dev->Release(); if (!ready(dev)) return 3;
    const UINT step = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV); const int at = g_at++ % 64 * 4; D3D12_CPU_DESCRIPTOR_HANDLE h = g_heap->GetCPUDescriptorHandleForHeapStart(); h.ptr += SIZE_T(at) * step;
    const Resource* in[3] = {&u.colour, &u.depth, &u.motion};
    for (int i = 0; i < 3; ++i) { D3D12_SHADER_RESOURCE_VIEW_DESC s = {}; s.Format = i == 1 ? DXGI_FORMAT_R32_FLOAT : in[i]->resource->GetDesc().Format; s.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; s.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; s.Texture2D.MipLevels = 1; dev->CreateShaderResourceView(in[i]->resource, &s, h); h.ptr += step; }
    dev->CreateUnorderedAccessView(u.output.resource, nullptr, nullptr, h);
    D3D12_GPU_DESCRIPTOR_HANDLE g = g_heap->GetGPUDescriptorHandleForHeapStart(); g.ptr += UINT64(at) * step;
    u.list->SetDescriptorHeaps(1, &g_heap); u.list->SetComputeRootSignature(g_root); u.list->SetPipelineState(g_pipe); u.list->SetComputeRootDescriptorTable(0, g); u.list->SetComputeRoot32BitConstants(1, 8, u.jitter, 0);
    u.list->Dispatch((u.shown[0] + 7) / 8, (u.shown[1] + 7) / 8, 1);
    D3D12_RESOURCE_BARRIER b = {}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; b.UAV.pResource = u.output.resource; u.list->ResourceBarrier(1, &b);   // as between its own passes
    u.list->Dispatch((u.shown[0] + 7) / 8, (u.shown[1] + 7) / 8, 1);
    return 0;
}
