#include "probe.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <thread>
#include <tuple>
#include <unistd.h>
#include <unordered_map>
#include "probe_score.hpp"
#include "profile.hpp"
#include "../gamefile/share.h"
#include "amdnr_probe0_spv.h"
#include "amdnr_probe1_spv.h"
#include "amdnr_probe2_spv.h"

namespace amdnr {
namespace {
using Clock = std::chrono::steady_clock;
void* key(const void* h) { return *reinterpret_cast<void* const*>(h); }
constexpr int kGrid = 208;          // cells across the screen
constexpr size_t kMost = 96;        // of each kind. Black Flag has more than 32 at once, and made 700 in ten minutes
constexpr size_t kMostNamed = 512;  // with the game's file at work, which may name any of them
constexpr uint64_t kIdle = 60;      // frames without a use after which the others are read first
constexpr uint32_t kShots = 8;

#define PROBE_FUNCTIONS(X) X(CreateImage) X(DestroyImage) X(BindImageMemory) X(BindImageMemory2) X(BindImageMemory2KHR) X(FreeMemory) X(AllocateMemory) \
    X(GetDeviceImageMemoryRequirements) X(GetDeviceImageMemoryRequirementsKHR) X(CreateImageView) X(DestroyImageView) X(CreateRenderPass) X(CreateRenderPass2) \
    X(CreateRenderPass2KHR) X(DestroyRenderPass) X(CreateFramebuffer) X(DestroyFramebuffer) X(BeginCommandBuffer) X(CmdExecuteCommands) X(CmdPipelineBarrier) \
    X(CmdPipelineBarrier2) X(CmdPipelineBarrier2KHR) X(CmdWaitEvents) X(CmdWaitEvents2) X(CmdWaitEvents2KHR) X(CmdBeginRenderPass) X(CmdBeginRenderPass2) \
    X(CmdBeginRenderPass2KHR) X(CmdBeginRendering) X(CmdBeginRenderingKHR) X(CreateShaderModule)
#define OWN_FUNCTIONS(X) X(GetImageMemoryRequirements) X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) X(BindBufferMemory) X(MapMemory) \
    X(InvalidateMappedMemoryRanges) X(CreateSampler) X(DestroySampler) X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) X(CreatePipelineLayout) \
    X(DestroyPipelineLayout) X(CreateDescriptorPool) X(DestroyDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets) \
    X(DestroyShaderModule) X(CreateComputePipelines) X(DestroyPipeline) X(CmdBindPipeline) X(CmdBindDescriptorSets) X(CmdPushConstants) X(CmdDispatch) \
    X(CmdBlitImage) X(CmdCopyImageToBuffer) X(WaitForFences)

enum Kind { kDepth, kMotion, kNone };
Kind kind_of(VkFormat f) {
    switch (f) {
        case VK_FORMAT_D32_SFLOAT: case VK_FORMAT_D32_SFLOAT_S8_UINT: case VK_FORMAT_D24_UNORM_S8_UINT: case VK_FORMAT_D16_UNORM:
        case VK_FORMAT_R32_SFLOAT: case VK_FORMAT_R16_SFLOAT: case VK_FORMAT_R16_UNORM: return kDepth;
        case VK_FORMAT_R16G16_SFLOAT: case VK_FORMAT_R16G16_SNORM: case VK_FORMAT_R16G16_UNORM: case VK_FORMAT_R32G32_SFLOAT: case VK_FORMAT_R8G8_SNORM: return kMotion;
        default: return kNone;
    }
}
const char* name_of(VkFormat f) {
    switch (f) {
        case VK_FORMAT_D32_SFLOAT: return "D32F"; case VK_FORMAT_D32_SFLOAT_S8_UINT: return "D32FS8"; case VK_FORMAT_D24_UNORM_S8_UINT: return "D24S8"; case VK_FORMAT_D16_UNORM: return "D16";
        case VK_FORMAT_R32_SFLOAT: return "R32F"; case VK_FORMAT_R16_SFLOAT: return "R16F"; case VK_FORMAT_R16_UNORM: return "R16"; case VK_FORMAT_R16G16_SFLOAT: return "RG16F";
        case VK_FORMAT_R16G16_SNORM: return "RG16S"; case VK_FORMAT_R16G16_UNORM: return "RG16"; case VK_FORMAT_R32G32_SFLOAT: return "RG32F"; case VK_FORMAT_R8G8_SNORM: return "RG8S"; default: return "?";
    }
}
bool typed(VkFormat f) { return f == VK_FORMAT_D32_SFLOAT || f == VK_FORMAT_D32_SFLOAT_S8_UINT || f == VK_FORMAT_D24_UNORM_S8_UINT || f == VK_FORMAT_D16_UNORM; }
bool with_stencil(VkFormat f) { return f == VK_FORMAT_D32_SFLOAT_S8_UINT || f == VK_FORMAT_D24_UNORM_S8_UINT; }

// Handles worth a lock, asked about on every barrier of the game: one bit each, wrong only towards "maybe"
struct Maybe {
    std::array<std::atomic<uint64_t>, 64> w{};
    static uint32_t bit(uint64_t h) { return uint32_t((h * 0x9E3779B97F4A7C15ull) >> 52); }
    bool has(uint64_t h) const { const uint32_t b = bit(h); return w[b >> 6].load(std::memory_order_acquire) >> (b & 63) & 1; }
    void add(uint64_t h) { const uint32_t b = bit(h); w[b >> 6].fetch_or(1ull << (b & 63)); }
    template <class M> void only(const M& m) { std::array<uint64_t, 64> n{}; for (const auto& [h, v] : m) { const uint32_t b = bit(uint64_t(h)); n[b >> 6] |= 1ull << (b & 63); } for (int i = 0; i < 64; ++i) w[size_t(i)].store(n[size_t(i)]); }
};

struct Candidate {
    VkImage image; uint32_t id; Kind kind; VkFormat format; uint32_t w, h; VkDeviceMemory memory = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED, stencil = VK_IMAGE_LAYOUT_UNDEFINED;   // UNDEFINED: not known
    VkQueue queue = VK_NULL_HANDLE; uint32_t owner = VK_QUEUE_FAMILY_IGNORED; bool cleared = false;   // the last pass to use it began with a clear
    uint64_t touched = 0, read = 0, made = 0, call = 0; uint32_t scored = 0, above = 0, failed = 0, flat = 0, reads = 0; bool locked = false; float mean = 0, covered = 0, plane = 0, lean = 0, mid = 0, distance = 0, low = 0, high = 1; int unit = 0, flip = 0;
    float agrees = 0, we_do = 0, parallax = 0; uint32_t told = 0, moved = 0;   // step 1.2's tests: means, and of how many
    VkImageUsageFlags usage = 0; int near_end = 0;   // near_end: Tally's
    Clock::time_point read_at{}; float last = 0;   // of the one in use: the last check, its score
};
struct Use { VkImage image; VkImageLayout layout, stencil; uint32_t owner; bool cleared; uint64_t call = 0; };   // UNDEFINED: says nothing about it. call: no image, but the upscaler's work of that number (share.h)
// The file in the game's folder (src/gamefile): what the game itself told its upscaler
std::atomic<const EverlitFileBlock*> g_file{nullptr};
constexpr double kSilent = 10;   // seconds of play without a word from it, then the probe works as if it were not there
constexpr float kFar = 11.3f;   // metres: where Distance begins, as 3.5 doublings from what stands closest, about a metre away
struct Named {
    uint64_t call = 0, at = 0; EverlitFileFrame said{}; VkImage image[2] = {}; const char* why = "";   // call: the upscaler's last that went to a queue, in frame `at`. image: this frame's, null: cannot be used
    bool active = false; float weight[2] = {}; double silent = 0; uint64_t used = 0, without = 0, seen = 0; std::string told;
    void scale(const Candidate& c, float& x, float& y) const {   // to parts of the frame, as FSR reads them
        (void)c; const uint32_t* const of = said.flags & kFileShownMotion ? said.shown : said.render; x = said.scale[0] / float(std::max(of[0], 1u)); y = said.scale[1] / float(std::max(of[1], 1u)); }
    int near_end() const { return said.flags & kFileInverted ? 0 : 1; }
    float far_from() const { const float n = said.near_ * (said.metres > 1e-5f && said.metres < 1e5f ? said.metres : 1.0f); return n > 1e-6f && n < 1e4f ? std::clamp(std::log2(kFar / n), 1.0f, 24.0f) : 9.0f; }
};
bool named();
struct Pass { struct A { VkImageLayout layout, stencil; bool clear; }; std::vector<A> all; };
const Need& need() {   // EVERLIT_GAME_DATA_LEARN=checks,seconds,cuts[,every]: for the tests
    static const Need n = [] { Need x; if (const char* e = own_env("GAME_DATA_LEARN")) { x.every = 0; std::sscanf(e, "%u,%lf,%u,%lf", &x.checks, &x.seconds, &x.cuts, &x.every); } return x; }(); return n;
}
constexpr const char* kProbe = "5";   // the tests an image was judged by; with the verdict in the game's file
constexpr uint32_t kPairAfter = 10;   // good checks for the other image of a pair the game uses in turn
constexpr int kTooMany = 2;   // hard failures an hour; two sessions running above it and the game is left alone
struct Taken { VkFence fence = VK_NULL_HANDLE; VkImage image[4] = {}; };   // read by the network's work of that frame
constexpr size_t kPanels = 16;   // frames of Show under way, no more than a swapchain has images
constexpr int kBurst = 4;   // frames in a row of a set for the bench
struct Shot {
    enum { kFree, kRecorded, kSent, kScoring } at = kFree;
    VkFence fence = VK_NULL_HANDLE; VkBuffer buffer = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; Cell* cells = nullptr; VkDescriptorSet set[2] = {};
    VkImage used[2] = {}; uint32_t ids[2] = {}; bool ours = false, last = false; float net_w = 0, net_h = 0;
    VkBuffer dump = VK_NULL_HANDLE; VkDeviceMemory dump_memory = VK_NULL_HANDLE; char* dumped = nullptr; VkDeviceSize sizes[3] = {}; uint32_t dw[2] = {}, dh[2] = {}; VkFormat dump_format = VK_FORMAT_UNDEFINED; int set_no = 0, part = 0; uint64_t shown = 0;
};

// A clip for the bench, EVERLIT_GAME_DATA_CLIP=<folder>: on a key, 90 frames in a row of the picture as the game left it, its depth and its motion, at no more than half
// the screen's size. A thread of its own writes them, and packs them once all are there (tests/clip_test.cpp reads them)
constexpr int kClip = 90; constexpr size_t kRing = 20;
struct ClipFrame {
    enum { kFree, kRecorded, kSent, kWriting } at = kFree; VkFence fence = VK_NULL_HANDLE; VkBuffer buffer = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; char* map = nullptr; VkDescriptorSet set = VK_NULL_HANDLE;
    VkImage used[2] = {}; float ms = 0; bool have[2] = {};
};
struct Clip {
    std::string to; std::array<ClipFrame, kRing> ring; ClipFrame* open = nullptr; std::deque<ClipFrame*> work; std::condition_variable wake; std::thread writer; bool quit = false;
    int left = 0, taken = 0, written = 0, made = 0; bool busy = false, asked = false; Clock::time_point last{}; std::string why;   // busy: until all of it is on the disk
    uint32_t w = 0, h = 0, dw[2] = {}, dh[2] = {}; VkDeviceSize at[3] = {}, size = 0; VkFormat format = VK_FORMAT_UNDEFINED; int space = 0;
    VkImage image = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; VkDescriptorPool pool = VK_NULL_HANDLE; bool fresh = false;
    std::filesystem::path folder; std::string text; std::vector<float> ms; std::vector<char> have;
};
uint16_t half_of(float f) { uint32_t x; std::memcpy(&x, &f, 4); const uint32_t s = x >> 16 & 0x8000; const int e = int(x >> 23 & 255) - 112; if (e >= 31) return uint16_t(s | (e == 143 && (x & 0x7fffff) ? 0x7e00 : 0x7c00)); if (e <= 0) { if (e < -10) return uint16_t(s); const uint32_t m = (x & 0x7fffff) | 0x800000; return uint16_t(s | ((m >> (14 - e)) + (m >> (13 - e) & 1))); } return uint16_t((s | uint32_t(e) << 10 | (x >> 13 & 1023)) + (x >> 12 & 1)); }
float float_of(uint16_t h) { const int e = h >> 10 & 31; const float m = float(h & 1023) / 1024, v = e == 0 ? std::ldexp(m, -14) : e == 31 ? 65504.f : std::ldexp(1 + m, e - 15); return h & 0x8000 ? -v : v; }
bool pack(const std::filesystem::path& p) {   // to p.zst, in pieces; the library is asked for only now, for the game may run where there is none
    void* const z = dlopen("libzstd.so.1", RTLD_NOW | RTLD_LOCAL); if (!z) return false;
    const auto bound = reinterpret_cast<size_t (*)(size_t)>(dlsym(z, "ZSTD_compressBound")); const auto comp = reinterpret_cast<size_t (*)(void*, size_t, const void*, size_t, int)>(dlsym(z, "ZSTD_compress")); const auto bad = reinterpret_cast<unsigned (*)(size_t)>(dlsym(z, "ZSTD_isError"));
    bool ok = bound && comp && bad;
    if (ok) {
        std::ifstream in(p, std::ios::binary); std::ofstream out(p.string() + ".zst", std::ios::binary); std::vector<char> a(16 << 20), b(bound(a.size()));
        while (ok && in) { in.read(a.data(), std::streamsize(a.size())); const auto n = size_t(in.gcount()); if (!n) break; const size_t m = comp(b.data(), b.size(), a.data(), n, 1); ok = !bad(m) && out.write(b.data(), std::streamsize(m)); }
        out.close(); ok &= bool(out);
    }
    dlclose(z); std::error_code e; if (ok) std::filesystem::remove(p, e); else std::filesystem::remove(p.string() + ".zst", e);
    return ok;
}
}  // namespace

struct Probe::State {
    VkDevice device; VkPhysicalDevice physical; PFN_vkGetPhysicalDeviceFormatProperties format_properties; VkPhysicalDeviceMemoryProperties memory{};
#define X(f) PFN_vk##f f = nullptr;
    PROBE_FUNCTIONS(X) OWN_FUNCTIONS(X)
#undef X
    void (*lock)(void*) = nullptr; void (*unlock)(void*) = nullptr; void* user = nullptr;
    std::mutex m;   // after the queue lock
    std::unordered_map<VkImage, Candidate> all; Maybe images; uint32_t next_id = 1;   // 0: none
    std::shared_mutex objects; std::unordered_map<VkImageView, VkImage> views; Maybe view_bits;
    std::unordered_map<VkRenderPass, Pass> passes; std::unordered_map<VkFramebuffer, std::vector<VkImageView>> framebuffers;
    struct Shard { std::mutex m; std::unordered_map<VkCommandBuffer, std::vector<Use>> cmds; }; std::array<Shard, 16> shards;
    Shard& shard(VkCommandBuffer c) { return shards[(reinterpret_cast<uintptr_t>(c) >> 6) * 0x9E3779B1u >> 7 & 15]; }

