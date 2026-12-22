#include "menu.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <linux/input-event-codes.h>
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_vulkan.h"
#include "roboto_font.h"
#include "ui_frag_0.h"
#include "ui_frag_1.h"
#include "ui_frag_2.h"
#include "ui_frag_3.h"

namespace amdnr {
namespace {
constexpr ImU32 kSolid = IM_COL32(16, 18, 20, 255), kBack = IM_COL32(16, 18, 20, 246), kLine = IM_COL32(43, 47, 52, 255), kText = IM_COL32(233, 234, 236, 255),
                kMuted = IM_COL32(154, 160, 168, 255), kSoft = IM_COL32(180, 185, 192, 255), kOrange = IM_COL32(255, 88, 0, 255),
                kPill = IM_COL32(43, 26, 16, 255), kHover = IM_COL32(29, 32, 36, 255), kKey = IM_COL32(36, 40, 45, 255), kWarn = IM_COL32(255, 180, 80, 255);
constexpr float kMargin = 10.0f;   // from the screen's top and right edges, in its own pixels
const char* const kNames[5] = {"Fastest", "Fast", "Balanced", "High", "Native"};
const char* const kPages[6] = {"Picture", "Multi-Pass", "LSFG", "HDR", "Performance", "Hotkeys"};

ImGuiKey nav_key(int c) {
    switch (c) {
    case KEY_UP: return ImGuiKey_UpArrow; case KEY_DOWN: return ImGuiKey_DownArrow; case KEY_LEFT: return ImGuiKey_LeftArrow;
    case KEY_RIGHT: return ImGuiKey_RightArrow; case KEY_ENTER: case KEY_KPENTER: return ImGuiKey_Enter; case KEY_SPACE: return ImGuiKey_Space;
    default: return ImGuiKey_None;
    }
}
void text(ImU32 c, const char* t) { ImGui::PushStyleColor(ImGuiCol_Text, c); ImGui::TextUnformatted(t); ImGui::PopStyleColor(); }
void muted(const char* t, float px) {
    ImGui::PushFont(nullptr, px); ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
    ImGui::PushTextWrapPos(0.0f); ImGui::TextUnformatted(t); ImGui::PopTextWrapPos();
    ImGui::PopStyleColor(); ImGui::PopFont();
}
}  // namespace

// A pill: never narrower than its text plus padding, the text's own box centred in it.
static bool pill(const char* label, bool on, ImVec2 size, float k, ImU32 fill = 0) {
    const ImVec2 t = ImGui::CalcTextSize(label);
    size.x = std::max(size.x, t.x + 28 * k); size.y = std::max(size.y, t.y + 14 * k);
    size.x = std::ceil(size.x); size.y = std::ceil(size.y);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool hit = ImGui::InvisibleButton(label, size, ImGuiButtonFlags_EnableNav);
    const bool hot = ImGui::IsItemHovered() || ImGui::IsItemFocused();
    ImDrawList* d = ImGui::GetWindowDrawList();
    const ImVec2 q(p.x + size.x, p.y + size.y);
    d->AddRectFilled(p, q, on ? kPill : hot ? kHover : fill, 7 * k);
    d->AddRect(p, q, on ? kOrange : hot ? kSoft : kLine, 7 * k, std::max(1.0f, k));
    d->AddText(ImVec2(std::round(p.x + (size.x - t.x) * 0.5f), std::round(p.y + (size.y - t.y) * 0.5f)), on || hot ? IM_COL32_WHITE : kSoft, label);
    return hit;
}
// A row of pills filling the width; each gets its text's width and an equal part of what is left.
static int pills(const char* const* names, int n, int on, float k) {
    const float gap = 6 * k, room = ImGui::GetContentRegionAvail().x - gap * float(n - 1);
    float need = 0;
    for (int i = 0; i < n; ++i) need += ImGui::CalcTextSize(names[i]).x + 28 * k;
    const float extra = std::max(0.0f, (room - need) / float(n)), left = ImGui::GetCursorPosX();
    float at = 0;   // where this one ends, unrounded: the row ends exactly at the right edge
    int hit = -1;
    for (int i = 0; i < n; ++i) {
        if (i) ImGui::SameLine(0, gap);
        const float x0 = std::round(at); at += ImGui::CalcTextSize(names[i]).x + 28 * k + extra;
        ImGui::SetCursorPosX(left + x0);
        if (pill(names[i], i == on, ImVec2(std::floor(at) - x0, 38 * k), k)) hit = i;
        at += gap;
    }
    return hit;
}
static bool toggle(const char* id, bool* v, float k) {
    const ImVec2 p = ImGui::GetCursorScreenPos(), size(44 * k, 24 * k);
    const bool hit = ImGui::InvisibleButton(id, size, ImGuiButtonFlags_EnableNav);
    if (hit) *v = !*v;
    ImDrawList* d = ImGui::GetWindowDrawList();
    d->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), *v ? kOrange : kLine, size.y / 2);
    if (ImGui::IsItemFocused() || ImGui::IsItemHovered()) d->AddRect(p, ImVec2(p.x + size.x, p.y + size.y), kText, size.y / 2, std::max(1.0f, k));
    d->AddCircleFilled(ImVec2(*v ? p.x + size.x - 12 * k : p.x + 12 * k, p.y + 12 * k), 8.5f * k, IM_COL32_WHITE, 24);
    return hit;
}
static bool slider(const char* label, float* v, float lo, float hi, const char* format, float k, float column = 130) {
    ImGui::AlignTextToFramePadding(); text(kText, label);
    ImGui::SameLine(column * k);
    char value[32]; std::snprintf(value, sizeof value, format, *v);
    const float vw = 84 * k;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - vw);
    ImGui::PushID(label);
    const ImVec2 p = ImGui::GetCursorScreenPos(); const float w = ImGui::CalcItemWidth(), h = ImGui::GetFrameHeight(), grab = 18 * k;
    ImDrawList* d = ImGui::GetWindowDrawList();
    d->ChannelsSplit(2); d->ChannelsSetCurrent(1);
    const bool hit = ImGui::SliderFloat("##v", v, lo, hi, "", ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoInput);
    ImGui::PopID();
    // our own look over ImGui's: a thin track, filled up to a round grab
    d->ChannelsSetCurrent(1);
    const float t = (*v - lo) / (hi - lo), x = p.x + grab / 2 + t * (w - grab), y = p.y + h / 2, th = 3 * k;
    d->AddRectFilled(p, ImVec2(p.x + w, p.y + h), kSolid);
    d->AddRectFilled(ImVec2(p.x, y - th), ImVec2(p.x + w, y + th), kLine, th);
    if (t > 0) d->AddRectFilled(ImVec2(p.x, y - th), ImVec2(x, y + th), kOrange, th);
    const bool hot = ImGui::IsItemHovered() || ImGui::IsItemFocused() || ImGui::IsItemActive();
    d->AddCircleFilled(ImVec2(x, y), 9 * k, hot ? IM_COL32_WHITE : kText, 28);
    if (hot) d->AddCircle(ImVec2(x, y), 11.5f * k, kOrange, 28, 2 * k);
    d->ChannelsMerge();
    ImGui::SameLine(0, 0);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(value).x);
    text(kText, value);
    return hit;
}

