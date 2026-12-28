// The "game" of the tests: Direct3D 12, a moving scene with its own depth and motion, and an upscaler loaded by name, as games do.
//   game.exe [--frames N] [--ahead] [--turns] [--anew N] [--quiet-from N] [--reset N] [--shown W H] [--render W H] [--pixels] [--out FILE] [--no-window]
// Every frame shown is told on the output: "frame <n> call <c> image <k>". --ahead records the next frame before this one goes to the queue
#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { const HRESULT hr_ = (x); if (FAILED(hr_)) { printf("FAILED line %d: %s = %08lx\n", __LINE__, #x, hr_); exit(1); } } while (0)
struct Header { uint64_t type; Header* next; };
struct Resource { ID3D12Resource* resource; uint32_t kind, format, width, height, depth, mips, flags, usage, state; };
struct Create { Header header; uint32_t flags, render[2], shown[2]; void* message; };
struct Upscale {
    Header header; ID3D12GraphicsCommandList* list; Resource colour, depth, motion, exposure, reactive, composition, output; float jitter[2], scale[2]; uint32_t render[2], shown[2];
    bool sharpen; float sharpness, delta, exposed; bool reset; float near_, far_, fov, metres; uint32_t flags;
};
static const char* kScene =
    "cbuffer k:register(b0){float t; float w; float h; float pixels;} struct O{float4 c:SV_Target0; float2 m:SV_Target1; float d:SV_Depth;};"
    "float4 vs(uint i:SV_VertexID):SV_Position{ return float4(i==1?3:-1, i==2?-3:1, 0, 1); }"
    "float n(float2 p){ p=floor(p); return frac(sin(dot(p,float2(12.9898,78.233)))*43758.547); }"
    "O ps(float4 p:SV_Position){ O o; float2 u=p.xy/float2(w,h); float z=40, s=0.0004; float col=0.25+0.3*n(u*float2(160,100)+float2(t*s*160,0));"
    "for(int i=0;i<6;i++){ float zi=22-i*4.0; float si=0.008/zi*4; float2 q=float2(frac(u.x*0.5+t*si*0.5+i*0.37)*2-0.35-i*0.15, u.y-0.18-0.1*i); if(all(abs(q)<0.05+0.012*i)){ z=zi; s=si; col=0.35+0.1*i+0.3*n((q+1)*220); } }"
    "if(u.y>0.86){ z=lerp(6,1.0,(u.y-0.86)/0.14); s=0.008/z*2; col=0.15+0.4*n(float2(u.x+t*s,u.y)*300); }"
    "o.c=float4(col,col*0.8,col*0.6,1); o.d=0.1/z; o.m=float2(s,0)*(pixels>0.5?float2(w,h):float2(1,1)); return o; }";