    std::array<Shot, kShots> shots; Shot* open = nullptr;
    VkImage small = VK_NULL_HANDLE; VkDeviceMemory small_memory = VK_NULL_HANDLE; VkImageView small_view = VK_NULL_HANDLE; bool small_new = true;
    VkImage pics[2] = {}; VkDeviceMemory pics_memory[2] = {}; VkImageView pics_view[2] = {}; uint64_t pics_at[2] = {}; bool pics_new = false, arm = false; VkFormat pics_format = VK_FORMAT_UNDEFINED;   // the picture at half size, this frame's and the last's
    VkBuffer none = VK_NULL_HANDLE; VkDeviceMemory none_memory = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE; VkDescriptorSetLayout set_layout = VK_NULL_HANDLE; VkPipelineLayout layout = VK_NULL_HANDLE; VkPipeline pipe[3] = {}; VkDescriptorPool pool = VK_NULL_HANDLE;
    bool broken = false; int gw = 0, gh = 0; VkExtent2D screen{};
    uint64_t frame = 0; uint32_t lost[2] = {}, gone[2] = {}, locks[2] = {}; double lost_at[2] = {-1, -1};   // when the image in use was destroyed
    std::string log_to, dump_to; double survey = -1; std::ofstream log;   // survey: from this second on whatever is read is dumped, found or not
    int dumps = 0, burst = 0; Clock::time_point dump_at{}, start = Clock::now(), line_at = start, frame_at{};
    std::vector<float> times; double cpu = 0, gpu = 0; int gpus = 0; bool wanted[2] = {};   // of the last second; wanted: Edge guard and Game motion are on
    std::thread worker; std::condition_variable wake; std::deque<Shot*> work; bool quit = false;