Menu::~Menu() { shutdown(); if (context_) ImGui::DestroyContext(); }
void Menu::shutdown() { if (ready_) ImGui_ImplVulkan_Shutdown(); ready_ = false; }

bool Menu::prepare(const Device& d, VkFormat format, int space) {
    if (same(format, space)) return true;
    shutdown();
    if (!context_) {
        IMGUI_CHECKVERSION(); ImGui::CreateContext(); context_ = true;
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr; io.LogFilename = nullptr; io.BackendPlatformName = "amdnr";
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NoMouseCursorChange;
        io.ConfigNavCaptureKeyboard = true;
        ImFontConfig fc; fc.OversampleH = 2;
        io.Fonts->AddFontFromMemoryCompressedTTF(roboto_font_compressed_data, int(roboto_font_compressed_size), 18.0f, &fc);
    }
    static Device loader_device; loader_device = d;
    if (!ImGui_ImplVulkan_LoadFunctions(VK_API_VERSION_1_3, [](const char* n, void*) -> PFN_vkVoidFunction {
            // command buffers made below the loader need its dispatch data, or the layers under us crash on them
            if (!std::strcmp(n, "vkAllocateCommandBuffers"))
                return reinterpret_cast<PFN_vkVoidFunction>(+[](VkDevice h, const VkCommandBufferAllocateInfo* a, VkCommandBuffer* out) -> VkResult {
                    const auto f = reinterpret_cast<PFN_vkAllocateCommandBuffers>(loader_device.gdpa(h, "vkAllocateCommandBuffers"));
                    VkResult r = f(h, a, out);
                    for (uint32_t i = 0; r == VK_SUCCESS && i < a->commandBufferCount; ++i) r = loader_device.set_loader_data(h, out[i]);
                    return r; });
            const bool instance = !std::strncmp(n, "vkGetPhysicalDevice", 19) || !std::strncmp(n, "vkEnumerate", 11) || std::strstr(n, "Surface");
            return instance ? loader_device.gipa(loader_device.instance, n) : loader_device.gdpa(loader_device.device, n);
        })) return false;
    ImGui_ImplVulkan_InitInfo ii{};
    ii.ApiVersion = VK_API_VERSION_1_3; ii.Instance = d.instance; ii.PhysicalDevice = d.physical; ii.Device = d.device;
    ii.QueueFamily = d.family; ii.Queue = d.queue; ii.DescriptorPoolSize = 32; ii.MinImageCount = 2; ii.ImageCount = 8;
    ii.UseDynamicRendering = true; ii.MinAllocationSize = 1024 * 1024;
    static VkFormat color; color = format;
    auto& r = ii.PipelineInfoMain.PipelineRenderingCreateInfo;
    r = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO}; r.colorAttachmentCount = 1; r.pColorAttachmentFormats = &color;
    static const struct { const uint32_t* p; size_t n; } frag[4] = {{ui_frag_0, sizeof ui_frag_0}, {ui_frag_1, sizeof ui_frag_1}, {ui_frag_2, sizeof ui_frag_2}, {ui_frag_3, sizeof ui_frag_3}};
    auto& f = ii.CustomShaderFragCreateInfo;
    f.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO; f.pCode = frag[space].p; f.codeSize = frag[space].n;
    ready_ = ImGui_ImplVulkan_Init(&ii);
    format_ = format; space_ = space;
    return ready_;
}