int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    int frames = 120, anew = 0, quiet = 1 << 30, reset = -1, W = 1280, H = 800, w = 960, h = 600; bool xess = false, ahead = false, turns = false, pixels = false, window = true; const char* out = nullptr;
    for (int i = 1; i < argc; ++i) {
        const auto is = [&](const char* n) { return !strcmp(argv[i], n); };
        if (is("--frames")) frames = atoi(argv[++i]); else if (is("--ahead")) ahead = true; else if (is("--xess")) xess = true; else if (is("--turns")) turns = true; else if (is("--anew")) anew = atoi(argv[++i]); else if (is("--quiet-from")) quiet = atoi(argv[++i]);
        else if (is("--reset")) reset = atoi(argv[++i]); else if (is("--shown")) { W = atoi(argv[++i]); H = atoi(argv[++i]); } else if (is("--render")) { w = atoi(argv[++i]); h = atoi(argv[++i]); } else if (is("--pixels")) pixels = true;
        else if (is("--out")) out = argv[++i]; else if (is("--no-window")) window = false; else { printf("? %s\n", argv[i]); return 2; }
    }
    HMODULE m = LoadLibraryW(L"amd_fidelityfx_loader_dx12.dll"); if (!m) { printf("no upscaler\n"); return 1; }
    const auto create = reinterpret_cast<uint32_t (*)(void**, Header*, const void*)>(GetProcAddress(m, "ffxCreateContext")); const auto destroy = reinterpret_cast<uint32_t (*)(void**, const void*)>(GetProcAddress(m, "ffxDestroyContext"));
    const auto configure = reinterpret_cast<uint32_t (*)(void**, const Header*)>(GetProcAddress(m, "ffxConfigure")); const auto query = reinterpret_cast<uint32_t (*)(void**, Header*)>(GetProcAddress(m, "ffxQuery")); const auto dispatch = reinterpret_cast<uint32_t (*)(void**, const Header*)>(GetProcAddress(m, "ffxDispatch"));
    ID3D12Device* dev; CHECK(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&dev)));
    ID3D12CommandQueue* q; D3D12_COMMAND_QUEUE_DESC qd = {}; CHECK(dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&q)));
    IDXGISwapChain3* sc = nullptr; ID3D12Resource* back[3] = {};
    if (window) {
        WNDCLASSA wc = {}; wc.lpfnWndProc = DefWindowProcA; wc.hInstance = GetModuleHandleA(nullptr); wc.lpszClassName = "everlit_game"; RegisterClassA(&wc);
        HWND win = CreateWindowA("everlit_game", "Everlit test game", WS_POPUP | WS_VISIBLE, 0, 0, W, H, nullptr, nullptr, wc.hInstance, nullptr);
        IDXGIFactory4* f; CHECK(CreateDXGIFactory1(IID_PPV_ARGS(&f))); DXGI_SWAP_CHAIN_DESC1 sd = {}; sd.Width = W; sd.Height = H; sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sd.SampleDesc.Count = 1; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.BufferCount = 3; sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        IDXGISwapChain1* one; CHECK(f->CreateSwapChainForHwnd(q, win, &sd, nullptr, nullptr, &one)); CHECK(one->QueryInterface(IID_PPV_ARGS(&sc))); for (UINT i = 0; i < 3; ++i) CHECK(sc->GetBuffer(i, IID_PPV_ARGS(&back[i])));
    }
    ID3DBlob *vs, *ps, *err = nullptr, *sig; if (FAILED(D3DCompile(kScene, strlen(kScene), 0, 0, 0, "vs", "vs_5_0", 0, 0, &vs, &err)) || FAILED(D3DCompile(kScene, strlen(kScene), 0, 0, 0, "ps", "ps_5_0", 0, 0, &ps, &err))) { printf("shader: %s\n", err ? static_cast<char*>(err->GetBufferPointer()) : "?"); return 1; }
    D3D12_ROOT_PARAMETER rp = {}; rp.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; rp.Constants = {0, 0, 4}; D3D12_ROOT_SIGNATURE_DESC rd = {1, &rp, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE}; ID3D12RootSignature* root; CHECK(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err)); CHECK(dev->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&root)));
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {}; pd.pRootSignature = root; pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()}; pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()}; for (int i = 0; i < 2; ++i) pd.BlendState.RenderTarget[i].RenderTargetWriteMask = 15; pd.SampleMask = ~0u; pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.DepthStencilState.DepthEnable = TRUE; pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL; pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS; pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE; pd.NumRenderTargets = 2; pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM; pd.RTVFormats[1] = DXGI_FORMAT_R16G16_FLOAT; pd.DSVFormat = DXGI_FORMAT_D32_FLOAT; pd.SampleDesc.Count = 1; ID3D12PipelineState* pipe; CHECK(dev->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pipe)));
    const auto image = [&](DXGI_FORMAT f, int iw, int ih, D3D12_RESOURCE_FLAGS fl, D3D12_RESOURCE_STATES st) { D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT; D3D12_RESOURCE_DESC r = {}; r.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; r.Width = iw; r.Height = ih; r.DepthOrArraySize = r.MipLevels = 1; r.Format = f; r.SampleDesc.Count = 1; r.Flags = fl; ID3D12Resource* o; CHECK(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &r, st, nullptr, IID_PPV_ARGS(&o))); return o; };
    D3D12_DESCRIPTOR_HEAP_DESC hd = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 4, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0}; ID3D12DescriptorHeap *rh, *dh; CHECK(dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rh))); hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV; CHECK(dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&dh)));
    const UINT rs = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV), ds = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    constexpr auto kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE; ID3D12Resource *colour = image(DXGI_FORMAT_R8G8B8A8_UNORM, w, h, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, kRead), *output = image(DXGI_FORMAT_R8G8B8A8_UNORM, W, H, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_UNORDERED_ACCESS), *depth[2] = {}, *motion[2] = {};
    const auto both = [&] { for (int k = 0; k < 2; ++k) { if (depth[k]) depth[k]->Release(); if (motion[k]) motion[k]->Release(); depth[k] = image(DXGI_FORMAT_D32_FLOAT, w, h, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, kRead); motion[k] = image(DXGI_FORMAT_R16G16_FLOAT, w, h, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, kRead); } }; both();
    struct XInit { uint32_t shown[2]; int32_t quality; uint32_t flags, creation, visible; void* rest[8]; }; struct XExecute { ID3D12Resource *colour, *motion, *depth, *exposure, *mask, *output; float jitter[2], exposed; uint32_t reset, render[2], bases[12]; void* heap; uint32_t offset; };
    HMODULE xm = xess ? LoadLibraryW(L"libxess.dll") : nullptr; void* xc = nullptr; if (xess && !xm) { printf("no XeSS\n"); return 1; }
    const auto xexecute = reinterpret_cast<int32_t (*)(void*, ID3D12GraphicsCommandList*, const XExecute*)>(xm ? GetProcAddress(xm, "xessD3D12Execute") : nullptr);
    if (xess) {   // inverted depth, vectors as they are told by the scale
        XInit xi = {}; xi.shown[0] = W; xi.shown[1] = H; xi.quality = 102; xi.flags = 1 << 1 | 1 << 8; float jx = 0, jy = 0;
        const int a = reinterpret_cast<int32_t (*)(ID3D12Device*, void**)>(GetProcAddress(xm, "xessD3D12CreateContext"))(dev, &xc), b = reinterpret_cast<int32_t (*)(void*, const XInit*)>(GetProcAddress(xm, "xessD3D12Init"))(xc, &xi);
        const int c = reinterpret_cast<int32_t (*)(void*, float, float)>(GetProcAddress(xm, "xessSetVelocityScale"))(xc, pixels ? 1.f : float(w), pixels ? 1.f : float(h)), e = reinterpret_cast<int32_t (*)(void*, float*, float*)>(GetProcAddress(xm, "xessGetJitterScale"))(xc, &jx, &jy);
        printf("xess create %d init %d scale %d jitter %d %.2f %.2f\n", a, b, c, e, jx, jy);
    }
    void* ctx = nullptr; Create cd = {}; cd.header.type = 0x00010000; cd.flags = 1 << 3 | 1 << 4 | 1 << 5; cd.render[0] = w; cd.render[1] = h; cd.shown[0] = W; cd.shown[1] = H; struct { Header header; ID3D12Device* device; } on = {{2, nullptr}, dev}; cd.header.next = &on.header;
    printf("create %u", create ? create(&ctx, &cd.header, nullptr) : 99); Header any = {0x00010003, nullptr}; printf(" query %u configure %u\n", query(&ctx, &any), configure(&ctx, &any));
    ID3D12CommandAllocator* al[4]; ID3D12GraphicsCommandList* cl[4]; UINT64 done[4] = {}; for (int i = 0; i < 4; ++i) { CHECK(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&al[i]))); CHECK(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, al[i], nullptr, IID_PPV_ARGS(&cl[i]))); CHECK(cl[i]->Close()); }
    ID3D12Fence* fence; CHECK(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))); HANDLE ev = CreateEventA(nullptr, FALSE, FALSE, nullptr); UINT64 sent = 0;
    const auto wait = [&](UINT64 v) { if (fence->GetCompletedValue() < v) { CHECK(fence->SetEventOnCompletion(v, ev)); if (WaitForSingleObject(ev, 10000) != WAIT_OBJECT_0) { printf("FAILED: the GPU does not answer\n"); exit(1); } } };
    ID3D12Resource* keep = nullptr; D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp = {}; { const D3D12_RESOURCE_DESC r = output->GetDesc(); UINT64 size; dev->GetCopyableFootprints(&r, 0, 1, 0, &fp, nullptr, nullptr, &size); D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_READBACK; D3D12_RESOURCE_DESC b = {}; b.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; b.Width = size; b.Height = b.DepthOrArraySize = b.MipLevels = 1; b.SampleDesc.Count = 1; b.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; CHECK(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &b, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&keep))); }
    int calls = 0, call_of[4] = {}; uint32_t bad = 0;
    const auto record = [&](int n) {   // everything of frame n, but not into the queue
        const int i = n % 4, k = turns ? n & 1 : 0; wait(done[i]); CHECK(al[i]->Reset()); CHECK(cl[i]->Reset(al[i], nullptr)); ID3D12GraphicsCommandList* c = cl[i];
        const auto turn = [&](ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) { D3D12_RESOURCE_BARRIER x = {}; x.Transition = {r, 0, a, b}; c->ResourceBarrier(1, &x); };
        D3D12_CPU_DESCRIPTOR_HANDLE rt[2] = {rh->GetCPUDescriptorHandleForHeapStart(), rh->GetCPUDescriptorHandleForHeapStart()}, dt = dh->GetCPUDescriptorHandleForHeapStart(); rt[1].ptr += SIZE_T(1 + k) * rs; dt.ptr += SIZE_T(k) * ds; dev->CreateRenderTargetView(colour, nullptr, rt[0]); dev->CreateRenderTargetView(motion[k], nullptr, rt[1]); dev->CreateDepthStencilView(depth[k], nullptr, dt);
        turn(colour, kRead, D3D12_RESOURCE_STATE_RENDER_TARGET); turn(motion[k], kRead, D3D12_RESOURCE_STATE_RENDER_TARGET); turn(depth[k], kRead, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        c->SetGraphicsRootSignature(root); c->SetPipelineState(pipe); c->OMSetRenderTargets(2, rt, FALSE, &dt); const float zero[4] = {}; c->ClearRenderTargetView(rt[0], zero, 0, nullptr); c->ClearRenderTargetView(rt[1], zero, 0, nullptr); c->ClearDepthStencilView(dt, D3D12_CLEAR_FLAG_DEPTH, 0, 0, 0, nullptr);
        const D3D12_VIEWPORT vp = {0, 0, float(w), float(h), 0, 1}; const D3D12_RECT sr = {0, 0, w, h}; c->RSSetViewports(1, &vp); c->RSSetScissorRects(1, &sr); const float kc[4] = {float(n), float(w), float(h), pixels ? 1.f : 0.f}; c->SetGraphicsRoot32BitConstants(0, 4, kc, 0); c->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST); c->DrawInstanced(3, 1, 0, 0);
        turn(colour, D3D12_RESOURCE_STATE_RENDER_TARGET, kRead); turn(motion[k], D3D12_RESOURCE_STATE_RENDER_TARGET, kRead); turn(depth[k], D3D12_RESOURCE_STATE_DEPTH_WRITE, kRead);
        call_of[i] = 0;
        if (n < quiet) {
            Upscale u = {}; u.header.type = 0x00010001; u.list = c; u.colour = {colour, 2, 10, uint32_t(w), uint32_t(h), 1, 1, 0, 0, 4}; u.depth = u.colour; u.depth.resource = depth[k]; u.depth.format = 28; u.motion = u.colour; u.motion.resource = motion[k]; u.motion.format = 18; u.output = {output, 2, 10, uint32_t(W), uint32_t(H), 1, 1, 0, 0, 2};
            u.jitter[0] = float(n % 8) / 8 - 0.5f; u.jitter[1] = float(n % 3) / 3 - 0.5f; u.scale[0] = pixels ? 1.f : float(w); u.scale[1] = pixels ? 1.f : float(h); u.render[0] = w; u.render[1] = h; u.shown[0] = W; u.shown[1] = H; u.exposed = 1; u.delta = 16; u.reset = n == reset; u.near_ = 0.1f; u.far_ = 1000; u.fov = 1; u.metres = 1;
            XExecute x = {}; x.colour = colour; x.motion = motion[k]; x.depth = depth[k]; x.output = output; memcpy(x.jitter, u.jitter, 8); x.exposed = 1; x.reset = u.reset; x.render[0] = w; x.render[1] = h;
            const uint32_t r = xess ? uint32_t(xexecute(xc, c, &x)) : dispatch(&ctx, &u.header); if (r) { bad = r; } else call_of[i] = ++calls;
        }
    };
    const auto send = [&](int n) {
        const int i = n % 4; ID3D12GraphicsCommandList* c = cl[i]; const auto turn = [&](ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) { D3D12_RESOURCE_BARRIER x = {}; x.Transition = {r, 0, a, b}; c->ResourceBarrier(1, &x); };
        const bool last = n == frames - 1; ID3D12Resource* const b = sc ? back[sc->GetCurrentBackBufferIndex()] : nullptr;
        turn(output, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE); if (b) { turn(b, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_DEST); c->CopyResource(b, output); turn(b, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PRESENT); }
        if (last) { D3D12_TEXTURE_COPY_LOCATION to = {keep, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {}}, from = {output, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}}; to.PlacedFootprint = fp; c->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr); }
        turn(output, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS); CHECK(c->Close()); ID3D12CommandList* l = c; q->ExecuteCommandLists(1, &l);
        if (sc) CHECK(sc->Present(0, 0));
        CHECK(q->Signal(fence, ++sent)); done[i] = sent; printf("frame %d call %d image %d\n", n, call_of[i], turns ? n & 1 : 0);
    };
    LARGE_INTEGER f0, t0, t1; QueryPerformanceFrequency(&f0); QueryPerformanceCounter(&t0);
    for (int n = 0; n < frames; ++n) {
        MSG msg; while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageA(&msg);
        const bool made = anew && n && n % anew == 0; if (made) { wait(sent); both(); }   // the GPU is through with them: destroyed, and others made
        if (!ahead || n == 0 || made) record(n);
        if (ahead && n + 1 < frames && !(anew && (n + 1) % anew == 0)) record(n + 1);
        send(n); if (sc) Sleep(6);
    }
    wait(sent); QueryPerformanceCounter(&t1); printf("ms per frame %.3f\n", 1000.0 * double(t1.QuadPart - t0.QuadPart) / double(f0.QuadPart) / frames);
    if (out) { void* p; CHECK(keep->Map(0, nullptr, &p)); FILE* f = fopen(out, "wb"); for (int y = 0; y < H; ++y) fwrite(static_cast<char*>(p) + size_t(y) * fp.Footprint.RowPitch, 4, size_t(W), f); fclose(f); }
    printf("destroy %u bad %u calls %d\ndone\n", destroy(&ctx, nullptr), bad, calls); return 0;
}