    Clip clip; bool clip_begin(VkFormat format, int space); void clip_free(); void clip_run();
    VkImage panel = VK_NULL_HANDLE; VkDeviceMemory panel_memory = VK_NULL_HANDLE; VkImageView panel_view = VK_NULL_HANDLE; VkExtent2D panel_size{}; std::array<VkDescriptorSet, kPanels> panel_set{}; std::array<VkFence, kPanels> panel_used{}; size_t panel_at = 0;   // Show
    std::vector<Taken> taken; Taken lent{}; bool lending = false;
    Named file; bool ask = false;   // ask: EVERLIT_GAME_DATA=1, the probe itself
    bool by_file() const { return file.active && !marks(); }   // then the probe rests
    static bool marks() { static const bool y = own_env("GAME_FILE_MARK") != nullptr; return y; }   // both at work, and the log says where they differ
    void name(VkQueue q, uint32_t family) {   // once a frame of ours: what the file said of it. With `m`
        const EverlitFileBlock* const b = g_file.load(std::memory_order_acquire); Named& f = file; f.image[0] = f.image[1] = VK_NULL_HANDLE; if (!b) return;
        if (!f.call || f.at != frame) { f.why = "the upscaler did not run in this frame"; ++f.without; return; }
        const EverlitFileFrame& r = b->ring[f.call % kFileRing]; if (r.seq != f.call) { f.why = "its record was written over"; ++f.without; return; }
        f.said = r; std::atomic_thread_fence(std::memory_order_acquire); if (r.seq != f.call) { f.why = "its record was written over"; ++f.without; return; }
        ++f.seen; f.why = "";
        for (int k = 0; k < 2; ++k) {
            if (!(k ? f.said.motion : f.said.depth)) continue;   // XeSS may do without depth
            const auto i = all.find(reinterpret_cast<VkImage>(k ? f.said.motion : f.said.depth));
            if (i == all.end()) { f.why = k ? "its motion image is of a kind that is not followed" : "its depth image is of a kind that is not followed"; continue; }
            Candidate& c = i->second; const uint32_t* const of = k && f.said.flags & kFileShownMotion ? f.said.shown : f.said.render;
            if (c.kind != k) f.why = k ? "its motion image has another kind of format" : "its depth image has another kind of format";
            else if (c.call >= f.call) f.why = "an image made since";   // the old one's handle, used again
            else if (c.w != of[0] || c.h != of[1]) f.why = "only a part of its image is drawn";
            else if (!ready(c, q, family)) f.why = c.layout ? c.queue != q ? "its image is used on another queue" : "its image cannot be read here" : "its image's layout is not known yet";
            else f.image[k] = c.image;
        }
        if (f.image[0] || f.image[1]) { ++f.used; f.silent = 0; if (!f.active) { f.active = true; for (int k = 0; k < 2; ++k) f.weight[k] = ask && !marks() ? health[k].weight : 0; if (log.is_open()) log << "file: in use t=" << int(seconds()) << std::endl; } } else ++f.without;
        if (log.is_open() && *f.why && f.told != f.why) { f.told = f.why; log << "file: not this frame, " << f.why << " (call " << f.call << ", " << f.said.render[0] << "x" << f.said.render[1] << ")" << std::endl; }
        if (f.said.flags & kFileReset && f.image[0]) cut = frame;
        static const bool trace = own_env("GAME_FILE_TRACE") != nullptr;   // for the tests: which record every frame was given
        if (trace && log.is_open()) { const auto id = [&](int k) { const auto i = all.find(f.image[k]); return f.image[k] && i != all.end() ? i->second.id : 0u; }; log << "trace shown=" << frame << " call=" << f.call << " depth=#" << id(0) << " motion=#" << id(1) << " cut=" << (cut == frame) << " latest=" << b->latest << std::endl; }
    }
    Health health[2]; Clock::time_point stepped{}; std::string note_; bool was_tired = false, tired = false;   // how far each kind is let in; too many failures in the session before, and in this one
    double played = 0, used[2] = {};   // seconds with the network at work, and of them with this kind in use
    std::string known[2]; uint64_t cut = 0, shown_at = 0; std::vector<float> scene; uint64_t scene_at = 0;   // cut: the frame the last one was seen in; shown_at: the last with the network's work
    // What is known of this game's images, by kind: "" nothing yet, it is learning; "none"; or the signature of the one, and how it is to be read. In the game's file
    Learner learner[2]; uint32_t favour = 0, pushed[2] = {};   // pushed: out of the full list
    Clock::time_point learned_at[2]{}; uint32_t cuts = 0; double cut_at = -10; std::string about; uint64_t decided[2] = {}; bool again[2] = {}; double without[2] = {}; std::string before[2];   // decided: the frame, 0: known from the start. again: learned anew once. without: seconds of play with no such image. before: what was known until then
    bool alike(const Candidate& a, const Candidate& b) const { return a.kind == b.kind && a.format == b.format && a.w == b.w && a.h == b.h && a.usage == b.usage; }
    std::string describe(const Candidate& c) const {   // format, size as a share of the screen, how it is used, its place among its like
        int n = 1; for (const auto& [i, x] : all) n += alike(x, c) && x.id < c.id;
        char b[64]; std::snprintf(b, sizeof b, "%s %.3f u%x n%d", name_of(c.format), screen.width ? double(c.w) / screen.width : 0.0, c.usage, n); return b;
    }
    bool found(int k) const { return !known[k].empty() && known[k] != "none" && known[k] != "unreliable"; }
    bool was(const Candidate& c) const { if (!found(c.kind)) return false; const std::string d = describe(c) + " "; return known[c.kind].compare(0, d.size(), d) == 0; }
    double seconds() const { return std::chrono::duration<double>(Clock::now() - start).count(); }
    void unlearn(int k, const char* why) { if (log.is_open()) log << "learning " << (k ? "motion" : "depth") << " anew t=" << int(seconds()) << ": " << why << std::endl; known[k].clear(); before[k].clear(); learner[k] = {}; decided[k] = 0; without[k] = 0; lost_at[k] = -1; health[k] = {}; for (auto& [i, c] : all) if (c.kind == k) c.locked = false; }
    void decide(int k) {
        const Need& n = need(); if (!known[k].empty()) return;
        const auto* b = learner[k].early(n, cuts, !k, found(1) ? known[1] : ""); const bool soon = b && !learner[k].enough(n, cuts); if (!soon) { if (!learner[k].enough(n, cuts)) return; b = learner[k].best(n); if (!b && learner[k].open(n)) return; } char t[200];
        if (b) std::snprintf(t, sizeof t, k ? "%s way%d" : "%s near%d", b->first.c_str(), k ? b->second.way() : b->second.near_end());
        known[k] = b ? t : "none"; decided[k] = frame;
        const std::time_t now = std::time(nullptr); std::tm tm{}; localtime_r(&now, &tm); char day[16]; std::strftime(day, sizeof day, "%Y-%m-%d", &tm);
        if (b) std::snprintf(t, sizeof t, "%s score %.2f in %.0f%% of %u", k ? "motion" : "depth", b->second.mean, 100 * b->second.share(), b->second.told); else std::snprintf(t, sizeof t, "%s none in %u", k ? "motion" : "depth", learner[k].told);
        const std::string stamp = std::string(day) + ", probe " + kProbe; if (about.compare(0, stamp.size(), stamp)) about = stamp; about += std::string(", ") + t;
        if (log.is_open()) { log << "verdict t=" << int(seconds()) << (soon ? " early " : " ") << known[k] << " | " << about << "\n"; for (const auto& [name, x] : learner[k].all) log << "  " << name << " told=" << x.told << " share=" << x.share() << " mean=" << x.mean << "\n"; log.flush(); }
        learner[k] = {}; before[k].clear();
    }
    void adopt(double dt = 0) {   // the known image, as soon as the game has made it; with `m`. dt: once a frame, what it took
        for (int k = 0; k < 2; ++k) {
            if (known[k].empty() && !before[k].empty()) for (const auto& [i, x] : all) if (x.kind == k && before[k].compare(0, describe(x).size() + 1, describe(x) + " ") == 0) {   // it was only late, behind a title screen: no need to learn it again
                if (log.is_open()) log << "found after all " << (k ? "motion" : "depth") << " t=" << int(seconds()) << std::endl;
                known[k] = before[k]; before[k].clear(); learner[k] = {}; decided[k] = 0; again[k] = false; without[k] = 0; break; }
            if (!found(k)) continue;
            Candidate* c = nullptr; bool held_ = false, like = false; for (const auto& [i, x] : all) held_ |= x.kind == k && x.locked;
            if (held_) { without[k] = 0; continue; }
            for (auto& [i, x] : all) if (x.kind == k) { like |= shape(x); if (!c && was(x)) c = &x; }
            if (lost_at[k] >= 0 && (!c || !ready(*c, c->queue, c->owner)) && seconds() - lost_at[k] > 5) { lost_at[k] = -1; health[k].resting = false; health[k].fail(); failed(k, "destroyed and not made anew"); if (!found(k)) continue; }
            if (!c) {   // another setting of the game may have changed it: learned once more, not again and again
                if (like) without[k] += std::min(dt, 0.1);
                if (without[k] > std::min(30.0, need().seconds) && !again[k]) { again[k] = true; const std::string was_ = known[k]; unlearn(k, "no such image"); before[k] = was_; }
                continue;
            }
            const int n = std::atoi(known[k].c_str() + known[k].find_last_not_of("0123456789") + 1); if (k) { c->unit = std::clamp(n / 4, 0, 2); c->flip = n & 3; } else c->near_end = std::clamp(n, 0, 2);
            c->locked = true; c->failed = 0; c->read_at = {}; lost_at[k] = -1;
            ++locks[k]; if (!health[k].resting) health[k].begin(!decided[k]);   // known from the start: from the first frame. Made anew: when it has proved itself
        }
    }
    void look(const std::vector<Cell>& cells);
    Candidate* current(Kind k, VkQueue q, uint32_t family) {   // the locked one, or, where a game keeps two or three in turn, the one of this frame
        Candidate* c = nullptr; for (auto& [i, x] : all) if (x.kind == k && x.locked) c = &x;
        if (!c) return nullptr;
        if (c->touched == frame) return ready(*c, q, family) ? c : nullptr;
        for (auto& [i, x] : all) if (x.kind == k && x.touched == frame && x.format == c->format && x.w == c->w && x.h == c->h && x.above >= kPairAfter && !x.failed && ready(x, q, family)) return &x;
        return nullptr;
    }
    uint32_t type(uint32_t bits, VkMemoryPropertyFlags want) const { for (uint32_t i = 0; i < memory.memoryTypeCount; ++i) if ((bits >> i & 1) && (memory.memoryTypes[i].propertyFlags & want) == want) return i; return UINT32_MAX; }
    bool buffer(VkDeviceSize size, VkBufferUsageFlags usage, VkBuffer& b, VkDeviceMemory& mem, void** map) {
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = size; bi.usage = usage;
        if (CreateBuffer(device, &bi, nullptr, &b)) { b = VK_NULL_HANDLE; return false; }
        VkMemoryRequirements q; GetBufferMemoryRequirements(device, b, &q);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = q.size;
        const VkMemoryPropertyFlags seen = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        ai.memoryTypeIndex = map ? type(q.memoryTypeBits, seen | VK_MEMORY_PROPERTY_HOST_CACHED_BIT) : type(q.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (map && ai.memoryTypeIndex == UINT32_MAX) ai.memoryTypeIndex = type(q.memoryTypeBits, seen);
        if (ai.memoryTypeIndex == UINT32_MAX || AllocateMemory(device, &ai, nullptr, &mem)) { mem = VK_NULL_HANDLE; return false; }
        return !BindBufferMemory(device, b, mem, 0) && (!map || !MapMemory(device, mem, 0, VK_WHOLE_SIZE, 0, map));
    }
    bool shape(const Candidate& c) const {   // the screen's
        if (!screen.width) return false;
        const float a = float(c.w) / float(c.h), b = float(screen.width) / float(screen.height), part = float(c.w) / float(screen.width);
        return std::fabs(a / b - 1) <= 0.02f && part >= 0.25f && part <= 1.001f;
    }
    // A create info that could be depth or motion: the same answer when the game only asks how big the image would be
    bool fits(const VkImageCreateInfo& c) const {
        if (c.imageType != VK_IMAGE_TYPE_2D || kind_of(c.format) == kNone || c.samples != VK_SAMPLE_COUNT_1_BIT || c.arrayLayers != 1 || c.tiling != VK_IMAGE_TILING_OPTIMAL) return false;
        if (c.extent.width < 480 || c.extent.height < 270 || c.extent.width < c.extent.height) return false;
        if (c.flags & (VK_IMAGE_CREATE_SPARSE_BINDING_BIT | VK_IMAGE_CREATE_SPARSE_RESIDENCY_BIT | VK_IMAGE_CREATE_SPARSE_ALIASED_BIT | VK_IMAGE_CREATE_PROTECTED_BIT)) return false;
        const VkImageUsageFlags drawn = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (!(c.usage & drawn) || (c.usage & VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT)) return false;
        for (auto* p = static_cast<const VkBaseInStructure*>(c.pNext); p; p = p->pNext) if (p->sType == VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO && reinterpret_cast<const VkExternalMemoryImageCreateInfo*>(p)->handleTypes) return false;
        VkFormatProperties f; format_properties(physical, c.format, &f);
        return f.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    }
    void wait_for(VkImage image, VkDeviceMemory mem) {   // our own reading of it, before the game takes it away; with the queue lock and `m`
        for (Shot& s : shots) if (s.at == Shot::kSent) for (const VkImage u : s.used) {
            if (!u) continue;
            const auto c = all.find(u);
            if (u == image || (mem && c != all.end() && c->second.memory == mem)) { WaitForFences(device, 1, &s.fence, VK_TRUE, 1000000000ull); break; }
        }
        for (const Taken& t : taken) for (const VkImage u : t.image) if (u) if (const auto c = all.find(u); u == image || (mem && c != all.end() && c->second.memory == mem)) { WaitForFences(device, 1, &t.fence, VK_TRUE, 1000000000ull); break; }
    }
    void failed(int k, const char* why) {   // hard: the one change the player may see, so it is counted
        ++lost[k]; if (log.is_open()) log << "failure t=" << int(seconds()) << (k ? " motion: " : " depth: ") << why << ", " << health[k].passes << " good of " << health[k].checks << std::endl;
        if (!found(k)) return;
        if (!decided[k] && !again[k] && health[k].passes * 2 < health[k].checks) { again[k] = true; unlearn(k, "wrong from the start"); return; }
        if (tired || std::max(health[0].failures, health[1].failures) <= uint32_t(kTooMany * std::max(1.0, seconds() / 3600))) return;
        tired = true; if (!was_tired) { note_ = "often lost"; return; }   // once more the next time and this game is left alone
        for (int i = 0; i < 2; ++i) { known[i] = "unreliable"; learner[i] = {}; } for (auto& [im, c] : all) c.locked = false;
        if (log.is_open()) log << "unreliable: more than " << kTooMany << " failures an hour in two sessions running. Search again in the menu clears it" << std::endl;
    }
    void let_go(Candidate& c) {   // the game destroyed it. Most make it anew at once, and that is no failure
        if (!c.locked) return;
        const int k = c.kind; ++gone[k]; c.locked = false; health[k].resting = true; health[k].weight = 0; health[k].fading = health[k].waiting = false; health[k].good = 0; lost_at[k] = seconds();
        if (log.is_open()) log << "gone t=" << int(seconds()) << (k ? " motion #" : " depth #") << c.id << std::endl;
    }
    void upscaling(VkCommandBuffer cmd, const EverlitFileBlock* b) {   // is this thread inside a call of the upscaler? Then this is the command buffer that call goes to
        unsigned long teb = 0; if (syscall(SYS_arch_prctl, 0x1004 /*ARCH_GET_GS: Wine keeps its TEB there*/, &teb) || !teb) return;
        for (const EverlitFileOpen& o : b->open) if (o.thread == teb) {
            const uint64_t n = o.seq; Shard& s = shard(cmd); std::lock_guard g(s.m); auto& v = s.cmds[cmd];
            for (auto i = v.rbegin(); i != v.rend(); ++i) if (i->call) { if (i->call == n) return; break; }
            v.push_back({VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_UNDEFINED, VK_QUEUE_FAMILY_IGNORED, false, n}); return;
        }
    }
    void note(VkCommandBuffer cmd, const Use& u) { Shard& s = shard(cmd); std::lock_guard g(s.m); s.cmds[cmd].push_back(u); }
    template <class B> void barriers(VkCommandBuffer cmd, uint32_t n, const B* b) {
        if (const EverlitFileBlock* const f = g_file.load(std::memory_order_acquire); f && f->opened > 0) upscaling(cmd, f);
        for (uint32_t i = 0; i < n; ++i) {
            if (!images.has(uint64_t(b[i].image))) continue;
            const auto& r = b[i].subresourceRange;
            if (r.baseMipLevel || r.baseArrayLayer || b[i].newLayout == VK_IMAGE_LAYOUT_UNDEFINED) continue;
            const bool main = r.aspectMask & (VK_IMAGE_ASPECT_COLOR_BIT | VK_IMAGE_ASPECT_DEPTH_BIT), st = r.aspectMask & VK_IMAGE_ASPECT_STENCIL_BIT;
            const bool moves = b[i].srcQueueFamilyIndex != b[i].dstQueueFamilyIndex;
            note(cmd, {b[i].image, main ? b[i].newLayout : VK_IMAGE_LAYOUT_UNDEFINED, st ? b[i].newLayout : VK_IMAGE_LAYOUT_UNDEFINED, moves ? b[i].dstQueueFamilyIndex : VK_QUEUE_FAMILY_IGNORED, false});
        }
    }
    void attachment(VkCommandBuffer cmd, VkImageView v, VkImageLayout l, VkImageLayout st, bool clear) {
        if (!v || !view_bits.has(uint64_t(v))) return;
        VkImage im; { std::shared_lock g(objects); const auto i = views.find(v); if (i == views.end()) return; im = i->second; }
        note(cmd, {im, l, st, VK_QUEUE_FAMILY_IGNORED, clear});
    }
    void begin_pass(VkCommandBuffer cmd, const VkRenderPassBeginInfo* b) {
        std::vector<VkImageView> v; Pass p;
        {
            std::shared_lock g(objects);
            const auto r = passes.find(b->renderPass); if (r == passes.end()) return;
            if (const auto f = framebuffers.find(b->framebuffer); f != framebuffers.end()) v = f->second;
            p = r->second;
        }
        for (auto* n = static_cast<const VkBaseInStructure*>(b->pNext); n; n = n->pNext) if (n->sType == VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO) { const auto* a = reinterpret_cast<const VkRenderPassAttachmentBeginInfo*>(n); if (a->attachmentCount) v.assign(a->pAttachments, a->pAttachments + a->attachmentCount); }
        for (size_t i = 0; i < v.size() && i < p.all.size(); ++i) attachment(cmd, v[i], p.all[i].layout, p.all[i].stencil, p.all[i].clear);
    }
    void no_pics() {
        for (int i = 0; i < 2; ++i) { if (pics_view[i]) DestroyImageView(device, pics_view[i], nullptr); if (pics[i]) DestroyImage(device, pics[i], nullptr); if (pics_memory[i]) FreeMemory(device, pics_memory[i], nullptr); pics_view[i] = VK_NULL_HANDLE; pics[i] = VK_NULL_HANDLE; pics_memory[i] = VK_NULL_HANDLE; pics_at[i] = 0; }
    }
    bool make_pics() {
        for (int i = 0; i < 2; ++i) {
            VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; ii.imageType = VK_IMAGE_TYPE_2D; ii.format = VK_FORMAT_R16G16B16A16_SFLOAT; ii.extent = {std::max(screen.width / 2, 1u), std::max(screen.height / 2, 1u), 1}; ii.mipLevels = ii.arrayLayers = 1; ii.samples = VK_SAMPLE_COUNT_1_BIT; ii.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            if (CreateImage(device, &ii, nullptr, &pics[i])) { pics[i] = VK_NULL_HANDLE; return false; }
            VkMemoryRequirements r; GetImageMemoryRequirements(device, pics[i], &r); VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = r.size; ai.memoryTypeIndex = type(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            if (ai.memoryTypeIndex == UINT32_MAX || AllocateMemory(device, &ai, nullptr, &pics_memory[i])) { pics_memory[i] = VK_NULL_HANDLE; return false; }
            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; vi.image = pics[i]; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = ii.format; vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            if (BindImageMemory(device, pics[i], pics_memory[i], 0) || CreateImageView(device, &vi, nullptr, &pics_view[i])) { pics_view[i] = VK_NULL_HANDLE; return false; }
        }
        return pics_new = true;
    }
    void no_panel() {
        if (panel_view) DestroyImageView(device, panel_view, nullptr);
        if (panel) DestroyImage(device, panel, nullptr);
        if (panel_memory) FreeMemory(device, panel_memory, nullptr);
        panel_view = VK_NULL_HANDLE; panel = VK_NULL_HANDLE; panel_memory = VK_NULL_HANDLE; panel_size = {};
    }
    bool prepare(); bool ready(Candidate& c, VkQueue q, uint32_t family); void score(Shot& s); void write(Shot& s); void line(bool last); void run(); Candidate* pick(Kind k, VkQueue q, uint32_t family);
    static VkImageLayout reading(const Candidate& c) {   // the layout to read it in; its own where that can be read
        switch (c.layout) {
            case VK_IMAGE_LAYOUT_GENERAL: case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL: case VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL: case VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL:
            case VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL: case VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_STENCIL_ATTACHMENT_OPTIMAL: return c.layout;
            case VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL: return VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL;
            default: return typed(c.format) ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
    }
    void turn(VkCommandBuffer cmd, const Candidate& c, bool there) {
        const VkImageLayout r = reading(c); VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT; b.dstAccessMask = b.srcAccessMask; b.oldLayout = there ? c.layout : r; b.newLayout = there ? r : c.layout;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; b.image = c.image;
        const bool both = with_stencil(c.format) && r != c.layout && c.layout != VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        b.subresourceRange = {VkImageAspectFlags(typed(c.format) ? VK_IMAGE_ASPECT_DEPTH_BIT | (both ? VK_IMAGE_ASPECT_STENCIL_BIT : 0) : VK_IMAGE_ASPECT_COLOR_BIT), 0, 1, 0, 1};
        if (with_stencil(c.format) && r == c.layout && c.stencil == c.layout) b.subresourceRange.aspectMask |= VK_IMAGE_ASPECT_STENCIL_BIT;
        if (with_stencil(c.format) && !(b.subresourceRange.aspectMask & VK_IMAGE_ASPECT_STENCIL_BIT) && r == c.layout) {   // half an image's barrier needs a feature the game may not have: memory only
            const VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, b.srcAccessMask, b.dstAccessMask};
            CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr); return;
        }
        CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    }
};

namespace {
std::shared_mutex g_lock; std::unordered_map<void*, Probe::State*> g_probes; std::atomic<uint32_t> g_generation{1};
Probe::State* of(const void* h) {   // asked on every barrier of the game: remembered per thread
    thread_local void* k = nullptr; thread_local Probe::State* s = nullptr; thread_local uint32_t gen = 0;
    void* const now = key(h); const uint32_t g = g_generation.load(std::memory_order_acquire);
    if (now != k || gen != g) { std::shared_lock l(g_lock); const auto i = g_probes.find(now); s = i == g_probes.end() ? nullptr : i->second; k = now; gen = g; }
    return s;
}
using P = Probe::State;
thread_local int t_own = 0;
bool named() {   // the desktop app has put its file into this game's folder
    static const bool y = [] { if (const char* e = own_env("GAME_FILE")) return *e == '1'; const Toml t = read_toml(Settings::game_file()); const auto i = t.find("game_file"); return i != t.end() && i->second == "true"; }(); return y;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateImage(VkDevice h, const VkImageCreateInfo* ci, const VkAllocationCallbacks* a, VkImage* out) {
    P* p = of(h);
    if (t_own || !p->fits(*ci)) return p->CreateImage(h, ci, a, out);
    VkImageCreateInfo mine = *ci; mine.usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
    const VkResult r = p->CreateImage(h, &mine, a, out);
    if (r != VK_SUCCESS) return p->CreateImage(h, ci, a, out);
    struct Queue { P* p; explicit Queue(P* x) : p(x) { p->lock(p->user); } ~Queue() { p->unlock(p->user); } } queue(p);   // an old one may go: not under a frame being recorded
    std::lock_guard g(p->m);
    const Kind k = kind_of(ci->format);
    std::vector<Candidate*> same; for (auto& [i, c] : p->all) if (c.kind == k) same.push_back(&c);
    if (same.size() >= (named() ? kMostNamed : kMost)) {   // one of another shape than the screen goes first, then the one the game has not used for longest
        Candidate* old = nullptr; const auto worth = [&](const Candidate& c) { return std::tuple(p->shape(c), std::max(c.touched, c.made), c.id); };
        for (Candidate* c : same) if (!c->locked && (!old || worth(*c) < worth(*old))) old = c;
        if (old) { ++p->pushed[k]; p->wait_for(old->image, VK_NULL_HANDLE); if (old->view) p->DestroyImageView(h, old->view, nullptr); p->all.erase(old->image); p->images.only(p->all); }
    }
    p->all[*out] = Candidate{*out, p->next_id++, k, ci->format, ci->extent.width, ci->extent.height}; p->all[*out].usage = ci->usage; if (const EverlitFileBlock* const f = g_file.load(std::memory_order_acquire)) p->all[*out].call = f->latest; p->all[*out].read = p->all[*out].made = p->frame;   // to the back of the queue: one made anew every frame would hold up the rest
    p->images.add(uint64_t(*out));
    return r;
}
VKAPI_ATTR VkResult VKAPI_CALL CreateShaderModule(VkDevice h, const VkShaderModuleCreateInfo* ci, const VkAllocationCallbacks* a, VkShaderModule* out) {
    if (ci->codeSize <= 256 && !g_file.load(std::memory_order_relaxed)) {   // the file's greeting: the address of its block. Read the first time as a stranger's
        const std::string_view all(reinterpret_cast<const char*>(ci->pCode), ci->codeSize); const size_t at = all.find(EVERLIT_FILE_TEXT);
        if (const size_t from = at + sizeof EVERLIT_FILE_TEXT - 1; at != std::string_view::npos && from + 16 <= all.size()) {
            const uintptr_t to = std::strtoull(std::string(all.substr(from, 16)).c_str(), nullptr, 16); EverlitFileBlock b; const iovec mine{&b, sizeof b}, its{reinterpret_cast<void*>(to), sizeof b};
            if (to % 8 == 0 && process_vm_readv(getpid(), &mine, 1, &its, 1, 0) == ssize_t(sizeof b) && !std::memcmp(b.magic, EVERLIT_FILE_MAGIC, 8) && b.version == kFileVersion && b.size == sizeof b) g_file.store(reinterpret_cast<const EverlitFileBlock*>(to), std::memory_order_release);
        }
    }
    P* p = of(h); return p->CreateShaderModule(h, ci, a, out);
}
VKAPI_ATTR void VKAPI_CALL DestroyImage(VkDevice h, VkImage image, const VkAllocationCallbacks* a) {
    P* p = of(h);
    if (image && p->images.has(uint64_t(image))) {
        p->lock(p->user);
        { std::lock_guard g(p->m); if (const auto i = p->all.find(image); i != p->all.end()) { p->wait_for(image, VK_NULL_HANDLE); p->let_go(i->second); if (i->second.view) p->DestroyImageView(h, i->second.view, nullptr); p->all.erase(i); p->images.only(p->all); } }
        p->unlock(p->user);
    }
    p->DestroyImage(h, image, a);
}
void bound(P* p, VkImage i, VkDeviceMemory m) { if (!p->images.has(uint64_t(i))) return; std::lock_guard g(p->m); if (const auto c = p->all.find(i); c != p->all.end()) c->second.memory = m; }
VKAPI_ATTR VkResult VKAPI_CALL BindImageMemory(VkDevice h, VkImage i, VkDeviceMemory m, VkDeviceSize o) { P* p = of(h); bound(p, i, m); return p->BindImageMemory(h, i, m, o); }
VKAPI_ATTR VkResult VKAPI_CALL BindImageMemory2(VkDevice h, uint32_t n, const VkBindImageMemoryInfo* b) { P* p = of(h); for (uint32_t i = 0; i < n; ++i) bound(p, b[i].image, b[i].memory); return (p->BindImageMemory2 ? p->BindImageMemory2 : p->BindImageMemory2KHR)(h, n, b); }
VKAPI_ATTR void VKAPI_CALL FreeMemory(VkDevice h, VkDeviceMemory mem, const VkAllocationCallbacks* a) {
    P* p = of(h); bool ours = false;
    if (mem) { std::lock_guard g(p->m); for (auto& [i, c] : p->all) ours |= c.memory == mem; }
    if (ours) { p->lock(p->user); { std::lock_guard g(p->m); p->wait_for(VK_NULL_HANDLE, mem); for (auto& [i, c] : p->all) if (c.memory == mem) { c.memory = VK_NULL_HANDLE; c.layout = VK_IMAGE_LAYOUT_UNDEFINED; } } p->unlock(p->user); }
    p->FreeMemory(h, mem, a);
}
VKAPI_ATTR void VKAPI_CALL GetDeviceImageMemoryRequirements(VkDevice h, const VkDeviceImageMemoryRequirements* q, VkMemoryRequirements2* out) {
    P* p = of(h); const auto f = p->GetDeviceImageMemoryRequirements ? p->GetDeviceImageMemoryRequirements : p->GetDeviceImageMemoryRequirementsKHR;
    if (!p->fits(*q->pCreateInfo)) return f(h, q, out);
    VkImageCreateInfo c = *q->pCreateInfo; c.usage |= VK_IMAGE_USAGE_SAMPLED_BIT; VkDeviceImageMemoryRequirements mine = *q; mine.pCreateInfo = &c; f(h, &mine, out);
}
VKAPI_ATTR VkResult VKAPI_CALL CreateImageView(VkDevice h, const VkImageViewCreateInfo* ci, const VkAllocationCallbacks* a, VkImageView* out) {
    P* p = of(h); const VkResult r = p->CreateImageView(h, ci, a, out);
    if (r == VK_SUCCESS && p->images.has(uint64_t(ci->image)) && !ci->subresourceRange.baseMipLevel && !ci->subresourceRange.baseArrayLayer) { std::unique_lock g(p->objects); p->views[*out] = ci->image; p->view_bits.add(uint64_t(*out)); }
    return r;
}
VKAPI_ATTR void VKAPI_CALL DestroyImageView(VkDevice h, VkImageView v, const VkAllocationCallbacks* a) {
    P* p = of(h); if (v && p->view_bits.has(uint64_t(v))) { std::unique_lock g(p->objects); if (p->views.erase(v)) p->view_bits.only(p->views); }
    p->DestroyImageView(h, v, a);
}
template <class I> Pass pass_of(const I* ci) {
    Pass p;
    for (uint32_t i = 0; i < ci->attachmentCount; ++i) {
        const auto& d = ci->pAttachments[i]; VkImageLayout st = d.finalLayout;
        if constexpr (std::is_same_v<I, VkRenderPassCreateInfo2>) for (auto* n = static_cast<const VkBaseInStructure*>(d.pNext); n; n = n->pNext) if (n->sType == VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_STENCIL_LAYOUT) st = reinterpret_cast<const VkAttachmentDescriptionStencilLayout*>(n)->stencilFinalLayout;
        p.all.push_back({d.finalLayout, st, d.loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR});
    }
    return p;
}
VKAPI_ATTR VkResult VKAPI_CALL CreateRenderPass(VkDevice h, const VkRenderPassCreateInfo* ci, const VkAllocationCallbacks* a, VkRenderPass* out) { P* p = of(h); const VkResult r = p->CreateRenderPass(h, ci, a, out); if (!r) { std::unique_lock g(p->objects); p->passes[*out] = pass_of(ci); } return r; }
VKAPI_ATTR VkResult VKAPI_CALL CreateRenderPass2(VkDevice h, const VkRenderPassCreateInfo2* ci, const VkAllocationCallbacks* a, VkRenderPass* out) { P* p = of(h); const VkResult r = (p->CreateRenderPass2 ? p->CreateRenderPass2 : p->CreateRenderPass2KHR)(h, ci, a, out); if (!r) { std::unique_lock g(p->objects); p->passes[*out] = pass_of(ci); } return r; }
VKAPI_ATTR void VKAPI_CALL DestroyRenderPass(VkDevice h, VkRenderPass r, const VkAllocationCallbacks* a) { P* p = of(h); { std::unique_lock g(p->objects); p->passes.erase(r); } p->DestroyRenderPass(h, r, a); }
VKAPI_ATTR VkResult VKAPI_CALL CreateFramebuffer(VkDevice h, const VkFramebufferCreateInfo* ci, const VkAllocationCallbacks* a, VkFramebuffer* out) {
    P* p = of(h); const VkResult r = p->CreateFramebuffer(h, ci, a, out);
    if (!r && !(ci->flags & VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT)) { std::unique_lock g(p->objects); p->framebuffers[*out].assign(ci->pAttachments, ci->pAttachments + ci->attachmentCount); }
    return r;
}
VKAPI_ATTR void VKAPI_CALL DestroyFramebuffer(VkDevice h, VkFramebuffer f, const VkAllocationCallbacks* a) { P* p = of(h); { std::unique_lock g(p->objects); p->framebuffers.erase(f); } p->DestroyFramebuffer(h, f, a); }
VKAPI_ATTR VkResult VKAPI_CALL BeginCommandBuffer(VkCommandBuffer c, const VkCommandBufferBeginInfo* b) { P* p = of(c); { P::Shard& s = p->shard(c); std::lock_guard g(s.m); if (const auto i = s.cmds.find(c); i != s.cmds.end()) i->second.clear(); } return p->BeginCommandBuffer(c, b); }
VKAPI_ATTR void VKAPI_CALL CmdExecuteCommands(VkCommandBuffer c, uint32_t n, const VkCommandBuffer* k) {
    P* p = of(c);
    for (uint32_t i = 0; i < n; ++i) { std::vector<Use> u; { P::Shard& s = p->shard(k[i]); std::lock_guard g(s.m); if (const auto f = s.cmds.find(k[i]); f != s.cmds.end()) u = f->second; } for (const Use& x : u) p->note(c, x); }
    p->CmdExecuteCommands(c, n, k);
}
VKAPI_ATTR void VKAPI_CALL CmdPipelineBarrier(VkCommandBuffer c, VkPipelineStageFlags s, VkPipelineStageFlags d, VkDependencyFlags f, uint32_t m, const VkMemoryBarrier* mb, uint32_t b, const VkBufferMemoryBarrier* bb, uint32_t n, const VkImageMemoryBarrier* ib) { P* p = of(c); p->barriers(c, n, ib); p->CmdPipelineBarrier(c, s, d, f, m, mb, b, bb, n, ib); }
VKAPI_ATTR void VKAPI_CALL CmdPipelineBarrier2(VkCommandBuffer c, const VkDependencyInfo* d) { P* p = of(c); p->barriers(c, d->imageMemoryBarrierCount, d->pImageMemoryBarriers); (p->CmdPipelineBarrier2 ? p->CmdPipelineBarrier2 : p->CmdPipelineBarrier2KHR)(c, d); }
VKAPI_ATTR void VKAPI_CALL CmdWaitEvents(VkCommandBuffer c, uint32_t e, const VkEvent* ev, VkPipelineStageFlags s, VkPipelineStageFlags d, uint32_t m, const VkMemoryBarrier* mb, uint32_t b, const VkBufferMemoryBarrier* bb, uint32_t n, const VkImageMemoryBarrier* ib) { P* p = of(c); p->barriers(c, n, ib); p->CmdWaitEvents(c, e, ev, s, d, m, mb, b, bb, n, ib); }
VKAPI_ATTR void VKAPI_CALL CmdWaitEvents2(VkCommandBuffer c, uint32_t e, const VkEvent* ev, const VkDependencyInfo* d) { P* p = of(c); for (uint32_t i = 0; i < e; ++i) p->barriers(c, d[i].imageMemoryBarrierCount, d[i].pImageMemoryBarriers); (p->CmdWaitEvents2 ? p->CmdWaitEvents2 : p->CmdWaitEvents2KHR)(c, e, ev, d); }
VKAPI_ATTR void VKAPI_CALL CmdBeginRenderPass(VkCommandBuffer c, const VkRenderPassBeginInfo* b, VkSubpassContents s) { P* p = of(c); p->begin_pass(c, b); p->CmdBeginRenderPass(c, b, s); }
VKAPI_ATTR void VKAPI_CALL CmdBeginRenderPass2(VkCommandBuffer c, const VkRenderPassBeginInfo* b, const VkSubpassBeginInfo* s) { P* p = of(c); p->begin_pass(c, b); (p->CmdBeginRenderPass2 ? p->CmdBeginRenderPass2 : p->CmdBeginRenderPass2KHR)(c, b, s); }
VKAPI_ATTR void VKAPI_CALL CmdBeginRendering(VkCommandBuffer c, const VkRenderingInfo* r) {
    P* p = of(c);
    const auto one = [&](const VkRenderingAttachmentInfo* a, bool st) { if (a) p->attachment(c, a->imageView, st ? VK_IMAGE_LAYOUT_UNDEFINED : a->imageLayout, st ? a->imageLayout : VK_IMAGE_LAYOUT_UNDEFINED, !st && a->loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR); };
    for (uint32_t i = 0; i < r->colorAttachmentCount; ++i) one(&r->pColorAttachments[i], false);
    one(r->pDepthAttachment, false); one(r->pStencilAttachment, true);
    (p->CmdBeginRendering ? p->CmdBeginRendering : p->CmdBeginRenderingKHR)(c, r);
}
const char* env_of(const char* n) { const char* e = own_env(n); return e && *e ? e : nullptr; }
}  // namespace

static bool asked() { static const bool y = [] { if (const char* e = env_of("GAME_DATA")) return *e == '1'; const Toml t = read_toml(Settings::game_file()); const auto i = t.find("read_game_data"); return i != t.end() && i->second == "true"; }(); return y; }
bool Probe::on() { static const bool y = asked() || named(); return y; }
bool Probe::logs() { static const bool y = env_of("GAME_DATA_LOG") != nullptr; return y; }
PFN_vkVoidFunction Probe::hook(const char* n) {
    if (!on()) return nullptr;
#define X(f) if (!std::strcmp(n, "vk" #f)) return reinterpret_cast<PFN_vkVoidFunction>(&f);
    X(CreateImage) X(DestroyImage) X(BindImageMemory) X(BindImageMemory2) X(FreeMemory) X(GetDeviceImageMemoryRequirements) X(CreateImageView) X(DestroyImageView)
    X(CreateRenderPass) X(CreateRenderPass2) X(DestroyRenderPass) X(CreateFramebuffer) X(DestroyFramebuffer) X(BeginCommandBuffer) X(CmdExecuteCommands)
    X(CmdPipelineBarrier) X(CmdPipelineBarrier2) X(CmdWaitEvents) X(CmdWaitEvents2) X(CmdBeginRenderPass) X(CmdBeginRenderPass2) X(CmdBeginRendering)
    if (named()) X(CreateShaderModule)
#undef X
#define X(f) if (!std::strcmp(n, "vk" #f "KHR")) return reinterpret_cast<PFN_vkVoidFunction>(&f);
    X(BindImageMemory2) X(GetDeviceImageMemoryRequirements) X(CreateRenderPass2) X(CmdPipelineBarrier2) X(CmdWaitEvents2) X(CmdBeginRenderPass2) X(CmdBeginRendering)
#undef X
    return nullptr;
}

Probe::Own::Own() { ++t_own; }
Probe::Own::~Own() { --t_own; }
Probe::Probe() : s(new State) {}
std::shared_ptr<Probe> Probe::make(VkDevice device, VkPhysicalDevice physical, PFN_vkGetDeviceProcAddr gdpa, VkInstance instance, PFN_vkGetInstanceProcAddr gipa) {
    if (!on() && !logs()) return nullptr;
    std::shared_ptr<Probe> p(new Probe); State& s = *p->s;
    s.device = device; s.physical = physical; s.ask = asked();
#define X(f) s.f = reinterpret_cast<PFN_vk##f>(gdpa(device, "vk" #f));
    PROBE_FUNCTIONS(X) OWN_FUNCTIONS(X)
#undef X
    s.format_properties = reinterpret_cast<PFN_vkGetPhysicalDeviceFormatProperties>(gipa(instance, "vkGetPhysicalDeviceFormatProperties"));
    reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(gipa(instance, "vkGetPhysicalDeviceMemoryProperties"))(physical, &s.memory);
    if (const char* e = env_of("GAME_DATA_LOG")) { s.log_to = e; s.log.open(e, std::ios::app); }
    if (const char* e = env_of("GAME_DATA_DUMP")) s.dump_to = e;
    if (const char* e = env_of("GAME_DATA_SURVEY")) s.survey = std::atof(e);
    if (const char* e = env_of("GAME_DATA_CLIP")) s.clip.to = e;
    if (s.log) s.log << "start game=" << game_name() << " probe=" << (on() ? 1 : 0) << std::endl;
    if (on()) { s.worker = std::thread([&s] { s.run(); }); std::unique_lock g(g_lock); g_probes[key(device)] = &s; ++g_generation; }
    return p;
}
void Probe::queue_lock(void (*l)(void*), void (*u)(void*), void* user) { s->lock = l; s->unlock = u; s->user = user; }
Probe::~Probe() { stop(); delete s; }
void Probe::stop() {
    State& p = *s;
    if (!p.device) return;
    { std::unique_lock g(g_lock); if (g_probes.erase(key(p.device))) ++g_generation; }
    if (p.worker.joinable()) { { std::lock_guard g(p.m); p.quit = true; } p.wake.notify_all(); p.worker.join(); }
    if (p.clip.writer.joinable()) {   // what was taken is still written
        { std::lock_guard g(p.m); p.clip.left = 0; for (ClipFrame& f : p.clip.ring) if (f.at == ClipFrame::kSent) { f.at = ClipFrame::kWriting; p.clip.work.push_back(&f); } p.clip.quit = true; } p.clip.wake.notify_all(); p.clip.writer.join();
    }
    { std::lock_guard g(p.m); p.line(true); }
    for (auto& [i, c] : p.all) if (c.view) p.DestroyImageView(p.device, c.view, nullptr);
    for (Shot& x : p.shots) { for (const VkBuffer b : {x.buffer, x.dump}) if (b) p.DestroyBuffer(p.device, b, nullptr); for (const VkDeviceMemory b : {x.memory, x.dump_memory}) if (b) p.FreeMemory(p.device, b, nullptr); }
    if (p.none) p.DestroyBuffer(p.device, p.none, nullptr);
    if (p.none_memory) p.FreeMemory(p.device, p.none_memory, nullptr);
    if (p.small_view) p.DestroyImageView(p.device, p.small_view, nullptr);
    if (p.small) p.DestroyImage(p.device, p.small, nullptr);
    if (p.small_memory) p.FreeMemory(p.device, p.small_memory, nullptr);
    p.clip_free(); p.no_panel(); p.no_pics();
    for (const VkPipeline x : p.pipe) if (x) p.DestroyPipeline(p.device, x, nullptr);
    if (p.pool) p.DestroyDescriptorPool(p.device, p.pool, nullptr);
    if (p.layout) p.DestroyPipelineLayout(p.device, p.layout, nullptr);
    if (p.set_layout) p.DestroyDescriptorSetLayout(p.device, p.set_layout, nullptr);
    if (p.sampler) p.DestroySampler(p.device, p.sampler, nullptr);
    p.all.clear(); p.device = VK_NULL_HANDLE;
}
void Probe::submitted(VkQueue q, uint32_t family, const VkCommandBuffer* cmds, uint32_t n) {
    if (!on()) return;
    State& p = *s;
    for (uint32_t i = 0; i < n; ++i) {
        std::vector<Use> u; { State::Shard& x = p.shard(cmds[i]); std::lock_guard g(x.m); if (const auto f = x.cmds.find(cmds[i]); f != x.cmds.end()) u = f->second; }
        if (u.empty()) continue;
        std::lock_guard g(p.m);
        for (const Use& x : u) if (x.call) { p.file.call = x.call; p.file.at = p.frame; } else if (const auto c = p.all.find(x.image); c != p.all.end()) {
            Candidate& k = c->second; if (x.layout) k.layout = x.layout; if (x.stencil) k.stencil = x.stencil;
            k.queue = q; k.owner = x.owner == VK_QUEUE_FAMILY_IGNORED ? family : x.owner; k.cleared = x.cleared; k.touched = p.frame;
        }
    }
}

bool Probe::State::prepare() {
    if (pipe[2] || broken) return !broken;
    broken = true;
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO}; si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (CreateSampler(device, &si, nullptr, &sampler)) return false;
    VkDescriptorSetLayoutBinding b[8]{}; for (uint32_t i = 0; i < 8; ++i) b[i] = {i, i < 3 || i > 5 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : i < 5 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; li.bindingCount = 8; li.pBindings = b;
    if (CreateDescriptorSetLayout(device, &li, nullptr, &set_layout)) return false;
    const VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, 48}; VkPipelineLayoutCreateInfo pi{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; pi.setLayoutCount = 1; pi.pSetLayouts = &set_layout; pi.pushConstantRangeCount = 1; pi.pPushConstantRanges = &pr;
    if (CreatePipelineLayout(device, &pi, nullptr, &layout)) return false;
    const VkDescriptorPoolSize ps[3]{{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 10 * kShots + 5 * uint32_t(kPanels)}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4 * kShots + 2 * uint32_t(kPanels)}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2 * kShots + uint32_t(kPanels)}}; VkDescriptorPoolCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; di.maxSets = 2 * kShots + uint32_t(kPanels); di.poolSizeCount = 3; di.pPoolSizes = ps;
    if (CreateDescriptorPool(device, &di, nullptr, &pool)) return false;
    if (!buffer(16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, none, none_memory, nullptr)) return false;
    for (Shot& x : shots) {
        void* map = nullptr;
        if (!buffer(VkDeviceSize(kGrid) * kGrid * sizeof(Cell), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, x.buffer, x.memory, &map)) return false;
        x.cells = static_cast<Cell*>(map);
        const VkDescriptorSetLayout two[2] = {set_layout, set_layout}; VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; ai.descriptorPool = pool; ai.descriptorSetCount = 2; ai.pSetLayouts = two;
        if (AllocateDescriptorSets(device, &ai, x.set)) return false;
    }
    for (VkDescriptorSet& x : panel_set) { VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; ai.descriptorPool = pool; ai.descriptorSetCount = 1; ai.pSetLayouts = &set_layout; if (AllocateDescriptorSets(device, &ai, &x)) return false; }
    const std::pair<const uint32_t*, size_t> code[3] = {{amdnr_probe0_spv, sizeof amdnr_probe0_spv}, {amdnr_probe1_spv, sizeof amdnr_probe1_spv}, {amdnr_probe2_spv, sizeof amdnr_probe2_spv}};
    for (int i = 0; i < 3; ++i) {
        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; mi.codeSize = code[i].second; mi.pCode = code[i].first; VkShaderModule mod;
        if (CreateShaderModule(device, &mi, nullptr, &mod)) return false;
        VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO}; ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, mod, "main", nullptr}; ci.layout = layout;
        const VkResult r = CreateComputePipelines(device, VK_NULL_HANDLE, 1, &ci, nullptr, &pipe[i]); DestroyShaderModule(device, mod, nullptr);
        if (r) return false;
    }
    broken = false;
    return true;
}
bool Probe::wants(VkExtent2D e, bool shown, VkQueue q, uint32_t family) {
    if (!on()) return false;
    State& p = *s; std::lock_guard g(p.m);
    p.screen = e; p.name(q, family);
    if (p.by_file()) return shown || p.clip.asked || p.clip.busy;   // the probe rests, and costs nothing
    if (!p.ask) return false;
    for (const auto& [i, c] : p.all) if (p.shape(c)) return !p.broken;
    return false;
}
void Probe::picture(VkCommandBuffer cmd, VkImage image, VkFormat format, VkExtent2D e, VkQueue q, uint32_t family, VkFence fence) {
    State& p = *s; std::lock_guard g(p.m); p.open = nullptr; if (p.ask) p.adopt();
    if (!p.prepare() || p.by_file() || !p.ask) return;
    const int gw = kGrid, gh = std::min(kGrid, int(std::lround(double(kGrid) * e.height / e.width)));
    if (gh < 32) return;
    if (p.gh != gh) {   // another shape: every reading of the old one has to be over
        for (Shot& x : p.shots) if (x.at == Shot::kSent) p.WaitForFences(p.device, 1, &x.fence, VK_TRUE, 1000000000ull);
        if (p.small_view) p.DestroyImageView(p.device, p.small_view, nullptr);
        p.no_pics();
        if (p.small) p.DestroyImage(p.device, p.small, nullptr);
        if (p.small_memory) p.FreeMemory(p.device, p.small_memory, nullptr);
        p.small = VK_NULL_HANDLE; p.small_view = VK_NULL_HANDLE; p.small_memory = VK_NULL_HANDLE; p.gw = p.gh = 0; p.broken = true;
        VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; ii.imageType = VK_IMAGE_TYPE_2D; ii.format = VK_FORMAT_R16G16B16A16_SFLOAT; ii.extent = {uint32_t(2 * gw), uint32_t(2 * gh), 1}; ii.mipLevels = ii.arrayLayers = 1; ii.samples = VK_SAMPLE_COUNT_1_BIT; ii.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (p.CreateImage(p.device, &ii, nullptr, &p.small)) { p.small = VK_NULL_HANDLE; return; }
        VkMemoryRequirements r; p.GetImageMemoryRequirements(p.device, p.small, &r); VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = r.size; ai.memoryTypeIndex = p.type(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (ai.memoryTypeIndex == UINT32_MAX || p.AllocateMemory(p.device, &ai, nullptr, &p.small_memory) || p.BindImageMemory(p.device, p.small, p.small_memory, 0)) return;
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; vi.image = p.small; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = ii.format; vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (p.CreateImageView(p.device, &vi, nullptr, &p.small_view)) return;
        if (!p.make_pics()) return;
        p.gw = gw; p.gh = gh; p.broken = false;
    }
    Shot* x = nullptr; for (Shot& y : p.shots) if (y.at == Shot::kFree) { x = &y; break; }
    if (!x) { p.burst = 0; return; }   // the worker is behind: not this frame
    p.arm = false; Candidate* c[2] = {p.pick(kDepth, q, family), p.pick(kMotion, q, family)};
    if (!c[0] && !c[1] && !p.arm) { p.burst = 0; return; }
    *x = Shot{Shot::kRecorded, fence, x->buffer, x->memory, x->cells, {x->set[0], x->set[1]}};
    for (int i = 0; i < 2; ++i) if (c[i]) { x->used[i] = c[i]->image; x->ids[i] = c[i]->id; c[i]->read = p.frame + 1; ++c[i]->reads; }
    const VkAccessFlags any = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    VkImageMemoryBarrier b[2]{{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, any, VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, image, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}},
                              {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, any, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, p.small, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}}};
    p.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, b);
    VkImageBlit bl{}; bl.srcSubresource = bl.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; bl.srcOffsets[1] = {int32_t(e.width), int32_t(e.height), 1}; bl.dstOffsets[1] = {2 * gw, 2 * gh, 1};
    p.CmdBlitImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, p.small, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_LINEAR);
    const size_t now = p.frame & 1; x->last = p.pics_at[now ^ 1] && p.pics_at[now ^ 1] == p.frame; p.pics_at[now] = p.frame + 1; p.pics_format = format;
    {
        VkImageMemoryBarrier h[2]{b[1], b[1]}; h[0].image = p.pics[now]; h[1].image = p.pics[now ^ 1]; h[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT; h[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        p.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, p.pics_new ? 2 : 1, h); p.pics_new = false;
        VkImageBlit hb = bl; hb.dstOffsets[1] = {int32_t(std::max(e.width / 2, 1u)), int32_t(std::max(e.height / 2, 1u)), 1};
        p.CmdBlitImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, p.pics[now], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &hb, VK_FILTER_LINEAR);
        h[0].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; h[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT; h[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; h[0].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        p.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, h);
    }
    // a set for the bench, kBurst frames in a row: the picture as the game left it now, the candidates in compare()
    const bool all_ = p.survey >= 0 && p.seconds() >= p.survey, best = all_ || (c[0] && (c[0]->locked || c[0]->above > 30)) || (c[1] && (c[1]->locked || c[1]->above > 30));
    if (!p.burst && !p.dump_to.empty() && p.dumps < (p.survey >= 0 ? 20 : 10) && best && Clock::now() - p.dump_at > std::chrono::seconds(all_ ? 8 : 20) && (all_ || !c[0] || c[0]->locked || std::none_of(p.all.begin(), p.all.end(), [](const auto& k) { return k.second.kind == kDepth && k.second.locked; }))) { p.burst = kBurst; p.dump_at = Clock::now(); ++p.dumps; }
    if (p.burst) {
        const uint32_t bpp = format == VK_FORMAT_R16G16B16A16_SFLOAT ? 8 : 4; void* map = nullptr;
        x->sizes[0] = VkDeviceSize(e.width) * e.height * bpp; for (int i = 0; i < 2; ++i) if (c[i]) { x->dw[i] = c[i]->w; x->dh[i] = c[i]->h; x->sizes[1 + i] = VkDeviceSize(c[i]->w) * c[i]->h * (i ? 8 : 4); }
        if (p.buffer(x->sizes[0] + x->sizes[1] + x->sizes[2], VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, x->dump, x->dump_memory, &map)) {
            x->dumped = static_cast<char*>(map); x->dump_format = format; x->set_no = p.dumps; x->part = kBurst - p.burst--; x->shown = p.frame;
            VkBufferImageCopy r{}; r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; r.imageExtent = {e.width, e.height, 1}; p.CmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, x->dump, 1, &r);
        } else { if (x->dump) p.DestroyBuffer(p.device, x->dump, nullptr); if (x->dump_memory) p.FreeMemory(p.device, x->dump_memory, nullptr); x->dump = VK_NULL_HANDLE; x->dump_memory = VK_NULL_HANDLE; p.dumps = 1000; p.burst = 0; }
    }
    b[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT; b[0].dstAccessMask = any; std::swap(b[0].oldLayout, b[0].newLayout);
    b[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT; b[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    p.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 2, b);
    if (!c[0] && !c[1]) { x->at = Shot::kFree; return; }   // only the picture, for the next frame's check
    p.open = x;
}
bool Probe::State::ready(Candidate& c, VkQueue q, uint32_t family) {
    if (!shape(c) || !c.layout || !c.memory || c.queue != q || c.owner != family) return false;
    if (with_stencil(c.format) && reading(c) != c.layout && c.layout != VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL && c.stencil != c.layout) return false;
    if (!c.view) {
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; vi.image = c.image; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = c.format; vi.subresourceRange = {VkImageAspectFlags(typed(c.format) ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT), 0, 1, 0, 1};
        VkImageViewUsageCreateInfo u{VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO, nullptr, VK_IMAGE_USAGE_SAMPLED_BIT}; vi.pNext = &u;
        if (CreateImageView(device, &vi, nullptr, &c.view)) { c.view = VK_NULL_HANDLE; return false; }
    }
    return true;
}
// The one to read next: the locked one every tenth frame, the others in turn, seldom once one is locked
Candidate* Probe::State::pick(Kind k, VkQueue q, uint32_t family) {
    Candidate *held_ = nullptr, *next = nullptr; const bool last = pics_at[(frame & 1) ^ 1] && pics_at[(frame & 1) ^ 1] == frame;
    for (auto& [i, c] : all) if (c.kind == k && c.locked) held_ = &c;
    // learning depth: the game makes it with its motion, so three readings of four go to the images of that one's size. The others keep the fourth, should this game do otherwise
    uint32_t w = 0, h = 0; if (k == kDepth && known[k].empty()) for (const auto& [i, c] : all) if (c.kind == kMotion) {
        if (!c.locked) { const auto x = learner[kMotion].all.find(describe(c)); if (found(kMotion) || x == learner[kMotion].all.end() || x->second.told < 20 || x->second.share() < 0.6f) continue; }
        w = c.w; h = c.h; if (c.locked) break; }
    const bool likely = w && favour % 4; if (w) learner[k].favours = true;
    const auto order = [&](const Candidate& c) { return std::tuple(held_ || !was(c), c.touched + kIdle < frame, likely && !(c.w == w && c.h == h), c.read, c.id); };   // the one of the last time first
    if (!known[k].empty() && !found(k)) return nullptr;
    if (!held_ && Clock::now() - learned_at[k] < std::chrono::duration<double>(need().every)) return nullptr;   // twenty a second are enough, and the game may need the processor itself
    for (auto& [i, c] : all) if (c.kind == k && !c.locked && (known[k].empty() || (held_ ? alike(c, *held_) && c.above < kPairAfter : was(c))) && ready(c, q, family) && (!next || order(c) < order(*next))) next = &c;
    const bool due = held_ && (burst || Clock::now() - held_->read_at > std::chrono::milliseconds(health[k].wrong ? 330 : 480));
    if (due && k == kMotion) arm = true;   // the picture before is needed too: kept until it is read, also where two images take turns
    Candidate* with = nullptr; if (due && k == kDepth) for (auto& [i, c] : all) if (c.kind == kMotion && c.locked) with = &c;
    if (with) arm = true;
    if (due && held_->touched == frame) {   // twice a second. One the game did not draw in this frame, in a menu, says nothing
        if ((k == kMotion || with) && !last) return nullptr;
        if (with) with->read_at = {};   // depth is judged by the game's motion: both in the same frame
        held_->read_at = Clock::now();
        if (ready(*held_, q, family)) { held_->failed = 0; return held_; }
        held_->read = frame + 1; if (++held_->failed > 2 && health[k].check(Verdict::kWrong, seconds())) failed(k, "cannot be read");
        return nullptr;
    }
    if (held_ && frame % 4) return nullptr;
    if (next && k == kMotion && !last && need().every > 0) { arm = true; return nullptr; }
    if (next) { learned_at[k] = Clock::now(); if (k == kDepth) ++favour; }
    return next;
}
void Probe::compare(VkCommandBuffer cmd, const AmdnrMotion* ours) {
    State& p = *s; std::lock_guard g(p.m); Shot* const x = p.open;
    if (!x) return;
    Candidate* c[2]; for (int i = 0; i < 2; ++i) { const auto f = p.all.find(x->used[i]); c[i] = x->used[i] && f != p.all.end() ? &f->second : nullptr; }
    for (Candidate* k : c) if (k) p.turn(cmd, *k, true);
    const VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT};
    p.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
    VkDescriptorImageInfo im[3]; im[0] = {p.sampler, p.small_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}; for (int i = 0; i < 2; ++i) im[1 + i] = c[i] ? VkDescriptorImageInfo{p.sampler, c[i]->view, State::reading(*c[i])} : im[0];
    const int sets = x->dump ? 2 : 1;
    for (int k = 0; k < sets; ++k) {
        const VkDescriptorBufferInfo bu[2] = {{k ? x->dump : x->buffer, 0, VK_WHOLE_SIZE}, {ours ? ours->buffer : p.none, 0, VK_WHOLE_SIZE}}; VkWriteDescriptorSet w[7]{};
        const VkDescriptorImageInfo half[2] = {{p.sampler, p.pics_view[p.frame & 1], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, {p.sampler, p.pics_view[(p.frame & 1) ^ 1], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
        for (uint32_t i = 0; i < 2; ++i) w[5 + i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, x->set[k], 6 + i, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &half[i], nullptr, nullptr};
        for (uint32_t i = 0; i < 5; ++i) w[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, x->set[k], i, 0, 1, i < 3 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, i < 3 ? &im[i] : nullptr, i < 3 ? nullptr : &bu[i - 3], nullptr};
        p.UpdateDescriptorSets(p.device, 7, w, 0, nullptr);
    }
    struct { int32_t w, h; uint32_t first, columns, rows; float sx, sy; uint32_t what; float zero; } k{p.gw, p.gh, ours ? ours->first : 0, ours ? ours->columns : 0, ours ? ours->rows : 0, ours ? ours->scale_x : 0, ours ? ours->scale_y : 0, 0, 0};
    const bool light = p.pics_format == VK_FORMAT_R16G16B16A16_SFLOAT || p.pics_format == VK_FORMAT_B8G8R8A8_SRGB || p.pics_format == VK_FORMAT_R8G8B8A8_SRGB;
    k.what = (x->last ? 1u : 0u) | (light ? 2u : 0u) | (c[1] && c[1]->locked ? 4u | uint32_t(c[1]->unit * 4 + c[1]->flip) << 4 : 0u); k.zero = c[1] && c[1]->format == VK_FORMAT_R16G16_UNORM ? 0.5f : 0.f;
    x->ours = ours; x->net_w = ours ? float(ours->columns * 8) : 0; x->net_h = ours ? float(ours->rows * 8) : 0;
    p.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.pipe[0]); p.CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.layout, 0, 1, &x->set[0], 0, nullptr);
    p.CmdPushConstants(cmd, p.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof k, &k); p.CmdDispatch(cmd, uint32_t(p.gw + 7) / 8, uint32_t(p.gh + 7) / 8, 1);
    if (x->dump) {
        p.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.pipe[1]); p.CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.layout, 0, 1, &x->set[1], 0, nullptr);
        for (int i = 0; i < 2; ++i) if (c[i]) { k.w = int32_t(x->dw[i]); k.h = int32_t(x->dh[i]); k.first = uint32_t((x->sizes[0] + (i ? x->sizes[1] : 0)) / 4); k.what = uint32_t(1 + i);
            p.CmdPushConstants(cmd, p.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof k, &k); p.CmdDispatch(cmd, (x->dw[i] + 7) / 8, (x->dh[i] + 7) / 8, 1); }
    }
    const VkMemoryBarrier hb{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
    p.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &hb, 0, nullptr, 0, nullptr);
    for (Candidate* q : c) if (q) p.turn(cmd, *q, false);
}
void Probe::State::look(const std::vector<Cell>& cells) {   // a cut: most places another brightness, and the whole differently spread
    std::vector<float> now(cells.size()); double all = 0; for (size_t i = 0; i < now.size(); ++i) { now[i] = std::isfinite(cells[i].luma) ? cells[i].luma : 0.f; all += now[i]; }
    if (scene.size() == now.size() && frame - scene_at < 30) {
        size_t moved = 0; float a[16] = {}, b[16] = {}; const float mean = float(all / double(now.size())) + 1e-3f;
        for (size_t i = 0; i < now.size(); ++i) { moved += std::fabs(now[i] - scene[i]) > 0.25f * mean; ++a[std::clamp(int(4 * now[i] / mean), 0, 15)]; ++b[std::clamp(int(4 * scene[i] / mean), 0, 15)]; }
        float d = 0; for (int i = 0; i < 16; ++i) d += std::fabs(a[i] - b[i]);
        if (moved > now.size() * 6 / 10 && d > 0.6f * float(now.size())) { cut = frame; if (const double t = seconds(); t - cut_at > 2) { ++cuts; cut_at = t; } }
    }
    scene = std::move(now); scene_at = frame;
}
void Probe::cost(float ms) { State& p = *s; std::lock_guard g(p.m); p.gpu += ms; ++p.gpus; }
AmdnrGameData Probe::take(VkCommandBuffer cmd, VkQueue q, uint32_t family, VkFence fence, bool depth, bool motion) {
    AmdnrGameData u{}; if (!on()) return u;
    State& p = *s; std::lock_guard g(p.m);
    const auto now = Clock::now(); const float dt = p.stepped.time_since_epoch().count() ? std::min(std::chrono::duration<float>(now - p.stepped).count(), 0.1f) : 0.f; p.stepped = now;
    if (p.ask) p.adopt(dt);
    const bool first = p.shown_at + 2 < p.frame; p.shown_at = p.frame; p.lending = false; p.played += dt; p.lent = {fence, {}}; p.wanted[0] = depth; p.wanted[1] = motion;
    if (p.file.active && !p.file.image[0] && !p.file.image[1] && (p.file.silent += dt) > kSilent) { p.file.active = false; p.file.silent = 0; if (p.log.is_open()) p.log << "file: silent for " << int(kSilent) << " s, the probe takes over t=" << int(p.seconds()) << std::endl; }
    if (p.by_file()) {
        for (int i = 0; i < 2; ++i) {
            float& w = p.file.weight[i]; const auto f = p.all.find(p.file.image[i]); if (!p.file.image[i] || f == p.all.end() || !(i ? motion : depth)) continue;
            w = first || p.cut == p.frame ? 1.0f : std::min(1.0f, w + dt / Health::kSlow); p.used[i] += dt;   // let in as slowly as the probe's, or behind a cut
            Candidate& c = f->second; p.turn(cmd, c, true); p.lent.image[i] = c.image; p.lending = true;
            if (!i) { u.depth = c.view; u.depth_layout = State::reading(c); u.near_end = uint32_t(p.file.near_end()); u.edge_guard = w; u.far_from = p.file.far_from(); }
            else { p.file.scale(c, u.motion_x, u.motion_y); u.motion = c.view; u.motion_layout = State::reading(c); u.game_motion = w; }
        }
        return u;
    }
    for (int i = 0; i < 2; ++i) {
        const Candidate* held = nullptr; for (const auto& [im, c] : p.all) if (c.kind == i && c.locked) held = &c;
        Health& h = p.health[i]; if (!held) continue;
        h.step(dt, first || (p.cut && p.cut + 12 > p.frame && p.cut > p.decided[i]));   // first: the network has only just come on, nothing of it was there to change
        if (h.weight > 0) p.used[i] += dt;
        Candidate* const c = h.weight > 0 && (i ? motion : depth) ? p.current(Kind(i), q, family) : nullptr;
        if (!c) continue;
        p.turn(cmd, *c, true); p.lent.image[i] = c->image; p.lending = true;
        if (!i) { u.depth = c->view; u.depth_layout = State::reading(*c); u.near_end = held->near_end; u.edge_guard = h.weight;
            const float close = held->near_end == 0 ? held->high : held->near_end == 1 ? 1 - held->low : held->low;   // the nearest things, over a minute or so: games count from different near planes
            u.far_from = held->scored ? (held->near_end == 2 ? std::log2(std::clamp(close, 1e-7f, 1e7f)) : -std::log2(std::clamp(close, 1e-7f, 1.f))) + 3.5f : 9.f; }
        else {
            const float x = held->unit == 0 ? 1.f : held->unit == 1 ? .5f : 1.f / float(c->w), y = held->unit == 0 ? 1.f : held->unit == 1 ? .5f : 1.f / float(c->h);
            u.motion = c->view; u.motion_layout = State::reading(*c); u.motion_x = held->flip & 1 ? -x : x; u.motion_y = held->flip & 2 ? -y : y; u.motion_zero = c->format == VK_FORMAT_R16G16_UNORM ? 0.5f : 0.f; u.game_motion = h.weight;
        }
    }
    return u;
}
void Probe::give_back(VkCommandBuffer cmd) {
    State& p = *s; std::lock_guard g(p.m); if (!p.lending) return;
    for (const VkImage i : {p.lent.image[0], p.lent.image[1]}) if (i) if (const auto c = p.all.find(i); c != p.all.end()) p.turn(cmd, c->second, false);
}
bool Probe::shows() { static const bool y = env_of("SHOW_GAME_DATA") != nullptr; return y; }
void Probe::show(VkCommandBuffer cmd, VkImage to, VkExtent2D e, int space, VkQueue q, uint32_t family, VkFence fence) {
    if (!on()) return;
    State& p = *s; std::lock_guard g(p.m);
    if (!p.prepare() || p.broken) return;
    const VkExtent2D size{e.width & ~1u, e.height / 2};
    if (p.panel_size.width != size.width || p.panel_size.height != size.height) {
        std::vector<VkFence> under; for (VkFence& f : p.panel_used) { if (f) under.push_back(f); f = VK_NULL_HANDLE; }
        if (!under.empty()) p.WaitForFences(p.device, uint32_t(under.size()), under.data(), VK_TRUE, 1000000000ull);
        p.no_panel();
        VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; ii.imageType = VK_IMAGE_TYPE_2D; ii.format = VK_FORMAT_R16G16B16A16_SFLOAT; ii.extent = {size.width, size.height, 1}; ii.mipLevels = ii.arrayLayers = 1; ii.samples = VK_SAMPLE_COUNT_1_BIT; ii.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        if (p.CreateImage(p.device, &ii, nullptr, &p.panel)) { p.panel = VK_NULL_HANDLE; return; }
        VkMemoryRequirements r; p.GetImageMemoryRequirements(p.device, p.panel, &r); VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = r.size; ai.memoryTypeIndex = p.type(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; vi.image = p.panel; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = ii.format; vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (ai.memoryTypeIndex == UINT32_MAX || p.AllocateMemory(p.device, &ai, nullptr, &p.panel_memory)) { p.panel_memory = VK_NULL_HANDLE; p.no_panel(); return; }
        if (p.BindImageMemory(p.device, p.panel, p.panel_memory, 0) || p.CreateImageView(p.device, &vi, nullptr, &p.panel_view)) { p.panel_view = VK_NULL_HANDLE; p.no_panel(); return; }
        p.panel_size = size;
    }
    Candidate* c[2] = {}; const bool filed = p.by_file();
    if (filed) { for (int i = 0; i < 2; ++i) if (const auto f = p.all.find(p.file.image[i]); p.file.image[i] && f != p.all.end()) c[i] = &f->second; }
    else { c[0] = p.current(kDepth, q, family); c[1] = p.current(kMotion, q, family); }
    if (const char* want = env_of("SHOW_GAME_DATA"); want && *want == '#') for (const char* at = want; at; at = std::strchr(at + 1, '#')) {
        const auto id = uint32_t(std::atoi(at + 1)); for (auto& [i, k] : p.all) if (k.id == id && k.kind != kNone) c[k.kind] = p.ready(k, q, family) ? &k : nullptr;
    }
    if (!p.lending) { p.lending = true; p.lent = {fence, {}}; }   // the game may not destroy them under this frame
    for (int i = 0; i < 2; ++i) if (c[i]) { p.lent.image[2 + i] = c[i]->image; p.turn(cmd, *c[i], true); }
    const size_t n = p.panel_at++ % kPanels; p.panel_used[n] = fence; const VkDescriptorSet set = p.panel_set[n];
    VkDescriptorImageInfo im[3]{}; uint32_t which[3] = {5}, writes = 1; im[0] = {VK_NULL_HANDLE, p.panel_view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w[3]{};
    // a missing one still needs something to read: the other
    const Candidate* const any_ = c[0] ? c[0] : c[1];
    if (any_) for (int i = 0; i < 2; ++i) { const Candidate& k = c[i] ? *c[i] : *any_; which[writes] = uint32_t(1 + i); im[writes++] = {p.sampler, k.view, State::reading(k)}; }
    for (uint32_t i = 0; i < writes; ++i) w[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, which[i], 0, 1, i ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &im[i], nullptr, nullptr};
    p.UpdateDescriptorSets(p.device, writes, w, 0, nullptr);
    if (!any_) { p.lending = p.lent.image[0] || p.lent.image[1]; return; }   // nothing to show: the game's picture stays
    struct { int32_t w, h; uint32_t have, form; float lo, hi, x, y, zero; uint32_t space; } k{int32_t(size.width), int32_t(size.height), uint32_t(c[0] ? 1 : 0) | uint32_t(c[1] ? 2 : 0), 0, 0, 1, 0, 0, 0, uint32_t(space)};
    if (c[0]) {   // the other one of a pair has no numbers of its own
        const Candidate* s_ = c[0]; if (!s_->scored) for (const auto& [i, x] : p.all) if (x.kind == kDepth && x.locked) s_ = &x;
        k.form = s_->locked ? s_->near_end : s_->distance > 0.5f ? 2 : s_->mid < 0.5f ? 0 : 1;
        const auto z = [&](float d) { return k.form == 0 ? -std::log2(std::clamp(d, 1e-7f, 1e7f)) : k.form == 1 ? -std::log2(std::clamp(1 - d, 1e-7f, 1e7f)) : std::log2(std::clamp(d, 1e-7f, 1e7f)); };
        const float a = z(s_->low), b = z(s_->high), closest = std::min(a, b); k.lo = closest; k.hi = std::min(std::max(a, b), closest + 7);   // the sky does not take all the grey
        if (filed) { k.form = uint32_t(p.file.near_end()); k.lo = p.file.far_from() - 3.5f; k.hi = k.lo + 7; }
    }
    if (c[1]) {
        const Candidate* s_ = c[1]; if (!s_->scored) for (const auto& [i, x] : p.all) if (x.kind == kMotion && x.locked) s_ = &x;
        const float x = s_->unit == 0 ? 1.f : s_->unit == 1 ? .5f : 1.f / float(c[1]->w), y = s_->unit == 0 ? 1.f : s_->unit == 1 ? .5f : 1.f / float(c[1]->h);
        k.x = (s_->flip & 1 ? -x : x) * float(e.width); k.y = (s_->flip & 2 ? -y : y) * float(e.height); k.zero = c[1]->format == VK_FORMAT_R16G16_UNORM ? 0.5f : 0.f;
        if (filed) { p.file.scale(*c[1], k.x, k.y); k.x *= float(e.width); k.y *= float(e.height); k.zero = 0; }
    }
    const VkAccessFlags all_ = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, all_, VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, p.panel, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    p.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    p.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.pipe[2]); p.CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.layout, 0, 1, &set, 0, nullptr);
    p.CmdPushConstants(cmd, p.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof k, &k); p.CmdDispatch(cmd, (size.width + 7) / 8, (size.height + 7) / 8, 1);
    b.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT; b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT; b.oldLayout = VK_IMAGE_LAYOUT_GENERAL; b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    p.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    VkImageBlit bl{}; bl.srcSubresource = bl.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; bl.srcOffsets[1] = {int32_t(size.width), int32_t(size.height), 1}; bl.dstOffsets[0] = {0, int32_t(e.height - size.height), 0}; bl.dstOffsets[1] = {int32_t(size.width), int32_t(e.height), 1};
    p.CmdBlitImage(cmd, p.panel, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_NEAREST);
    for (Candidate* x : c) if (x) p.turn(cmd, *x, false);
}
bool Probe::State::clip_begin(VkFormat format, int space) {   // the memory for it, only while it is made
    Clip& c = clip; c.asked = false; if (!found(0) && !found(1)) { c.why = "nothing is known of this game's images yet"; return false; }
    c.w = std::max(screen.width / 2, 1u); c.h = std::max(screen.height / 2, 1u); c.format = format; c.space = space; c.at[0] = 0; c.at[1] = VkDeviceSize(c.w) * c.h * 8; std::string images;
    for (int k = 0; k < 2; ++k) {
        const Candidate* x = nullptr; for (const auto& [i, y] : all) if (y.kind == k && y.locked) x = &y;
        c.dw[k] = x ? std::min(x->w, c.w) : 0; c.dh[k] = x ? std::min(x->h, c.h) : 0; const VkDeviceSize n = VkDeviceSize(c.dw[k]) * c.dh[k] * (k ? 8 : 4); if (k) c.size = c.at[2] + n; else c.at[2] = c.at[1] + n;
        char t[200]; if (!x) continue;
        if (k) std::snprintf(t, sizeof t, "motion %u %u float16x2 from %s %ux%u way %d zero %g\n", c.dw[k], c.dh[k], name_of(x->format), x->w, x->h, x->unit * 4 + x->flip, x->format == VK_FORMAT_R16G16_UNORM ? 0.5 : 0.0);
        else std::snprintf(t, sizeof t, "depth %u %u float32 from %s %ux%u near %d\n", c.dw[k], c.dh[k], name_of(x->format), x->w, x->h, x->near_end);
        images += t;
    }
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; ii.imageType = VK_IMAGE_TYPE_2D; ii.format = VK_FORMAT_R16G16B16A16_SFLOAT; ii.extent = {c.w, c.h, 1}; ii.mipLevels = ii.arrayLayers = 1; ii.samples = VK_SAMPLE_COUNT_1_BIT; ii.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    c.why = "no memory for it"; if (CreateImage(device, &ii, nullptr, &c.image)) { c.image = VK_NULL_HANDLE; return false; }
    VkMemoryRequirements r; GetImageMemoryRequirements(device, c.image, &r); VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = r.size; ai.memoryTypeIndex = type(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX || AllocateMemory(device, &ai, nullptr, &c.memory)) { c.memory = VK_NULL_HANDLE; return false; }
    if (BindImageMemory(device, c.image, c.memory, 0)) return false;
    const VkDescriptorPoolSize ps[2]{{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 5 * uint32_t(kRing)}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 * uint32_t(kRing)}}; VkDescriptorPoolSize all_[3] = {ps[0], ps[1], {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, uint32_t(kRing)}};
    VkDescriptorPoolCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; di.maxSets = uint32_t(kRing); di.poolSizeCount = 3; di.pPoolSizes = all_; if (CreateDescriptorPool(device, &di, nullptr, &c.pool)) { c.pool = VK_NULL_HANDLE; return false; }
    for (ClipFrame& f : c.ring) {
        f = {}; void* map = nullptr; if (!buffer(c.size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, f.buffer, f.memory, &map)) return false;
        f.map = static_cast<char*>(map); VkDescriptorSetAllocateInfo si{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; si.descriptorPool = c.pool; si.descriptorSetCount = 1; si.pSetLayouts = &set_layout; if (AllocateDescriptorSets(device, &si, &f.set)) return false;
    }
    std::error_code e; char name[80]; const std::time_t now = std::time(nullptr); std::tm tm{}; localtime_r(&now, &tm); std::strftime(name, sizeof name, "_%Y%m%d_%H%M%S", &tm);
    c.folder = std::filesystem::path(c.to) / (game_name() + name); std::filesystem::create_directories(c.folder, e); c.why = "cannot write to " + c.folder.string(); if (e) return false;
    char t[200]; std::snprintf(t, sizeof t, "screen %u %u vkformat %d space %d\npicture %u %u %s\n", screen.width, screen.height, int(format), space, c.w, c.h, format == VK_FORMAT_R16G16B16A16_SFLOAT ? "float16x4" : "unorm10x3");
    c.text = t + images; c.ms.clear(); c.have.clear(); c.left = kClip; c.taken = c.written = 0; c.fresh = true; c.busy = true; c.last = {}; c.why.clear();
    if (!c.writer.joinable()) c.writer = std::thread([this] { clip_run(); });
    return true;
}
void Probe::State::clip_free() {
    Clip& c = clip; for (ClipFrame& f : c.ring) { if (f.buffer) DestroyBuffer(device, f.buffer, nullptr); if (f.memory) FreeMemory(device, f.memory, nullptr); f = {}; }
    if (c.pool) DestroyDescriptorPool(device, c.pool, nullptr);
    if (c.image) DestroyImage(device, c.image, nullptr);
    if (c.memory) FreeMemory(device, c.memory, nullptr);
    c.pool = VK_NULL_HANDLE; c.image = VK_NULL_HANDLE; c.memory = VK_NULL_HANDLE;
}
void Probe::State::clip_run() {
    std::unique_lock g(m); Clip& c = clip; std::vector<float> table(65536); for (size_t i = 0; i < table.size(); ++i) table[i] = float_of(uint16_t(i));
    for (;;) {
        c.wake.wait(g, [&] { return c.quit || !c.work.empty() || (c.busy && !c.left && c.written == c.taken); });
        const char* const what[3] = {"picture.raw", "depth.raw", "motion.raw"};
        if (!c.work.empty()) {
            ClipFrame* f = c.work.front(); c.work.pop_front(); const fs::path to = c.folder; const auto mode = std::ios::binary | (c.written ? std::ios::app : std::ios::trunc); const bool wide = c.format == VK_FORMAT_R16G16B16A16_SFLOAT; g.unlock();
            const size_t n = size_t(c.w) * c.h; const auto* p = reinterpret_cast<const uint16_t*>(f->map);
            if (wide) std::ofstream(to / what[0], mode).write(f->map, std::streamsize(8 * n));
            else { std::vector<uint32_t> v(n); const auto u = [&](uint16_t h) { return uint32_t(std::clamp(table[h], 0.f, 1.f) * 1023 + 0.5f); }; for (size_t i = 0; i < n; ++i) v[i] = u(p[4 * i]) | u(p[4 * i + 1]) << 10 | u(p[4 * i + 2]) << 20; std::ofstream(to / what[0], mode).write(reinterpret_cast<const char*>(v.data()), std::streamsize(4 * n)); }
            if (const size_t d = size_t(c.dw[0]) * c.dh[0]) { if (!f->have[0]) std::memset(f->map + c.at[1], 0, 4 * d); std::ofstream(to / what[1], mode).write(f->map + c.at[1], std::streamsize(4 * d)); }
            if (const size_t d = size_t(c.dw[1]) * c.dh[1]) { const auto* q = reinterpret_cast<const float*>(f->map + c.at[2]); std::vector<uint16_t> v(2 * d); if (f->have[1]) for (size_t i = 0; i < 2 * d; ++i) v[i] = half_of(q[i]); std::ofstream(to / what[2], mode).write(reinterpret_cast<const char*>(v.data()), std::streamsize(4 * d)); }
            g.lock(); c.ms.push_back(f->ms); c.have.push_back(char('0' + (f->have[0] ? 1 : 0) + (f->have[1] ? 2 : 0))); ++c.written; f->at = ClipFrame::kFree;
        } else if (c.quit && !(c.busy && !c.left && c.written == c.taken)) return;
        else {   // all there
            const fs::path to = c.folder; std::string t = c.text + "frames " + std::to_string(c.written) + "\nhave " + std::string(c.have.begin(), c.have.end()) + "\nms"; for (const float x : c.ms) { char b[16]; std::snprintf(b, sizeof b, " %.2f", x); t += b; }
            const int n = c.written; c.taken = -1; g.unlock(); uintmax_t size = 0; std::error_code e; bool packed = true;
            for (const char* w : what) if (fs::exists(to / w, e)) packed &= pack(to / w);
            std::ofstream(to / "clip.txt") << t << "\n"; for (const auto& x : fs::directory_iterator(to, e)) size += x.file_size(e);
            std::fprintf(stderr, "[everlit] clip: %d frames, %.0f MB%s, %s\n", n, double(size) / 1e6, packed ? "" : " (not packed: no zstd here)", to.c_str()); g.lock(); ++c.made; c.busy = false;
        }
    }
}
bool Probe::clip() { State& p = *s; std::lock_guard g(p.m); if (!on() || p.clip.to.empty() || p.clip.busy) return false; return p.clip.asked = true; }
void Probe::record(VkCommandBuffer cmd, VkImage image, VkFormat format, int space, VkQueue q, uint32_t family, VkFence fence) {
    State& p = *s; std::lock_guard g(p.m); Clip& c = p.clip; c.open = nullptr;
    if (!c.busy && c.pool && std::all_of(c.ring.begin(), c.ring.end(), [](const ClipFrame& f) { return f.at == ClipFrame::kFree; })) p.clip_free();
    if (c.asked && p.pipe[2]) { p.clip_free(); if (!p.clip_begin(format, space)) { p.clip_free(); c.left = 0; std::fprintf(stderr, "[everlit] no clip: %s\n", c.why.c_str()); return; } }
    if (!c.left) return;
    ClipFrame* f = nullptr; for (ClipFrame& x : c.ring) if (x.at == ClipFrame::kFree) { f = &x; break; }
    const auto now = Clock::now();
    if (!f || format != c.format || p.screen.width / 2 != c.w || p.screen.height / 2 != c.h) { c.left = 0; std::fprintf(stderr, "[everlit] the clip ends after %d frames: %s\n", c.taken, f ? "another picture size" : "the disk is behind"); c.wake.notify_one(); return; }
    f->at = ClipFrame::kRecorded; f->fence = fence; f->ms = c.last.time_since_epoch().count() ? std::chrono::duration<float, std::milli>(now - c.last).count() : 0; c.last = now; c.open = f;
    const VkAccessFlags any = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    VkImageMemoryBarrier b[2]{{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, any, VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, image, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}},
                              {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, any, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, c.image, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}}};
    p.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, b);
    VkImageBlit bl{}; bl.srcSubresource = bl.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; bl.srcOffsets[1] = {int32_t(p.screen.width), int32_t(p.screen.height), 1}; bl.dstOffsets[1] = {int32_t(c.w), int32_t(c.h), 1};
    p.CmdBlitImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, c.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_LINEAR);
    b[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT; b[0].dstAccessMask = any; std::swap(b[0].oldLayout, b[0].newLayout); b[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT; b[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    p.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 2, b);
    VkBufferImageCopy r{}; r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; r.imageExtent = {c.w, c.h, 1}; p.CmdCopyImageToBuffer(cmd, c.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, f->buffer, 1, &r);
    Candidate* k[2] = {c.dw[0] ? p.current(kDepth, q, family) : nullptr, c.dw[1] ? p.current(kMotion, q, family) : nullptr};
    if (const Candidate* const either = k[0] ? k[0] : k[1]) {
        VkDescriptorImageInfo im[2]; for (int i = 0; i < 2; ++i) { const Candidate& x = k[i] ? *k[i] : *either; im[i] = {p.sampler, x.view, State::reading(x)}; f->used[i] = k[i] ? k[i]->image : VK_NULL_HANDLE; f->have[i] = k[i]; if (k[i]) p.turn(cmd, *k[i], true); }
        const VkDescriptorBufferInfo bu{f->buffer, 0, VK_WHOLE_SIZE}; VkWriteDescriptorSet w[3]{};
        for (uint32_t i = 0; i < 3; ++i) w[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, f->set, 1 + i, 0, 1, i < 2 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, i < 2 ? &im[i] : nullptr, i < 2 ? nullptr : &bu, nullptr};
        p.UpdateDescriptorSets(p.device, 3, w, 0, nullptr);
        const VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_WRITE_BIT}; p.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
        p.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.pipe[1]); p.CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.layout, 0, 1, &f->set, 0, nullptr);
        for (int i = 0; i < 2; ++i) if (k[i]) { struct { int32_t w, h; uint32_t first, columns, rows; float sx, sy; uint32_t what; float zero; } pc{int32_t(c.dw[i]), int32_t(c.dh[i]), uint32_t(c.at[1 + i] / 4), 0, 0, 0, 0, uint32_t(1 + i), 0}; p.CmdPushConstants(cmd, p.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc); p.CmdDispatch(cmd, (c.dw[i] + 7) / 8, (c.dh[i] + 7) / 8, 1); }
        for (Candidate* x : k) if (x) p.turn(cmd, *x, false);
    }
    const VkMemoryBarrier hb{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT}; p.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &hb, 0, nullptr, 0, nullptr);
}
Probe::Status Probe::status() {
    State& p = *s; std::lock_guard g(p.m); Status o;
    bool any = false, used = false, rests = false; for (const auto& [i, c] : p.all) { any |= p.shape(c); used |= c.locked && p.health[c.kind].weight > 0; rests |= p.health[c.kind].resting; if (c.locked && c.kind) o.motion_used = p.health[1].weight; }
    if (p.by_file()) { o.file = o.depth = o.motion = o.decided = true; o.word = p.clip.busy ? "recording a clip" : "in use"; o.motion_used = p.file.weight[1]; return o; }
    if (!p.ask) { o.decided = true; return o; }
    o.depth = p.found(0); o.motion = p.found(1);
    o.word = p.clip.busy ? "recording a clip" : !any ? "none" : used ? "in use" : rests ? "resting" : p.found(0) || p.found(1) ? "known" : p.known[0].empty() || p.known[1].empty() ? "learning" : "none"; o.decided = !p.known[0].empty() && !p.known[1].empty();
    for (int k = 0; k < 2; ++k) if (p.known[k].empty()) { const Need& n = need(); o.learned[k] = int(100 * std::min({1.0, p.learner[k].told / double(std::max(n.checks, 1u)), p.learner[k].seconds / std::max(n.seconds, 0.01)})); }
    o.cuts = int(std::min(p.cuts, need().cuts)); o.cuts_needed = int(need().cuts);
    return o;
}
void Probe::remember(const std::string& depth, const std::string& motion, const std::string& about, const std::string& note) {
    State& p = *s; std::lock_guard g(p.m); const auto whole = [](const std::string& v, const char* end) { return v == "none" || v == "unreliable" || (v.find(" u") != std::string::npos && v.find(end) != std::string::npos); };   // an older version's word is not a verdict
    const bool old = about.find(std::string(", probe ") + kProbe) == std::string::npos;   // "none" by an older version's tests is looked into again; what was found stays
    p.known[0] = whole(depth, " near") && !(old && depth == "none") ? depth : ""; p.known[1] = whole(motion, " way") && !(old && motion == "none") ? motion : ""; p.about = p.known[0].empty() && p.known[1].empty() ? "" : about; p.was_tired = !note.empty();   // a session without trouble leaves the word out of the file again
}
int Probe::file_word() const { if (!named()) return 0; State& p = *s; std::lock_guard g(p.m); return p.file.used ? 2 : p.played > kSilent ? 1 : 0; }
std::string Probe::note() { State& p = *s; std::lock_guard g(p.m); return p.note_; }
std::string Probe::about() { State& p = *s; std::lock_guard g(p.m); return p.about; }
void Probe::forget() {
    State& p = *s; std::lock_guard g(p.m); p.was_tired = p.tired = false; p.note_.clear();
    for (int k = 0; k < 2; ++k) { p.unlearn(k, "asked for"); p.again[k] = false; p.health[k].failures = 0; p.locks[k] = 0; } p.about.clear(); p.cuts = 0;
}
std::string Probe::remembered(int kind) { State& p = *s; std::lock_guard g(p.m); return p.known[kind].empty() ? p.before[kind] : p.known[kind]; }   // still what it was, should the player leave before it is learned again
void Probe::sent(bool ok) {
    State& p = *s; std::lock_guard g(p.m);
    if (p.lending) { p.lending = false; if (ok) p.taken.push_back(p.lent); }
    if (ClipFrame* f = p.clip.open) { p.clip.open = nullptr; f->at = ok ? ClipFrame::kSent : ClipFrame::kFree; if (ok) { ++p.clip.taken; if (!--p.clip.left) p.clip.wake.notify_one(); p.taken.push_back({f->fence, {f->used[0], f->used[1]}}); } }
    if (!p.open) return;
    Shot& x = *p.open; p.open = nullptr; x.at = ok ? Shot::kSent : Shot::kFree;
    if (!ok) { x.used[0] = x.used[1] = VK_NULL_HANDLE; if (x.dump) { p.DestroyBuffer(p.device, x.dump, nullptr); p.FreeMemory(p.device, x.dump_memory, nullptr); x.dump = VK_NULL_HANDLE; x.dump_memory = VK_NULL_HANDLE; p.burst = 0; } }
}
void Probe::done(VkFence f) {
    if (!on()) return;
    State& p = *s; { std::lock_guard g(p.m); for (VkFence& x : p.panel_used) if (x == f) x = VK_NULL_HANDLE; std::erase_if(p.taken, [&](const Taken& t) { return t.fence == f; }); for (ClipFrame& x : p.clip.ring) if (x.at == ClipFrame::kSent && x.fence == f) { x.at = ClipFrame::kWriting; p.clip.work.push_back(&x); p.clip.wake.notify_one(); } for (Shot& x : p.shots) if (x.at == Shot::kSent && x.fence == f) { x.at = Shot::kScoring; x.used[0] = x.used[1] = VK_NULL_HANDLE; p.work.push_back(&x); } }
    p.wake.notify_one();
}
void Probe::State::run() {
    std::unique_lock g(m);
    for (;;) {
        wake.wait(g, [&] { return quit || !work.empty(); });
        if (quit) return;
        Shot* x = work.front(); work.pop_front(); g.unlock();
        const auto t = Clock::now(); score(*x); if (x->dump) write(*x); const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t).count();
        g.lock(); cpu += ms; x->at = Shot::kFree;
    }
}
void Probe::State::score(Shot& x) {
    int w, h; Candidate c[2]; bool have[2] = {};
    { std::lock_guard g(m); w = gw; h = gh; for (int i = 0; i < 2; ++i) for (const auto& [im, k] : all) if (k.kind == Kind(i) && x.ids[i] == k.id && k.reads) { c[i] = k; have[i] = true; } }
    const std::vector<Cell> cells(x.cells, x.cells + size_t(w) * h);
    DepthScore d; MotionScore v; Explained ex; DepthMotion dm;
    if (have[1] && x.last && x.ours) ex = score_explained(cells, w, h);
    if (have[0]) d = score_depth(cells, w, h, typed(c[0].format));
    if (have[0] && !(c[0].locked && d.verdict(typed(c[0].format)) == Verdict::kPass)) {   // known and plainly itself: that is enough
        std::vector<Way> way(cells.size()); const bool theirs = ex.verdict() == Verdict::kPass; const float zero = c[1].format == VK_FORMAT_R16G16_UNORM ? 0.5f : 0.f;
        const float ux = (ex.unit == 0 ? 1.f : ex.unit == 1 ? .5f : 1.f / float(std::max(c[1].w, 1u))) * (ex.flip & 1 ? -1.f : 1.f), uy = (ex.unit == 0 ? 1.f : ex.unit == 1 ? .5f : 1.f / float(std::max(c[1].h, 1u))) * (ex.flip & 2 ? -1.f : 1.f);
        for (size_t i = 0; i < way.size(); ++i) { const Cell& a = cells[i]; way[i] = theirs ? Way{(a.vx - zero) * ux, (a.vy - zero) * uy, std::fabs(a.vx - zero) + std::fabs(a.vy - zero) > 1e-7f} : Way{a.mx, a.my, x.ours && a.sure > 0.6f}; }
        bool numbers = true; for (const Cell& a : cells) numbers &= std::isfinite(a.depth);
        bool stands = c[1].locked && ex.verdict() == Verdict::kUnsure; if (c[0].locked && !have[1]) { std::lock_guard g(m); for (const auto& [im, k] : all) stands |= k.kind == kMotion && k.locked; }   // the game's own motion is known and tells of none: what ours sees is a menu's
        if (numbers && !stands) dm = score_depth_motion(cells, way, w, h, float(w) / float(h), typed(c[0].format));
    }
    if (have[1] && x.ours && !c[1].locked) v = score_motion(cells, w, h, int(c[1].w), int(c[1].h), c[1].format == VK_FORMAT_R16G16_UNORM ? 0.5f : 0.f, x.net_w, x.net_h);
    std::lock_guard g(m); look(cells);
    for (int i = 0; i < 2; ++i) {
        if (!have[i]) continue;
        const auto f = std::find_if(all.begin(), all.end(), [&](const auto& k) { return k.second.id == x.ids[i]; }); if (f == all.end()) continue;
        Candidate& k = f->second; const bool alive = i ? v.alive || ex.scored : d.alive, scored = i ? ex.scored : d.scored || dm.moved;
        // depth: made of planes, and its steps lie on the picture's edges or the picture moves by it; in a fast scene only the second can be seen
        const bool turns = !i && d.alive && dm.moved && dm.parallax >= kParallaxLine && d.plane >= (typed(k.format) ? kPlaneTyped : kPlaneLine);
        const Verdict seen = i ? ex.verdict() : turns ? Verdict::kPass : !d.broken && dm.moved && dm.parallax >= kParallaxLine && d.verdict(typed(k.format)) == Verdict::kWrong ? Verdict::kMarginal : d.verdict(typed(k.format));   // an open field has no edges to go by
        // edges that do not fit say something only while the camera moves: a menu or a map over the game hides the scene whose depth is still there (RDR)
        const bool moves = dm.moved || ex.verdict() != Verdict::kUnsure;   // ex: enough of the picture moved to judge the motion by, whichever way that went
        const Verdict said = !i && !d.broken && !moves && (seen == Verdict::kWrong || seen == Verdict::kMarginal) ? Verdict::kUnsure : seen;
        const bool pass = said == Verdict::kPass; const auto now = Clock::now();
        if (i && ex.scored) { ++k.told; const float r = 1.f / float(std::min(k.told, 60u)); k.we_do += (ex.ours - k.we_do) * r; }
        if (!i && dm.moved) { ++k.moved; k.parallax += (dm.parallax - k.parallax) / float(std::min(k.moved, 60u)); }
        if (i && v.scored) k.agrees += (v.score - k.agrees) / float(std::min(k.scored + 1, 60u));   // the test before this one, beside it in the log until the games have been seen
        if (!alive) ++k.flat;
        if (i && v.alive) k.covered += (v.covered - k.covered) * 0.05f;
        if (k.locked) {
            if (said != Verdict::kUnsure) k.last = i ? ex.score : d.score;
            if (health[i].check(said, seconds())) { failed(i, "no better than chance"); continue; }
        }
        if (!alive && i) continue;   // no motion in a still picture is right
        if (!scored && (alive || k.locked)) continue;   // nothing to tell by
        ++k.scored; const float q = i ? ex.score : d.score; k.mean += (q - k.mean) / float(std::min(k.scored, 60u));
        if (!i && alive) { k.plane += (d.plane - k.plane) / float(std::min(k.scored, 60u)); k.lean += (d.lean - k.lean) / float(std::min(k.scored, 60u)); k.mid += (d.mid - k.mid) / float(std::min(k.scored, 60u)); k.low += (d.low - k.low) / float(std::min(k.scored, 60u)); k.high += (d.high - k.high) / float(std::min(k.scored, 60u)); k.distance += (float(d.distance) - k.distance) / float(std::min(k.scored, 60u)); }
        if (i && pass) { k.unit = ex.unit; k.flip = ex.flip; }
        if (pass) { k.failed = 0; ++k.above; } else { ++k.failed; k.above = k.above > 2 ? k.above - 2 : 0; }
        if (known[i].empty()) {   // learning: everything is watched, nothing is used
            const std::string name = describe(k); learner[i].add(name, said, q, seconds());
            if (said == Verdict::kPass) { Tally& t = learner[i].all[name]; if (i) ++t.votes[ex.unit * 4 + ex.flip]; else { const float r = 1.f / float(std::min(t.passed, 2000u)); t.mid += (d.mid - t.mid) * r; t.distance += (float(d.distance) - t.distance) * r; } }
            decide(i);
        }
    }
}
void Probe::State::write(Shot& x) {
    std::error_code ec; const fs::path to = fs::path(dump_to) / game_name(); fs::create_directories(to, ec);
    Candidate c[2]{}; { std::lock_guard g(m); for (const auto& [i, k] : all) if (k.id == x.ids[k.kind]) c[k.kind] = k; }
    char name[32]; std::snprintf(name, sizeof name, "set%02d_%d", x.set_no, x.part); const char* what[3] = {"picture", "depth", "motion"}; const char* at = x.dumped;
    for (int i = 0; i < 3; ++i) { if (x.sizes[i]) std::ofstream(to / (std::string(name) + "_" + what[i] + ".raw"), std::ios::binary).write(at, std::streamsize(x.sizes[i])); at += x.sizes[i]; }
    std::ofstream(to / (std::string(name) + ".txt")) << "frame " << x.shown << "\npicture " << screen.width << "x" << screen.height << " vkformat " << int(x.dump_format) << "\ndepth " << x.dw[0] << "x" << x.dh[0] << " float32 from " << name_of(c[0].format) << " near " << (c[0].lean > 0 ? "high" : "low") << " locked " << c[0].locked
        << "\nmotion " << x.dw[1] << "x" << x.dh[1] << " float32x2 from " << name_of(c[1].format) << " unit " << c[1].unit << " flip " << c[1].flip << " locked " << c[1].locked << "\n";
    DestroyBuffer(device, x.dump, nullptr); FreeMemory(device, x.dump_memory, nullptr); x.dump = VK_NULL_HANDLE; x.dump_memory = VK_NULL_HANDLE;
}
void Probe::State::line(bool last) {   // with `m`
    if (!log.is_open()) return;
    std::sort(times.begin(), times.end()); double sum = 0; for (const float t : times) sum += t;
    char b[256]; std::snprintf(b, sizeof b, "%s t=%.0f frames=%zu mean=%.3f p99=%.2f score_ms=%.2f", last ? "end" : "sec", std::chrono::duration<double>(Clock::now() - start).count(), times.size(), times.empty() ? 0 : sum / double(times.size()), times.empty() ? 0.f : times[(times.size() - 1) * 99 / 100], cpu);
    log << b;
    if (ask) for (int k = 0; k < 2; ++k) {
        int n = 0, use = 0; for (const auto& [i, c] : all) if (c.kind == k && shape(c)) { ++n; use += c.touched && c.touched + kIdle >= frame; }
        log << (k ? " | motion n=" : " | depth n=") << n << " locks=" << locks[k] << " lost=" << lost[k] << " gone=" << gone[k] << " live=" << use << " pushed=" << pushed[k];
        std::vector<const Candidate*> v; for (const auto& [i, c] : all) if (c.kind == k && shape(c)) v.push_back(&c);
        std::sort(v.begin(), v.end(), [](auto* a, auto* b) { return std::pair(a->locked, a->mean) > std::pair(b->locked, b->mean); });
        for (size_t i = 0; i < v.size() && i < 6; ++i) { const Candidate& c = *v[i];
            std::snprintf(b, sizeof b, " [#%u %s %ux%u%s%s%s score=%.2f n=%u flat=%u/%u", c.id, name_of(c.format), c.w, c.h, c.locked ? " LOCKED" : "", c.layout ? "" : " state?", c.cleared ? " cleared" : "", c.mean, c.scored, c.flat, c.reads); log << b;
            if (k) std::snprintf(b, sizeof b, " cover=%.2f unit=%d flip=%d ours=%.2f/%u agrees=%.2f]", c.covered, c.unit, c.flip, c.we_do, c.told, c.agrees); else std::snprintf(b, sizeof b, " plane=%.2f near=%s parallax=%.2f/%u]", c.plane, c.lean > 0 ? "high" : "low", c.parallax, c.moved);
            log << b; }
    }
    if (on() && shown_at + 2 >= frame && shown_at) { std::snprintf(b, sizeof b, " | in use depth=%.2f motion=%.2f used=%.0f%%/%.0f%%", health[0].weight, health[1].weight, 100 * used[0] / std::max(played, 0.01), 100 * used[1] / std::max(played, 0.01)); log << b; }
    if (g_file.load()) {
        const Named& f = file; std::snprintf(b, sizeof b, " | file %s call=%llu seen=%llu used=%llu without=%llu weight=%.2f/%.2f near=%s %g..%g far_from=%.2f", f.active ? "ACTIVE" : "silent", (unsigned long long)f.call, (unsigned long long)f.seen, (unsigned long long)f.used, (unsigned long long)f.without, f.weight[0], f.weight[1], f.near_end() ? "low" : "high", f.said.near_, f.said.far_, f.far_from()); log << b;
        for (int k = 0; k < 2; ++k) {   // and where the probe says otherwise
            const auto i = all.find(f.image[k]); if (!f.image[k] || i == all.end()) continue;
            const Candidate& c = i->second; const Candidate* held = nullptr; for (const auto& [im, x] : all) if (x.kind == k && x.locked) held = &x;
            log << (k ? " motion=#" : " depth=#") << c.id << " " << name_of(c.format) << " " << c.w << "x" << c.h; if (held) log << (held == &c ? " as the probe" : alike(*held, c) ? " the probe's pair" : " PROBE DIFFERS #" + std::to_string(held->id));
            if (!k) { if (held) { const float close = held->near_end == 0 ? held->high : 1 - held->low; std::snprintf(b, sizeof b, " near %s, far_from %.2f by the probe", held->near_end == f.near_end() ? "alike" : "DIFFERS", -std::log2(std::clamp(close, 1e-7f, 1.f)) + 3.5f); log << b; } continue; }
            float x, y; f.scale(c, x, y); std::snprintf(b, sizeof b, " scale %.6g,%.6g jitter %.3f,%.3f", x, y, f.said.jitter[0], f.said.jitter[1]); log << b;
            if (held) { const float px = (held->flip & 1 ? -1.f : 1.f) * (held->unit == 0 ? 1.f : held->unit == 1 ? .5f : 1.f / float(c.w)), py = (held->flip & 2 ? -1.f : 1.f) * (held->unit == 0 ? 1.f : held->unit == 1 ? .5f : 1.f / float(c.h)); std::snprintf(b, sizeof b, " by the probe %.6g,%.6g", px, py); log << b; }
        }
    }
    if (gpus) { std::snprintf(b, sizeof b, " | ours %.2f ms, edge guard %s, game motion %s", gpu / gpus, wanted[0] ? "on" : "off", wanted[1] ? "on" : "off"); log << b; }
    log << std::endl; times.clear(); cpu = gpu = 0; gpus = 0;
}
void Probe::presented() {
    State& p = *s; const auto now = Clock::now(); std::lock_guard g(p.m); ++p.frame;
    if (p.frame_at.time_since_epoch().count()) p.times.push_back(std::chrono::duration<float, std::milli>(now - p.frame_at).count());
    p.frame_at = now;
    if (now - p.line_at >= std::chrono::seconds(1)) { p.line_at = now; p.line(false); }
}
}  // namespace amdnr