void Menu::style(float k) {
    if (k == scale_) return;
    scale_ = k;
    ImGuiStyle& s = ImGui::GetStyle(); s = ImGuiStyle();
    s.FontSizeBase = std::round(18 * k);
    s.WindowPadding = ImVec2(20 * k, 0); s.WindowRounding = 12 * k; s.WindowBorderSize = std::max(1.0f, k);
    s.FramePadding = ImVec2(10 * k, 5 * k); s.FrameRounding = 7 * k; s.ItemSpacing = ImVec2(8 * k, 10 * k);
    s.GrabMinSize = 18 * k; s.GrabRounding = 9 * k; s.WindowMinSize = ImVec2(16, 16);
    const auto col = [&](ImGuiCol i, ImU32 c) { s.Colors[i] = ImGui::ColorConvertU32ToFloat4(c); };
    col(ImGuiCol_WindowBg, kBack); col(ImGuiCol_Border, kLine); col(ImGuiCol_Text, kText);
    col(ImGuiCol_FrameBg, kKey); col(ImGuiCol_FrameBgHovered, kLine); col(ImGuiCol_FrameBgActive, kLine);
    col(ImGuiCol_SliderGrab, kOrange); col(ImGuiCol_SliderGrabActive, IM_COL32(255, 130, 60, 255)); col(ImGuiCol_NavCursor, kSoft);
}
void Menu::flush(const Settings& s) {
    failed_save_ = false;
    if (save_game_) failed_save_ |= !s.save_game();
    if (save_keys_) failed_save_ |= !s.save_keys();
    if (save_fg_) {
        failed_save_ |= !lsfg().write(s);
        if (s.fg != fg_was_ && lsfg().paced()) repace_ = true;
        fg_was_ = s.fg;
    }
    save_game_ = save_keys_ = save_fg_ = false;
}
void Menu::changed(bool keys) { (keys ? save_keys_ : save_game_) = true; save_ = 0.4f; }

bool Menu::frame(const InputFrame& in, const MenuInfo& info, Settings& s, float dt) {
    ImGuiIO& io = ImGui::GetIO();
    if (!fg_seen_) { fg_seen_ = true; fg_was_ = s.fg; }
    dt = std::clamp(dt, 0.0005f, 0.25f);
    fps_ += (1.0f / dt - fps_) * std::min(1.0f, dt * 3.0f);
    if ((fps_age_ += dt) > 0.5f) { fps_age_ = 0; fps_shown_ = fps_; }   // a number that changes every frame smears in generated ones
    history_[head_] = info.running ? info.gpu_ms : 0.0f; head_ = (head_ + 1) % 120;
    for (const auto& [code, down] : in.keys) {
        if (down && bind_) {
            if (code != KEY_ESC && !key_name(code).empty()) {
                int& mine = bind_ == 1 ? s.key_menu : s.key_toggle; int& other = bind_ == 1 ? s.key_toggle : s.key_menu;
                if (code == other) other = mine;   // swap: the two are never the same key
                mine = code; changed(true);
            }
            bind_ = 0;
            continue;
        }
        if (down && code == s.key_menu) { open_ = !open_; cursor_ = false; bind_ = 0; compare = open_ ? compare : 0.0f; continue; }
        if (down && code == s.key_toggle) { s.on = !s.on; changed(); toast_ = open_ ? 0.0f : 2.0f; continue; }
        if (!open_) continue;
        if (down && code == KEY_RIGHTBRACE) page_ = (page_ + 1) % 6;
        else if (down && code == KEY_LEFTBRACE) page_ = (page_ + 5) % 6;
        else if (const ImGuiKey k = nav_key(code)) io.AddKeyEvent(k, down);
    }
    if (save_ > 0 && (save_ -= dt) <= 0) {
        flush(s);
    }
    toast_ = std::max(0.0f, toast_ - dt);
    if (!open_) { io.ClearInputKeys(); io.MouseDown[0] = false; }
    if (!open_ && toast_ <= 0) return false;

    const float W = float(info.extent.width), H = float(info.extent.height);
    // Sized for a 1200-row screen, but never wider or taller than this one has room for
    style(std::clamp(std::min(H / 1200.0f, (W - 2 * kMargin) / 640.0f), 0.55f, 3.0f));
    io.DisplaySize = ImVec2(W, H); io.DeltaTime = dt;
    if (open_ && !cursor_ && (in.dx != 0 || in.dy != 0)) { cursor_ = true; cx_ = W - 320 * scale_; cy_ = 160 * scale_; }
    if (cursor_) {
        cx_ = std::clamp(cx_ + in.dx * scale_ * 1.2f, 0.0f, W - 2); cy_ = std::clamp(cy_ + in.dy * scale_ * 1.2f, 0.0f, H - 2);
        io.AddMousePosEvent(cx_, cy_); io.AddMouseButtonEvent(0, in.left); if (in.wheel != 0) io.AddMouseWheelEvent(0, in.wheel);
    } else io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    io.MouseDrawCursor = open_ && cursor_;

    ImGui_ImplVulkan_NewFrame();
    ImGui::NewFrame();
    if (open_) window(info, s); else toast(s);
    ImGui::Render();
    return true;
}

void Menu::toast(const Settings& s) {
    const float k = scale_;
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x - kMargin, kMargin), ImGuiCond_Always, ImVec2(1, 0));
    ImGui::SetNextWindowBgAlpha(0.9f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16 * k, 11 * k));
    ImGui::Begin("toast", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
    const ImVec2 p = ImGui::GetCursorScreenPos(); const float h = ImGui::GetTextLineHeight();
    ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + 5 * k, p.y + h / 2), 5 * k, s.on ? kOrange : kMuted, 20);
    ImGui::Dummy(ImVec2(10 * k, h)); ImGui::SameLine();
    char t[64]; if (s.on) std::snprintf(t, sizeof t, "Neural rendering on, %s", kNames[s.quality]); else std::snprintf(t, sizeof t, "Neural rendering off");
    text(kText, t);
    ImGui::End(); ImGui::PopStyleVar();
}

void Menu::window(const MenuInfo& i, Settings& s) {
    const float k = scale_, small = 15 * k;
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x - kMargin, kMargin), ImGuiCond_Always, ImVec2(1, 0));
    const float full = std::round(620 * k);
    ImGui::SetNextWindowSize(ImVec2(full, 0));
    ImGui::Begin("menu", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize);
    if (ImGui::IsWindowAppearing()) ImGui::SetWindowFocus();
    ImDrawList* d = ImGui::GetWindowDrawList();
    const ImVec2 w = ImGui::GetWindowPos();
    const auto rule = [&] { const float y = ImGui::GetCursorScreenPos().y; d->AddLine(ImVec2(w.x, y), ImVec2(w.x + full, y), kLine, std::max(1.0f, k)); };
    const auto space = [&](float px) { ImGui::Dummy(ImVec2(0, std::max(0.0f, px * k - ImGui::GetStyle().ItemSpacing.y))); };

    // Header
    ImGui::SetCursorPosY(16 * k);
    {
        const ImVec2 p = ImGui::GetCursorScreenPos(); const float h = 24 * k, th = ImGui::GetTextLineHeight();
        d->AddCircleFilled(ImVec2(p.x + 5 * k, p.y + h / 2), 5 * k, s.on && i.running ? kOrange : kMuted, 20);
        ImGui::SetCursorPos(ImVec2(20 * k + 20 * k, 16 * k + (h - th) / 2)); text(IM_COL32_WHITE, "Neural rendering");
        ImGui::SameLine(0, 12 * k);
        std::string g = game_name(); if (g.size() > 26) g = g.substr(0, 25) + "…";
        text(kMuted, g.c_str());
        ImGui::SetCursorPos(ImVec2(full - 20 * k - 44 * k - 40 * k, 16 * k + (h - th) / 2)); text(kText, s.on ? "On" : "Off");
        ImGui::SetCursorPos(ImVec2(full - 20 * k - 44 * k, 16 * k));
        if (toggle("onoff", &s.on, k)) changed();
    }
    space(16); rule(); space(16);
    if (const int hit = pills(kPages, 6, page_, k); hit >= 0) page_ = hit;
    space(18);

    const float top = ImGui::GetCursorPosY();
    char line[160];
    if (page_ == 0) {
        text(kText, "Quality");
        ImGui::PushID("quality");
        if (const int hit = pills(kNames, 5, s.quality, k); hit >= 0 && hit != s.quality) { s.quality = hit; changed(); }
        ImGui::PopID();
        if (!i.problem.empty()) { ImGui::PushFont(nullptr, small); ImGui::PushTextWrapPos(0); text(kWarn, i.problem.c_str()); ImGui::PopTextWrapPos(); ImGui::PopFont(); }
        else {
            if (i.building) std::snprintf(line, sizeof line, i.running ? "Preparing %s, the game keeps running" : "Preparing %s", kNames[s.quality]);
            else if (!s.on) std::snprintf(line, sizeof line, "Off: you see the game's own picture");
            else std::snprintf(line, sizeof line, "Works at %u×%u, %.1f ms per frame", i.work_w, i.work_h, i.gpu_ms);
            muted(line, small);
        }
        space(8);
        float p = s.strength * 100;
        if (slider("Strength", &p, 0, 100, "%.0f%%", k)) { s.strength = std::round(p) / 100; changed(); }
        const auto row = [&](const char* name, const char* id, bool* v) {
            const float y = ImGui::GetCursorPosY(), h = 24 * k;
            ImGui::SetCursorPosY(y + (h - ImGui::GetTextLineHeight()) / 2); text(kText, name);
            ImGui::SetCursorPos(ImVec2(full - 20 * k - 44 * k, y));
            if (toggle(id, v, k)) changed();
        };
        row("Half per frame", "spread", &s.spread);
        row("Foveated", "foveated", &s.foveated);
        row("Steady lighting", "steady", &s.steady);
        p = compare * 100;
        if (slider("Compare", &p, 0, 100, p < 0.5f ? "Off" : "%.0f%%", k)) compare = std::round(p) / 100;
        muted("Compare shows the game's own picture left of the line.", small);
    } else if (page_ == 1) {
        static const char* const kPasses[3] = {"1", "2", "3"};
        const float col = 200;
        const float y0 = ImGui::GetCursorPosY();
        ImGui::SetCursorPosY(y0 + (38 * k - ImGui::GetTextLineHeight()) / 2); text(kText, "Passes");
        ImGui::SetCursorPos(ImVec2((col + 20) * k, y0));
        if (const int hit = pills(kPasses, 3, s.passes - 1, k); hit >= 0 && hit != s.passes - 1) { s.passes = hit + 1; changed(); }
        ImGui::BeginDisabled(s.passes == 1);
        const auto row = [&](const char* name, const char* id, bool* v) {
            const float y = ImGui::GetCursorPosY(), h = 24 * k;
            ImGui::SetCursorPosY(y + (h - ImGui::GetTextLineHeight()) / 2); text(kText, name);
            ImGui::SetCursorPos(ImVec2(full - 20 * k - 44 * k, y));
            if (toggle(id, v, k)) changed();
        };
        row("Multi-Pass Performance", "mpperf", &s.pass2_performance);
        float p = s.pass2_strength * 100;
        if (slider("Multi-Pass Strength", &p, 0, 100, "%.0f%%", k, col + 20)) { s.pass2_strength = std::round(p) / 100; changed(); }
        row("Keep first pass colours", "colours", &s.pass2_colours);
        ImGui::EndDisabled();
        if (i.building) std::snprintf(line, sizeof line, i.running ? "Preparing, the game keeps running" : "Preparing");
        else if (s.passes == 1) std::snprintf(line, sizeof line, "More passes add texture, light and shadow, and take more GPU time.");
        else if (!s.on || !i.running) std::snprintf(line, sizeof line, "Turn neural rendering on to see it.");
        else std::snprintf(line, sizeof line, s.passes == 2 ? "Pass 2 works at %u×%u. Both take %.1f ms per frame." : "Passes 2 and 3 work at %u×%u. All take %.1f ms per frame.", i.pass2_w, i.pass2_h, i.gpu_ms);
        muted(line, small);
    } else if (page_ == 2) {
        const std::string problem = lsfg().problem(); const bool can = problem.empty();
        const auto set = [&] { s.fg_own = true; save_fg_ = true; changed(); };
        const auto flip = [&](const char* name, const char* id, bool* v) {
            const float y = ImGui::GetCursorPosY(), h = 24 * k;
            ImGui::SetCursorPosY(y + (h - ImGui::GetTextLineHeight()) / 2); text(kText, name);
            ImGui::SetCursorPos(ImVec2(full - 20 * k - 44 * k, y));
            return toggle(id, v, k);
        };
        ImGui::BeginDisabled(!can);
        bool on = s.fg && can;
        if (flip("Frame generation", "fg", &on) && can) { s.fg = on; set(); }
        {
            static const char* const times[3] = {"2x", "3x", "4x"};
            const float y = ImGui::GetCursorPosY();
            ImGui::SetCursorPosY(y + (38 * k - ImGui::GetTextLineHeight()) / 2); text(kText, "Multiplier");
            ImGui::SetCursorPos(ImVec2(130 * k, y));
            if (const int hit = pills(times, 3, s.fg_multiplier - 2, k); hit >= 0 && hit != s.fg_multiplier - 2) { s.fg_multiplier = hit + 2; set(); }
        }
        float p = s.fg_flow * 100;
        if (slider("Flow scale", &p, 25, 100, "%.0f%%", k)) { s.fg_flow = std::round(p) / 100; set(); }
        if (flip("Performance mode", "fgperf", &s.fg_performance)) set();
        ImGui::EndDisabled();
        if (!can) { ImGui::PushFont(nullptr, small); ImGui::PushTextWrapPos(0); text(kWarn, problem.c_str()); ImGui::PopTextWrapPos(); ImGui::PopFont(); }
        else {
            if (save_fg_) std::snprintf(line, sizeof line, "Applying");
            else if (on) std::snprintf(line, sizeof line, "The game runs at %.0f fps, shown at up to %.0f", fps_shown_, fps_shown_ * float(s.fg_multiplier));
            else std::snprintf(line, sizeof line, "Lower flow scale and performance mode cost less GPU time.");
            muted(line, small);
            if (i.signal == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT) {   // lsfg-vk 2.0.0 clips it at 1.0, 80 nits
                ImGui::PushFont(nullptr, small); ImGui::PushTextWrapPos(0);
                text(kWarn, "This game uses scRGB HDR, and lsfg-vk cuts off its highlights. Choose HDR10 in the game if it has it.");
                ImGui::PopTextWrapPos(); ImGui::PopFont();
            }
        }
    } else if (page_ == 3) {
        ImGui::AlignTextToFramePadding(); text(kText, "Signal"); ImGui::SameLine(130 * k);
        text(kText, i.signal == VK_COLOR_SPACE_HDR10_ST2084_EXT ? "HDR10" : i.hdr ? "scRGB (HDR)" : "SDR");
        if (slider("Paper white", &s.paper_white, 80, 500, "%.0f nits", k)) { s.paper_white = std::round(s.paper_white); changed(); }
        muted(i.hdr ? "Set this to the same value as the game's own paper white or menu brightness." : "Used when the game runs in HDR. It switches by itself.", small);
    } else if (page_ == 4) {
        ImGui::AlignTextToFramePadding(); text(kText, "GPU time"); ImGui::SameLine(130 * k);
        std::snprintf(line, sizeof line, i.running && s.on ? "%.1f ms" : "Not running", i.gpu_ms); text(kText, line);
        std::snprintf(line, sizeof line, "%.0f frames per second", fps_shown_);
        ImGui::SameLine(); ImGui::SetCursorPosX(full - 20 * k - ImGui::CalcTextSize(line).x); text(kText, line);
        const float gw = full - 40 * k, gh = 74 * k; const ImVec2 p = ImGui::GetCursorScreenPos();
        float peak = 10; for (float v : history_) peak = std::max(peak, v * 1.15f);
        d->AddRectFilled(p, ImVec2(p.x + gw, p.y + gh), kKey, 7 * k);
        const float bar = gw / 120;
        for (int n = 0; n < 120; ++n) if (const float v = history_[(head_ + n) % 120]; v > 0)
            d->AddRectFilled(ImVec2(p.x + n * bar, p.y + gh - (gh - 6 * k) * v / peak), ImVec2(p.x + n * bar + std::max(1.0f, bar - 1), p.y + gh), kOrange);
        ImGui::Dummy(ImVec2(gw, gh));
        std::snprintf(line, sizeof line, "Network %.1f ms, enlargement %.1f, preparation %.1f, copies %.1f", i.split[2], i.split[3], i.split[1], i.split[0] + i.split[4]);
        muted(i.running && s.on ? line : "Turn neural rendering on to measure it.", small);
        muted("Every frame is processed.", small);
    } else {
        const auto row = [&](const char* name, int which, int key) {
            ImGui::PushID(which);
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 7 * k); text(kText, name); ImGui::SameLine();
            const std::string label = bind_ == which ? "Press a key" : key_name(key);
            const float bw = std::max(130 * k, ImGui::CalcTextSize(label.c_str()).x + 28 * k);
            ImGui::SetCursorPos(ImVec2(full - 20 * k - std::ceil(bw), ImGui::GetCursorPosY() - 7 * k));
            if (pill(label.c_str(), bind_ == which, ImVec2(bw, 36 * k), k, kKey)) bind_ = bind_ == which ? 0 : which;
            ImGui::PopID();
        };
        row("Open menu", 1, s.key_menu); row("On or off", 2, s.key_toggle);
        muted("Select a key to change it. Esc cancels. The game sees these keys too.", small);
    }
    // One height for all pages, so nothing jumps
    const float body = 214 * k, used = ImGui::GetCursorPosY() - top;
    if (used < body) ImGui::Dummy(ImVec2(0, body - used - ImGui::GetStyle().ItemSpacing.y));

    space(12); rule(); space(12);
    {
        const float y = ImGui::GetCursorPosY();
        ImGui::PushFont(nullptr, small);
        const float th = ImGui::GetTextLineHeight(), bh = 34 * k;
        ImGui::SetCursorPosY(y + (bh - th) / 2);
        text(failed_save_ ? kWarn : kMuted, failed_save_ ? "Couldn't save the settings" : save_ > 0 ? "Saving" : "Saved for this game");
        ImGui::SameLine(0, 0);
        const char* hint = "[ and ]: page   Arrows and Enter: change";
        const float bw = std::ceil(ImGui::CalcTextSize("Reset").x + 28 * k);
        ImGui::SetCursorPos(ImVec2(full - 20 * k - bw - 14 * k - ImGui::CalcTextSize(hint).x, y + (bh - th) / 2)); text(kMuted, hint);
        ImGui::SetCursorPos(ImVec2(full - 20 * k - bw, y));
        if (pill("Reset", false, ImVec2(bw, bh), k)) { const Settings def; if (page_ == 1) { s.passes = def.passes; s.pass2_performance = def.pass2_performance; s.pass2_strength = def.pass2_strength; s.pass2_colours = def.pass2_colours; } else if (page_ == 2) { s.fg_multiplier = def.fg_multiplier; s.fg_flow = def.fg_flow; s.fg_performance = def.fg_performance; s.fg_own = save_fg_ = true; } else { s.quality = def.quality; s.strength = def.strength; s.steady = def.steady; s.spread = def.spread; s.foveated = def.foveated; s.paper_white = def.paper_white; compare = 0; } changed(); }
        ImGui::PopFont();
    }
    space(12);
    ImGui::End();
}

void Menu::draw(VkCommandBuffer cmd) { ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmd); }
}  // namespace amdnr
