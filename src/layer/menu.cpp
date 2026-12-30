#include "menu.hpp"
#include "../env.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <linux/input-event-codes.h>
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_vulkan.h"
#include "pads.hpp"
#include "roboto_font.h"
#include "ui_frag_0.h"
#include "ui_frag_1.h"
#include "ui_frag_2.h"
#include "ui_frag_3.h"

namespace amdnr {
namespace {
// Neutral grays; one accent, AMD Radeon's red, only on what is switched on (toggles, sliders, the status dot).
constexpr ImU32 kSolid = IM_COL32(32, 32, 34, 255), kBack = IM_COL32(32, 32, 34, 246), kLine = IM_COL32(64, 64, 68, 255), kText = IM_COL32(240, 240, 241, 255),
                kMuted = IM_COL32(160, 160, 166, 255), kSoft = IM_COL32(196, 196, 201, 255), kAccent = IM_COL32(237, 28, 36, 255),
                kPill = IM_COL32(70, 70, 75, 255), kDim = IM_COL32(110, 110, 116, 255), kHover = IM_COL32(46, 46, 49, 255), kKey = IM_COL32(48, 48, 52, 255), kWarn = IM_COL32(255, 180, 80, 255),
                kBars = IM_COL32(150, 150, 156, 255);
constexpr float kMargin = 10.0f;   // from the screen's top and right edges, in its own pixels
const char* const kNames[5] = {"Native", "Quality", "Balanced", "Performance", "Ultra Performance"};
const char* const kPages[8] = {"Picture", "Look", "Multi-Pass", "LSFG", "HDR", "Limiter", "Performance", "Hotkeys"};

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
// What the item just made is for, shown beside it on hover or keyboard focus: the page itself stays free of sentences.
void tip(const char* t, float k) {
    if (!t || !ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) return;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12 * k, 9 * k)); ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 7 * k);
    ImGui::PushFont(nullptr, 15 * k);
    if (ImGui::BeginTooltip()) { ImGui::PushTextWrapPos(300 * k); text(kSoft, t); ImGui::PopTextWrapPos(); ImGui::EndTooltip(); }
    ImGui::PopFont(); ImGui::PopStyleVar(2);
}
// The controls as they are drawn, for the pad: it moves from row to row over exactly these, so none can be out of its reach.
struct Spot { ImGuiID id; ImRect r; bool slider; };
struct Walk {
    std::vector<Spot> spots;   // this frame's
    int move = 0;              // BTN_DPAD_* that counts in this frame
    float held = 0;            // for how long it has been held
    ImRect last;               // where the focus was: what is nearest gets it when that is gone
} walk_;
void spot(bool slider = false) {   // after each control
    const ImGuiContext& g = *ImGui::GetCurrentContext();
    if (!(g.LastItemData.ItemFlags & ImGuiItemFlags_Disabled)) walk_.spots.push_back({g.LastItemData.ID, g.LastItemData.Rect, slider});
}
}  // namespace

// A pill: never narrower than its text plus padding, the text's own box centred in it.
static bool pill(const char* label, bool on, ImVec2 size, float k, ImU32 fill = 0, float pad = 0) {   // pad: at each side, 0: the usual
    const ImVec2 t = ImGui::CalcTextSize(label);
    size.x = std::max(size.x, t.x + (pad > 0 ? pad * 2 - 1 : 28 * k)); size.y = std::max(size.y, t.y + 14 * k);
    size.x = std::ceil(size.x); size.y = std::ceil(size.y);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool hit = ImGui::InvisibleButton(label, size, ImGuiButtonFlags_EnableNav); spot();
    const bool hot = ImGui::IsItemHovered() || ImGui::IsItemFocused();
    ImDrawList* d = ImGui::GetWindowDrawList();
    const ImVec2 q(p.x + size.x, p.y + size.y);
    d->AddRectFilled(p, q, on ? kPill : hot ? kHover : fill, 7 * k);
    d->AddRect(p, q, hot ? kSoft : on ? kPill : kLine, 7 * k, std::max(1.0f, k));
    const bool off = ImGui::GetItemFlags() & ImGuiItemFlags_Disabled;
    d->AddText(ImVec2(std::round(p.x + (size.x - t.x) * 0.5f), std::round(p.y + (size.y - t.y) * 0.5f)), off ? kDim : on || hot ? IM_COL32_WHITE : kSoft, label);
    return hit;
}
// A row of pills filling the width; each gets its text's width and an equal part of what is left.
static int pills(const char* const* names, int n, int on, float k, const bool* live = nullptr, const char* const* tips = nullptr) {   // live: which can be chosen, all if null; tips: one each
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
        if (live) ImGui::BeginDisabled(!live[i]);
        if (pill(names[i], i == on, ImVec2(std::floor(at) - x0, 38 * k), k)) hit = i;
        if (live) ImGui::EndDisabled();
        if (tips) tip(tips[i], k);
        at += gap;
    }
    return hit;
}
// The qualities: equal pills on one line, the text small enough for the longest. On the smallest menus that would be unreadable, so
// the last one is "Ultra" there and its tooltip has the whole name.
static int quality_pills(const MenuInfo::Level* levels, int on, float k) {
    const bool brief = k < 0.7f; const float gap = 6 * k, w = (ImGui::GetContentRegionAvail().x - 4 * gap) / 5, left = ImGui::GetCursorPosX();
    float px = 15 * k, widest = 0; int hit = -1;
    ImGui::PushFont(nullptr, px);
    for (int i = 0; i < 5; ++i) widest = std::max(widest, ImGui::CalcTextSize(brief && i == 4 ? "Ultra" : kNames[i]).x);
    ImGui::PopFont();
    const float pad = 5 * k; if (widest > w - 2 * pad) px = std::floor(px * (w - 2 * pad) / widest * 4) / 4;
    for (int i = 0; i < 5; ++i) {
        if (i) ImGui::SameLine(0, 0);
        const float x0 = std::round(float(i) * (w + gap)); ImGui::SetCursorPosX(left + x0);
        ImGui::PushFont(nullptr, px);
        ImGui::BeginDisabled(!levels[i].offered);
        if (pill(brief && i == 4 ? "Ultra" : kNames[i], i == on, ImVec2(std::round(float(i) * (w + gap) + w) - x0, 38 * k), k, 0, pad)) hit = i;
        ImGui::EndDisabled();
        ImGui::PopFont();
        char t[64]; std::snprintf(t, sizeof t, "%s%s%u×%u", brief && i == 4 ? kNames[4] : "", brief && i == 4 ? "\n" : "", levels[i].w, levels[i].h);
        if (!levels[i].offered) tip("Too small for the Full network.", k); else if (levels[i].w) tip(t, k);
    }
    return hit;
}
// The pages: plain words on one line, the open one white with the accent under it.
static int tabs(const char* const* names, int n, int on, float k) {
    const float room = ImGui::GetContentRegionAvail().x, h = 40 * k, left = ImGui::GetCursorPosX();
    float need = 0;
    for (int i = 0; i < n; ++i) need += ImGui::CalcTextSize(names[i]).x;
    const float gap = (room - need) / float(n);   // each word gets an equal share of what is left
    float at = 0; int hit = -1;
    ImDrawList* d = ImGui::GetWindowDrawList();
    for (int i = 0; i < n; ++i) {
        const ImVec2 t = ImGui::CalcTextSize(names[i]); const float x0 = std::round(at); at += t.x + gap;
        if (i) ImGui::SameLine(0, 0);
        ImGui::SetCursorPosX(left + x0);
        const ImVec2 p = ImGui::GetCursorScreenPos(), size(std::round(at) - x0, h);
        if (ImGui::InvisibleButton(names[i], size, ImGuiButtonFlags_EnableNav)) hit = i;
        spot();
        const bool hot = ImGui::IsItemHovered() || ImGui::IsItemFocused();
        d->AddText(ImVec2(std::round(p.x + (size.x - t.x) * 0.5f), std::round(p.y + (h - t.y) * 0.5f)), i == on ? IM_COL32_WHITE : hot ? kText : kMuted, names[i]);
        if (i == on) d->AddRectFilled(ImVec2(std::round(p.x + (size.x - t.x) * 0.5f), p.y + h - std::round(2 * k)), ImVec2(std::round(p.x + (size.x + t.x) * 0.5f), p.y + h), kAccent);
    }
    return hit;
}
static bool toggle(const char* id, bool* v, float k) {
    const ImVec2 p = ImGui::GetCursorScreenPos(), size(44 * k, 24 * k);
    const bool hit = ImGui::InvisibleButton(id, size, ImGuiButtonFlags_EnableNav); spot();
    if (hit) *v = !*v;
    const bool off = ImGui::GetItemFlags() & ImGuiItemFlags_Disabled;   // greyed, as its name is
    ImDrawList* d = ImGui::GetWindowDrawList();
    d->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), off ? (*v ? kPill : kKey) : *v ? kAccent : kLine, size.y / 2);
    if (ImGui::IsItemFocused() || ImGui::IsItemHovered()) d->AddRect(p, ImVec2(p.x + size.x, p.y + size.y), kText, size.y / 2, std::max(1.0f, k));
    d->AddCircleFilled(ImVec2(*v ? p.x + size.x - 12 * k : p.x + 12 * k, p.y + 12 * k), 8.5f * k, off ? kMuted : *v ? IM_COL32_WHITE : kSoft, 24);
    return hit;
}
// A named switch on one line, as tall as a slider's line so every row of a page has the same rhythm.
static bool switch_row(const char* name, const char* id, bool* v, float full, float k, const char* what = nullptr) {
    const float y = ImGui::GetCursorPosY(), h = ImGui::GetFrameHeight();
    ImGui::SetCursorPosY(y + (h - ImGui::GetTextLineHeight()) / 2); text(kText, name);
    ImGui::SetCursorPos(ImVec2(full - 20 * k - 44 * k, y + (h - 24 * k) / 2));
    const bool hit = toggle(id, v, k);
    tip(what, k);
    ImGui::SetCursorPosY(y + h + ImGui::GetStyle().ItemSpacing.y);
    return hit;
}
static bool slider(const char* label, float* v, float lo, float hi, const char* format, float k, const char* what = nullptr, float step = 0) {
    ImGui::AlignTextToFramePadding(); text(kText, label);
    ImGui::SameLine(130 * k);
    char value[32]; std::snprintf(value, sizeof value, format, *v);
    const float vw = 84 * k;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - vw);
    ImGui::PushID(label);
    const ImVec2 p = ImGui::GetCursorScreenPos(); const float w = ImGui::CalcItemWidth(), h = ImGui::GetFrameHeight(), grab = 18 * k;
    ImDrawList* d = ImGui::GetWindowDrawList();
    d->ChannelsSplit(2); d->ChannelsSetCurrent(1);
    const float before = *v;
    bool hit = ImGui::SliderFloat("##v", v, lo, hi, "", ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoInput);
    // An arrow key moves ImGui's slider by a hundredth of its range: where every value counts, by one step instead
    if (hit && step > 0 && ImGui::GetCurrentContext()->ActiveIdSource == ImGuiInputSource_Keyboard) *v = std::clamp(before + (*v > before ? step : -step), lo, hi);
    spot(true);
    if (const int way = walk_.move == BTN_DPAD_LEFT ? -1 : walk_.move == BTN_DPAD_RIGHT ? 1 : 0; way && ImGui::IsItemFocused() && !(ImGui::GetItemFlags() & ImGuiItemFlags_Disabled)) {
        // A push is one step. Held for half a second it runs: the whole of it in two and a half seconds, whatever its steps
        const float one = step > 0 ? step : 1, many = walk_.held > 0.5f ? std::max(1.0f, std::round((hi - lo) / one / 50)) : 1;
        *v = std::clamp(std::round(before / one + float(way) * many) * one, lo, hi); hit = *v != before;
    }
    ImGui::PopID();
    tip(what, k);
    // our own look over ImGui's: a thin track, filled up to a round grab
    d->ChannelsSetCurrent(1);
    const float t = std::clamp((*v - lo) / (hi - lo), 0.0f, 1.0f), x = p.x + grab / 2 + t * (w - grab), y = p.y + h / 2, th = 3 * k;
    d->AddRectFilled(p, ImVec2(p.x + w, p.y + h), kSolid);
    d->AddRectFilled(ImVec2(p.x, y - th), ImVec2(p.x + w, y + th), kLine, th);
    if (t > 0) d->AddRectFilled(ImVec2(p.x, y - th), ImVec2(x, y + th), kAccent, th);
    const bool hot = ImGui::IsItemHovered() || ImGui::IsItemFocused() || ImGui::IsItemActive();
    d->AddCircleFilled(ImVec2(x, y), 9 * k, hot ? IM_COL32_WHITE : kText, 28);
    if (hot) d->AddCircle(ImVec2(x, y), 11.5f * k, kText, 28, 1.5f * k);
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
    col(ImGuiCol_SliderGrab, kAccent); col(ImGuiCol_SliderGrabActive, kAccent); col(ImGuiCol_NavCursor, 0);   /* walk() draws it */ col(ImGuiCol_PopupBg, kKey);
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
    if (s.auto_hdr != hdr_was_) { hdr_was_ = s.auto_hdr; repace_ = true; }
    save_game_ = save_keys_ = save_fg_ = false;
}
void Menu::changed(bool keys) { (keys ? save_keys_ : save_game_) = true; save_ = 0.4f; }

bool Menu::frame(const InputFrame& in, const MenuInfo& info, Settings& s, float dt) {
    ImGuiIO& io = ImGui::GetIO();
    if (!fg_seen_) { fg_seen_ = true; fg_was_ = s.fg; hdr_was_ = s.auto_hdr; }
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
        if (down) by_pad_ = false;
        if (down && code == s.key_menu) { open_ = !open_; cursor_ = false; bind_ = 0; advanced_ = tuning_ = false; compare = open_ ? compare : 0.0f; continue; }
        if (down && code == s.key_toggle) { s.on = !s.on; changed(); toast_ = open_ ? 0.0f : 2.0f; continue; }
        if (!open_) continue;
        if (down && !tuning_ && code == KEY_RIGHTBRACE) page_ = (page_ + 1) % 8;
        else if (down && !tuning_ && code == KEY_LEFTBRACE) page_ = (page_ + 7) % 8;
        else if (const ImGuiKey k = nav_key(code)) io.AddKeyEvent(k, down);
    }
    pad(in, s, dt);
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
    if (in.dx != 0 || in.dy != 0) by_pad_ = false;
    if (open_ && !cursor_ && (in.dx != 0 || in.dy != 0)) { cursor_ = true; cx_ = W - 320 * scale_; cy_ = 160 * scale_; }
    if (cursor_) {
        cx_ = std::clamp(cx_ + in.dx * scale_ * 1.2f, 0.0f, W - 2); cy_ = std::clamp(cy_ + in.dy * scale_ * 1.2f, 0.0f, H - 2);
        io.AddMousePosEvent(cx_, cy_); io.AddMouseButtonEvent(0, in.left); if (in.wheel != 0) io.AddMouseWheelEvent(0, in.wheel);
    } else io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    io.MouseDrawCursor = open_ && cursor_;

    ImGui_ImplVulkan_NewFrame();
    ImGui::NewFrame(); walk_.spots.clear();
    show = false;
    tuning_ = tuning_ && open_ && info.hdr; if (tuning_) calibrate(info, s); else if (open_) window(info, s); else toast(info, s);
    ImGui::Render();
    return true;
}

// The pad: what its buttons do. LB, RB, B and binding act at once; a direction is left for the controls (slider(), walk()), and A is ImGui's Space, which can be held (Show).
void Menu::pad(const InputFrame& in, Settings& s, float dt) {
    ImGuiIO& io = ImGui::GetIO();
    const auto set_open = [&](bool v) { open_ = v; cursor_ = false; bind_ = 0; advanced_ = tuning_ = false; dir_ = 0; if (!v) compare = 0.0f; else { by_pad_ = enter_ = true; stale_ = down_; } };
    for (const auto& [code, down] : in.pad) {
        if (code == kPadOpen) { if (down) set_open(!open_); continue; }
        if (down) down_.insert(code); else { down_.erase(code); if (stale_.erase(code)) continue; }
        if (!down) { if (code == dir_) dir_ = 0; if (code == BTN_SOUTH) io.AddKeyEvent(ImGuiKey_Space, false); continue; }
        if (open_) { by_pad_ = true; cursor_ = false; }
        if (bind_) {
            if (!key_name(code).empty()) {
                int& mine = bind_ == 1 ? s.key_menu : s.key_toggle; int& other = bind_ == 1 ? s.key_toggle : s.key_menu;
                if (code == other) other = mine;
                mine = code; changed(true); bind_ = 0;
            } else if (code == BTN_EAST) bind_ = 0;
            continue;
        }
        if (code == s.key_menu) { set_open(!open_); continue; }
        if (code == s.key_toggle) { s.on = !s.on; changed(); toast_ = open_ ? 0.0f : 2.0f; continue; }
        if (!open_) continue;
        const ImGuiContext& g = *ImGui::GetCurrentContext();
        switch (code) {
        case BTN_TL: case BTN_TR: if (!tuning_) { page_ = (page_ + (code == BTN_TR ? 1 : 7)) % 8; enter_ = true; } break;
        case BTN_DPAD_LEFT: case BTN_DPAD_RIGHT: case BTN_DPAD_UP: case BTN_DPAD_DOWN: dir_ = code; dir_t_ = dir_next_ = 0; break;
        case BTN_SOUTH: { bool slide = false; for (const Spot& x : walk_.spots) slide |= x.slider && x.id == g.NavId; if (!slide) io.AddKeyEvent(ImGuiKey_Space, true); break; }   // a slider has nothing to press
        case BTN_EAST:
            if (g.ActiveId && g.ActiveIdSource == ImGuiInputSource_Keyboard) ImGui::ClearActiveID();   // a slider in hand
            else if (tuning_) tuning_ = false;
            else if (page_ == 1 && advanced_) advanced_ = false;
            else set_open(false);
            break;
        default: break;
        }
    }
    walk_.move = 0;
    if (!open_) { dir_ = 0; return; }
    if (!dir_) return;
    if (dir_t_ >= dir_next_) { walk_.move = dir_; walk_.held = dir_t_; dir_next_ = dir_t_ < 0.35f ? 0.35f : dir_t_ + (dir_t_ > 0.5f && (dir_ == BTN_DPAD_LEFT || dir_ == BTN_DPAD_RIGHT) ? 0.05f : 0.12f); }
    dir_t_ += dt;
}

void Menu::walk() {
    ImGuiContext& g = *ImGui::GetCurrentContext(); const std::vector<Spot>& all = walk_.spots; if (all.empty()) return;
    int at = -1; for (size_t n = 0; n < all.size(); ++n) if (all[n].id == g.NavId) at = int(n);
    const auto beside = [](const Spot& a, const Spot& b) { return a.r.Min.y < b.r.GetCenter().y && a.r.Max.y > b.r.GetCenter().y; };   // on one row
    const auto apart = [](ImVec2 a, ImVec2 b) { return (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y); };
    int to = -1;
    if (by_pad_) {
        if (back_to_ && !tuning_) { for (size_t n = 0; n < all.size(); ++n) if (all[n].id == back_to_) to = int(n); back_to_ = 0; enter_ = false; }
        if (to < 0 && enter_) to = tuning_ ? 0 : std::min(9, int(all.size()) - 1);   // after the switch and the eight pages
        else if (to < 0 && at < 0) { float best = FLT_MAX; for (size_t n = 0; n < all.size(); ++n) if (const float d = apart(all[n].r.GetCenter(), walk_.last.GetCenter()); d < best) { best = d; to = int(n); } }
        else if (to < 0 && walk_.move == BTN_DPAD_LEFT) { if (at > 0 && !all[size_t(at)].slider && beside(all[size_t(at) - 1], all[size_t(at)])) to = at - 1; }
        else if (to < 0 && walk_.move == BTN_DPAD_RIGHT) { if (at + 1 < int(all.size()) && !all[size_t(at)].slider && beside(all[size_t(at) + 1], all[size_t(at)])) to = at + 1; }
        else if (to < 0 && walk_.move) {   // the next row up or down, and on it what is closest
            const Spot& from = all[size_t(at)]; const float way = walk_.move == BTN_DPAD_DOWN ? 1.0f : -1.0f; float row = FLT_MAX, best = FLT_MAX;
            for (const Spot& x : all) if (!beside(x, from)) if (const float d = way * (x.r.GetCenter().y - from.r.GetCenter().y); d > 0 && d < row) row = d;
            for (size_t n = 0; n < all.size(); ++n) if (!beside(all[n], from) && std::fabs(way * (all[n].r.GetCenter().y - from.r.GetCenter().y) - row) < 6 * scale_)
                if (const float d = std::max({0.0f, all[n].r.Min.x - from.r.GetCenter().x, from.r.GetCenter().x - all[n].r.Max.x}); d < best) { best = d; to = int(n); }
        }
    }
    enter_ = false;
    if (to >= 0 && to != at) {
        g.NavInitRequest = false; g.NavInitResult.ID = 0;   // ImGui's own first choice in a window that has just opened
        ImGui::SetNavID(all[size_t(to)].id, ImGuiNavLayer_Main, g.CurrentFocusScopeId, ImGui::WindowRectAbsToRel(g.CurrentWindow, all[size_t(to)].r)); at = to;
    }
    if (by_pad_) ImGui::SetNavCursorVisibleAfterMove();
    static const bool told = own_env("TEST_PAD") != nullptr;   // for tests/pad.sh: which control of how many has the focus
    if (told) std::fprintf(stderr, "pad: page %d%s%s control %d of %zu%s\n", page_, advanced_ && page_ == 1 ? "a" : "", tuning_ ? "c" : "", at, all.size(), show ? " show" : "");
    if (at < 0 || !g.NavCursorVisible || g.NavWindow != g.CurrentWindow) return;
    // The mark, the same on every control: a line round it, and one at the row's start
    const ImRect& r = all[size_t(at)].r; walk_.last = r; ImDrawList* d = ImGui::GetWindowDrawList(); const float k = scale_, x = ImGui::GetWindowPos().x, by = 3 * k;
    d->AddRect(ImVec2(r.Min.x - by, r.Min.y - by), ImVec2(r.Max.x + by, r.Max.y + by), IM_COL32_WHITE, 9 * k, std::max(1.0f, 1.5f * k));
    d->AddRectFilled(ImVec2(x + 7 * k, r.Min.y), ImVec2(x + 10 * k, r.Max.y), IM_COL32_WHITE, 1.5f * k);
}

void Menu::toast(const MenuInfo& i, const Settings& s) {
    const float k = scale_;
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x - kMargin, kMargin), ImGuiCond_Always, ImVec2(1, 0));
    ImGui::SetNextWindowBgAlpha(0.9f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16 * k, 11 * k));
    ImGui::Begin("toast", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
    const ImVec2 p = ImGui::GetCursorScreenPos(); const float h = ImGui::GetTextLineHeight();
    ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + 5 * k, p.y + h / 2), 5 * k, s.on ? kAccent : kMuted, 20);
    ImGui::Dummy(ImVec2(10 * k, h)); ImGui::SameLine();
    char t[64]; if (s.on) std::snprintf(t, sizeof t, "Neural rendering on, %s", kNames[i.levels[s.quality].offered ? s.quality : 3]); else std::snprintf(t, sizeof t, "Neural rendering off");
    text(kText, t);
    ImGui::End(); ImGui::PopStyleVar();
}

// Peak and paper white by eye: a white box on black, or a page of text beside mid grey (18 %), over the whole game. The game runs on
// underneath as it was, and the values are the page's own only once Done is pressed; the menu key leaves without them.
void Menu::calibrate(const MenuInfo& i, Settings& s) {
    const float k = scale_, W = ImGui::GetIO().DisplaySize.x, H = ImGui::GetIO().DisplaySize.y, full = std::round(620 * k); peaked_ = i.expanding; white_ |= !peaked_;   // a game's own HDR has its own peak
    ImGui::SetNextWindowPos(ImVec2(W / 2, H - kMargin), ImGuiCond_Always, ImVec2(0.5f, 1)); ImGui::SetNextWindowSize(ImVec2(full, 0)); ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20 * k, 16 * k));
    ImGui::Begin("calibrate", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize);
    if (ImGui::IsWindowAppearing()) ImGui::SetWindowFocus();
    const auto at = [](const char* label) { ImGui::PushID(label); const ImGuiID id = ImGui::GetID("##v"); ImGui::PopID(); return ImGui::GetCurrentContext()->NavId == id || ImGui::GetCurrentContext()->ActiveId == id; };
    if (peaked_) { if (slider("Peak", &try_peak_, 300, 2000, "%.0f nits", k, "Raise it until the box stops getting brighter.", 10)) { try_peak_ = std::round(try_peak_ / 10) * 10; white_ = false; } if (at("Peak")) white_ = false; }
    if (slider("Paper white", &try_white_, 80, 500, "%.0f nits", k, "Set it to where the page is comfortable to read.", 5)) { try_white_ = std::round(try_white_); white_ = true; }
    if (at("Paper white")) white_ = true;
    ImGui::SetCursorPosX(full - 120 * k);
    if (pill("Done", true, ImVec2(100 * k, 36 * k), k)) {
        tuning_ = false; s.paper_white = try_white_; if (peaked_) { s.peak = try_peak_; s.desktop_light = false; } changed();
    }
    if (tuning_) walk();
    ImGui::End(); ImGui::PopStyleVar();
    if (!tuning_) return;   // the game's picture again, from this frame on
    ImDrawList* d = ImGui::GetBackgroundDrawList();
    const auto light = [&](float x0, float y0, float x1, float y1, double nits) {
        const double p = std::pow(nits / 10000, 2610. / 16384), code = std::round(1023 * std::pow((3424. / 4096 + 2413. / 128 * p) / (1 + 2392. / 128 * p), 2523. / 32));
        const ImVec2 uv(float(-1 - (space_ == 2 ? code : nits)), 0); d->PrimReserve(6, 4); d->PrimRectUV(ImVec2(x0, y0), ImVec2(x1, y1), uv, uv, IM_COL32_WHITE); };   // ui.frag
    if (!white_) { const float side = std::round(H / 3), x = std::round((W - side) / 2), y = std::round(H / 6); light(0, 0, W, H, 0); light(x, y, x + side, y + side, try_peak_); return; }
    const float half = std::round(W / 2); light(0, 0, half, H, try_white_); light(half, 0, W, H, 0.18 * try_white_);
    float y = H / 12; for (const float px : {40.0f, 28.0f, 20.0f, 16.0f}) for (int n = 0; n < 3; ++n, y += px * 1.5f * k) d->AddText(ImGui::GetFont(), px * k, ImVec2(W / 16, y), IM_COL32_BLACK, "The quick brown fox jumps over the lazy dog");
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
        d->AddCircleFilled(ImVec2(p.x + 5 * k, p.y + h / 2), 5 * k, s.on && i.running ? kAccent : kMuted, 20);
        ImGui::SetCursorPos(ImVec2(20 * k + 20 * k, 16 * k + (h - th) / 2)); text(IM_COL32_WHITE, "Neural rendering");
        ImGui::SameLine(0, 12 * k);
        std::string g = game_name(); if (g.size() > 26) g = g.substr(0, 25) + "…";
        text(kMuted, g.c_str());
        ImGui::SetCursorPos(ImVec2(full - 20 * k - 44 * k, 16 * k));
        if (toggle("onoff", &s.on, k)) changed();
    }
    space(10);
    { const float y = ImGui::GetCursorScreenPos().y + 40 * k; d->AddLine(ImVec2(w.x, y), ImVec2(w.x + full, y), kLine, std::max(1.0f, k)); }
    if (const int hit = tabs(kPages, 8, page_, k); hit >= 0) page_ = hit;
    space(20);

    const float top = ImGui::GetCursorPosY();
    char line[160];
    const float top_fps = i.refresh > 0 ? std::round(i.refresh) : 240;   // more than the display shows is no use
    if (page_ == 0) {
        text(kText, "Quality"); const int level = i.levels[s.quality].offered ? s.quality : 3;   // the one that runs
        ImGui::PushID("quality");
        if (const int hit = quality_pills(i.levels, level, k); hit >= 0 && hit != level) { s.quality = hit; changed(); }
        ImGui::PopID();
        if (!i.problem.empty()) { ImGui::PushFont(nullptr, small); ImGui::PushTextWrapPos(0); text(kWarn, i.problem.c_str()); ImGui::PopTextWrapPos(); ImGui::PopFont(); }
        else {
            if (i.building) std::snprintf(line, sizeof line, "Preparing %s", kNames[level]);
            else if (!s.on) std::snprintf(line, sizeof line, "Off");
            else std::snprintf(line, sizeof line, "%s%u×%u  ·  %.1f ms", i.full ? "Full network  ·  " : "", i.work_w, i.work_h, i.gpu_ms);
            muted(line, small);
        }
        space(8);
        {
            static const char* const kShares[4] = {"All", "1/2", "1/3", "1/4"};
            const char* const kTips[4] = {"The whole network runs each frame.", "Half the network runs each frame. Nearly halves the cost.", "Best from about 60 fps. Moving edges are cleaner with the game's motion data.",
                                          "Best from about 120 fps. Moving edges are cleaner with the game's motion data."};
            const float y0 = ImGui::GetCursorPosY();
            ImGui::SetCursorPosY(y0 + (38 * k - ImGui::GetTextLineHeight()) / 2); text(kText, "Per frame");
            ImGui::SetCursorPos(ImVec2(130 * k, y0));
            if (const int hit = pills(kShares, 4, i.spread - 1, k, nullptr, kTips); hit >= 0 && hit != i.spread - 1) { s.spread = hit + 1; changed(); }
        }
        ImGui::BeginDisabled(!i.levels[s.quality].fovea);
        if (switch_row("Foveated", "foveated", &s.foveated, full, k, "Full detail in the middle, a little coarser towards the edges.")) changed();
        ImGui::EndDisabled();
        if (switch_row("Steady lighting", "steady", &s.steady, full, k, "Keeps the network's light from flickering.")) changed();
        {
            static const char* const kKeep[3] = {"Off", "Text", "All"}; static const char* const kWhat[3] = {"The network works on everything.", "Keeps the game's own text and menus, from the first frame.", "Text and menus, and maps and bars once you move."};
            const float y0 = ImGui::GetCursorPosY(); ImGui::PushID("hud"); ImGui::SetCursorPosY(y0 + (38 * k - ImGui::GetTextLineHeight()) / 2); text(kText, "Protect HUD"); ImGui::SetCursorPos(ImVec2(130 * k, y0));
            if (const int hit = pills(kKeep, 3, s.hud, k, nullptr, kWhat); hit >= 0 && hit != s.hud) { s.hud = hit; changed(); }
            ImGui::PopID();
        }
        float p = compare * 100;
        if (slider("Compare", &p, 0, 100, p < 0.5f ? "Off" : "%.0f%%", k, "A line across the screen: the game's own picture on its left.")) compare = std::round(p) / 100;
    } else if (page_ == 1) {
        static const char* const kStyles[3] = {"Standard", "Natural", "Cinematic"};
        static const char* const kAbout[3] = {"The network's own look.", "Softer contrast. Detail starts at 60% to stay steady.", "The network's film-like grade."};
        const bool found = i.game_data && (i.depth || i.motion || i.data_decided), learning = i.game_data && !found && !std::strcmp(i.data_word, "learning");
        if (!found) advanced_ = false;   // lost while playing: the usual rows
        const float head = ImGui::GetCursorPosY();
        text(kText, advanced_ ? " " : "Style");
        if (i.game_data) {   // the corner of that line
            const float below = ImGui::GetCursorPosY(); ImGui::PushFont(nullptr, small);
            const char* const what = found && (i.depth || i.motion || advanced_) ? "Advanced" : learning ? "Learning" : "No game data"; const float tw = ImGui::CalcTextSize(what).x, th = ImGui::GetTextLineHeight();
            if (found) {
                const float bw = std::ceil(tw + 28 * k), bh = std::ceil(th + 14 * k);
                ImGui::SetCursorPos(ImVec2(full - 20 * k - bw, head - std::round((bh - ImGui::GetFontSize()) / 2)));
                ImGui::PushID("view"); if (pill(what, advanced_, ImVec2(bw, bh), k)) advanced_ = !advanced_; ImGui::PopID();
            } else {
                ImGui::SetCursorPos(ImVec2(full - 20 * k - tw, head)); text(kMuted, what);
                tip(learning ? "Watching this game for its depth and motion, over a few minutes of play. Nothing is changed meanwhile." : "This game's depth and motion were not found. Everything else works as usual.", k);
            }
            ImGui::PopFont(); ImGui::SetCursorPosY(below);
        }
        if (advanced_) {
            space(8);
            ImGui::BeginDisabled(!i.carried);
            if (float p = s.edge_guard * 100; i.depth && slider("Edge guard", &p, 0, 100, "%.0f%%", k, "Fills places that have just come into view with light from the same distance. Costs about 0.1 ms.", 5)) { s.edge_guard = std::round(p / 5) / 20; changed(); }
            if (float p = s.sky * 100; i.depth && slider("Sky", &p, 0, 100, "%.0f%%", k, "How much of the network's change reaches the sky.", 5)) { s.sky = std::round(p / 5) / 20; changed(); }
            if (float p = s.distance * 100; i.depth && slider("Distance", &p, 0, 100, "%.0f%%", k, "How much reaches far-off detail. Lower steadies distant foliage and fences.", 5)) { s.distance = std::round(p / 5) / 20; changed(); }
            if (float p = s.subject * 100; i.depth && slider("Subject", &p, 100, 150, "%.0f%%", k, "More of the network's change on what is closest to the camera.", 5)) { s.subject = std::round(p / 5) / 20; changed(); }
            if (i.motion && switch_row("Game motion", "gamemotion", &s.game_motion, full, k, "Follows the game's own motion in place of the overlay's estimate.")) changed();
            ImGui::EndDisabled();
            if (!i.carried) muted("Needs Steady lighting, or less than All per frame.", small);
            {
                const float y = ImGui::GetCursorPosY(); ImGui::SetCursorPosY(y + (38 * k - ImGui::GetTextLineHeight()) / 2); text(kText, "Game data");
                if (i.data_decided) {
                    ImGui::SetCursorPos(ImVec2(full - 20 * k - 248 * k, y)); if (pill(sure_ ? "Forget it?" : "Search again", sure_, ImVec2(140 * k, 36 * k), k, kKey)) { search_ = sure_; sure_ = !sure_; }
                    else if (sure_ && !ImGui::IsItemHovered()) sure_ = false;   // one press asks, the second does it
                    tip("Press twice. Forgets what was found in this game and learns it anew, over a few minutes of play. For after a game's update.", k);
                }
                ImGui::SetCursorPos(ImVec2(full - 20 * k - 100 * k, y)); pill("Show", false, ImVec2(100 * k, 36 * k), k, kKey); show = ImGui::IsItemActive();
                tip("Hold to see what was found: depth on the left, near is bright; motion on the right, its direction as colour.", k);
            }
        } else {
        if (i.game_data) space(9);   // room under the corner's button; the page stays as high as the others
        ImGui::PushID("style");
        if (const int hit = pills(kStyles, 3, s.style, k); hit >= 0 && hit != s.style) {
            for (float* v : {&s.detail, &s.skin}) if (std::fabs(*v - kStyleDetail[s.style]) < 0.01f) *v = kStyleDetail[hit];   // not one of the player's own
            s.style = hit; changed();
        }
        ImGui::PopID();
        muted(kAbout[s.style], small);
        space(i.game_data ? 2 : 8);
        const auto percent = [&](const char* name, float* v, float top, const char* what) {
            float p = *v * 100;
            if (slider(name, &p, 0, top, "%.0f%%", k, what, 5)) { *v = std::round(p / 5) / 20; changed(); }
        };
        if (float p = s.strength * 100; slider("Strength", &p, 0, 100, "%.0f%%", k, "How much of the network's change is shown. Costs nothing.")) { s.strength = std::round(p) / 100; changed(); }
        percent("Light", &s.light, 200, "How strongly the network relights the picture.");
        percent("Scenery detail", &s.detail, 100, "The network's fine texture on everything but skin. Lower is steadier in motion.");   // above 100 % it takes the lighting away again
        percent("Skin detail", &s.skin, 100, "Its fine texture on faces, arms and hands, which it finds itself.");
        percent("Colour", &s.colour, 100, "0% keeps the game's own colours and takes only light and detail.");
        percent("Sharpen", &s.sharpen, 100 * Settings::kMaxSharpen, "Sharpens what the network adds. The game's own picture stays as it is.");
        percent("Grain", &s.grain, 100, "Fine grain over the network's change. Hides flicker at small sizes.");
        if (switch_row("Highlights", "lights", &s.keep_lights, full, k, "Keeps the game's own colour in bright lights.")) changed();
        }
    } else if (page_ == 2) {
        static const char* const kPasses[3] = {"1", "2", "3"};
        const float y0 = ImGui::GetCursorPosY();
        ImGui::SetCursorPosY(y0 + (38 * k - ImGui::GetTextLineHeight()) / 2); text(kText, "Passes");
        ImGui::SetCursorPos(ImVec2(130 * k, y0));
        if (const int hit = pills(kPasses, 3, s.passes - 1, k); hit >= 0 && hit != s.passes - 1) { s.passes = hit + 1; changed(); }
        tip("The network runs again on its own answer: more texture, light and shadow, for more GPU time.", k);
        ImGui::BeginDisabled(s.passes == 1);
        float p = s.pass2_strength * 100;
        if (slider("Strength", &p, 0, 100, "%.0f%%", k, "How much of what the further passes add is shown. Costs nothing.")) { s.pass2_strength = std::round(p) / 100; changed(); }
        if (switch_row("Performance", "mpperf", &s.pass2_performance, full, k, "Runs the further passes at about half the pixels. A little of what they add is lost.")) changed();
        if (switch_row("Keep colours", "colours", &s.pass2_colours, full, k, "Takes only light, shadow and texture from the further passes. Off, they wash warm light out.")) changed();
        ImGui::EndDisabled();
        if (i.building) std::snprintf(line, sizeof line, "Preparing");
        else if (s.passes == 1) line[0] = 0;
        else if (!s.on || !i.running) std::snprintf(line, sizeof line, "Off");
        else std::snprintf(line, sizeof line, "%u×%u  ·  %.1f ms", i.pass2_w, i.pass2_h, i.gpu_ms);
        if (line[0]) muted(line, small);
    } else if (page_ == 3) {
        const std::string problem = lsfg().problem(); const bool can = problem.empty();
        const auto set = [&] { s.fg_own = true; save_fg_ = true; changed(); };
        const auto flip = [&](const char* name, const char* id, bool* v, const char* what = nullptr) { return switch_row(name, id, v, full, k, what); };
        ImGui::BeginDisabled(!can);
        bool on = s.fg && can;
        if (flip("Frame generation", "fg", &on) && can) { s.fg = on; set(); }
        if (lsfg().models()) {
            static const char* const models[2] = {"4.0", "3.1"}; const bool live[2] = {lsfg().v4_files(), true};
            const float y = ImGui::GetCursorPosY();
            ImGui::SetCursorPosY(y + (38 * k - ImGui::GetTextLineHeight()) / 2); text(kText, "Model");
            ImGui::SetCursorPos(ImVec2(130 * k, y));
            const int at = lsfg().v4(s) ? 0 : 1;
            if (const int hit = pills(models, 2, at, k, live); hit >= 0 && hit != at) { s.fg_v4 = hit == 0; set(); }
            tip("4.0 is cleaner. 3.1 costs less at 2x.", k);
        }
        {
            static const char* const times[4] = {"2x", "3x", "4x", "Auto"};
            const float y = ImGui::GetCursorPosY();
            ImGui::SetCursorPosY(y + (38 * k - ImGui::GetTextLineHeight()) / 2); text(kText, "Multiplier");
            ImGui::SetCursorPos(ImVec2(130 * k, y));
            const int at = s.fg_auto ? 3 : s.fg_multiplier - 2;
            if (const int hit = pills(times, amdnr::kAutoFg ? 4 : 3, at, k); hit >= 0 && hit != at) { s.fg_auto = hit == 3; if (s.fg_auto) { s.fg_now = 2; if (!s.fg_target_own && i.refresh > 0) { s.fg_target = std::max(30, int((i.refresh - 3) / 5) * 5); s.fg_target_own = true; } } else   // just inside VRR
                 s.fg_multiplier = hit + 2; set(); }
        }
        if (s.fg_auto) {
            float p = float(s.fg_target);
            if (slider("Target", &p, 30, top_fps, "%.0f fps", k, "Frames shown per second.", 1)) { s.fg_target = int(std::lround(p)); changed(); s.fg_own = s.fg_target_own = true; }
        }
        float p = s.fg_flow * 100;
        if (slider("Flow scale", &p, 25, 100, "%.0f%%", k, "Lower costs less GPU time.")) { s.fg_flow = std::round(p) / 100; set(); }
        const bool v4 = lsfg().v4(s); bool light = s.fg_performance && !v4;   // its own setting stays, for 3.1
        ImGui::BeginDisabled(v4);
        if (flip("Performance", "fgperf", &light, v4 ? "Only LSFG 3.1 has it." : "Costs less GPU time.") && !v4) { s.fg_performance = light; set(); }
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        if (!can) { ImGui::PushFont(nullptr, small); ImGui::PushTextWrapPos(0); text(kWarn, problem.c_str()); ImGui::PopTextWrapPos(); ImGui::PopFont(); }
        else {
            if (save_fg_) std::snprintf(line, sizeof line, "Applying");
            else if (on && s.fg_auto) std::snprintf(line, sizeof line, "%.0f fps  ·  %dx  ·  shown at %.0f", fps_shown_, s.fg_now, std::min(std::min(float(s.fg_target), top_fps), fps_shown_ * float(s.fg_now)));
            else if (on) std::snprintf(line, sizeof line, "%.0f fps  ·  shown at up to %.0f", fps_shown_, fps_shown_ * float(s.fg_multiplier));
            else line[0] = 0;
            if (line[0]) muted(line, small);
            if (!lsfg().models() || !lsfg().v4_files()) { ImGui::PushFont(nullptr, small); ImGui::PushTextWrapPos(0); text(kWarn, lsfg().models() ? amdnr::Lsfg::kNoV4 : amdnr::Lsfg::kOld); ImGui::PopTextWrapPos(); ImGui::PopFont(); }
            if (i.signal == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT && !lsfg().models()) {   // lsfg-vk 2.0.0 clips it at 1.0, 80 nits
                ImGui::PushFont(nullptr, small); ImGui::PushTextWrapPos(0);
                text(kWarn, "This game uses scRGB HDR, and lsfg-vk cuts off its highlights. Choose HDR10 in the game if it has it.");
                ImGui::PopTextWrapPos(); ImGui::PopFont();
            }
        }
    } else if (page_ == 4) {
        ImGui::AlignTextToFramePadding(); text(kText, "Signal"); ImGui::SameLine(130 * k);
        text(kText, i.expanding ? "SDR to HDR10" : i.signal == VK_COLOR_SPACE_HDR10_ST2084_EXT ? "HDR10" : i.hdr ? "scRGB (HDR)" : "SDR");
        const bool own_hdr = i.hdr && !i.expanding, can = i.hdr_offered && !own_hdr;
        ImGui::BeginDisabled(!can);
        bool on = s.auto_hdr && can;
        if (switch_row("Auto HDR", "autohdr", &on, full, k, "Shows an SDR game in HDR.") && can) { s.auto_hdr = on; changed(); }
        ImGui::BeginDisabled(!on);
        const bool desk = on && s.desktop_light && i.desk_peak > 0;
        if (on && i.desk_peak > 0) {
            bool from = s.desktop_light;
            if (switch_row("Automatic", "desklight", &from, full, k, "Brightness from the desktop's display settings.")) { s.desktop_light = from; changed(); }
        }
        ImGui::BeginDisabled(desk);
        if (float p = desk ? i.peak : s.peak; slider("Peak", &p, 300, 2000, "%.0f nits", k, "Your display's brightest white.", 10)) { s.peak = std::round(p / 10) * 10; changed(); }
        ImGui::EndDisabled(); ImGui::EndDisabled(); ImGui::EndDisabled();
        ImGui::BeginDisabled(desk);
        if (float p = desk ? i.paper_white : s.paper_white; slider("Paper white", &p, 80, 500, "%.0f nits", k, "The same value as the game's own paper white or menu brightness. Used when the game runs in HDR. With Auto HDR: how bright the game's white is."))
            { s.paper_white = std::round(p); changed(); }
        ImGui::EndDisabled();
        if (i.hdr) {
            if (pill("Calibrate", false, ImVec2(120 * k, 36 * k), k, kKey)) { tuning_ = enter_ = true; back_to_ = ImGui::GetCurrentContext()->NavId; white_ = false; try_peak_ = std::clamp(desk ? i.peak : s.peak, 300.0f, 2000.0f); try_white_ = std::clamp(desk ? i.paper_white : s.paper_white, 80.0f, 500.0f); }
            tip("Set peak and paper white by eye.", k);
        }
        if (desk) { std::snprintf(line, sizeof line, "Desktop: white %.0f nits, peak %.0f nits", i.desk_white, i.desk_peak); muted(line, small); }
        if (!can) { ImGui::PushFont(nullptr, small); text(kWarn, own_hdr ? "This game is already in HDR" : "HDR is off on this display"); ImGui::PopFont(); }
    } else if (page_ == 5) {
        static const char* const kLimits[6] = {"Off", "30", "60", "90", "120", "Custom"}; static const int kFps[5] = {0, 30, 60, 90, 120};
        int at = 5; if (!custom_) for (int n = 0; n < 5; ++n) if (s.limit == kFps[n]) at = n;
        ImGui::BeginDisabled(i.by_fg);   // Auto FG sets the limit itself
        ImGui::BeginDisabled(s.smooth);
        const float y0 = ImGui::GetCursorPosY();
        ImGui::SetCursorPosY(y0 + (38 * k - ImGui::GetTextLineHeight()) / 2); text(kText, "Frame limit");
        ImGui::SetCursorPos(ImVec2(130 * k, y0));
        if (const int hit = pills(kLimits, 6, at, k); hit >= 0 && hit != at) { custom_ = hit == 5; if (!custom_) s.limit = kFps[hit]; else if (!s.limit) s.limit = 60; at = hit; changed(); }
        tip("Holds the game to this frame rate.", k);
        if (at == 5) {
            float p = float(s.limit);
            if (slider("Custom", &p, 20, top_fps, "%.0f fps", k, nullptr, 1)) { s.limit = int(std::lround(p)); custom_ = true; changed(); }
        }
        ImGui::EndDisabled();
        if (switch_row("Framerate smoothing", "smooth", &s.smooth, full, k, "Holds the game just below the rate it reaches by itself. Fewer stutters and dips; it can't remove all of them. Sets the frame limit to Off.")) { if (s.smooth) { s.limit = 0; custom_ = false; } changed(); }
        ImGui::EndDisabled();
        if (i.limit_fps > 0) std::snprintf(line, sizeof line, i.by_fg ? "%.0f fps  ·  set by frame generation" : "%.0f fps", i.limit_fps); else if (s.smooth) std::snprintf(line, sizeof line, "Measuring"); else std::snprintf(line, sizeof line, "Off");
        muted(line, small);
    } else if (page_ == 6) {
        ImGui::AlignTextToFramePadding(); text(kText, "GPU time"); ImGui::SameLine(130 * k);
        std::snprintf(line, sizeof line, i.running && s.on ? "%.1f ms" : "Off", i.gpu_ms); text(kText, line);
        std::snprintf(line, sizeof line, "%.0f fps", fps_shown_);
        ImGui::SameLine(); ImGui::SetCursorPosX(full - 20 * k - ImGui::CalcTextSize(line).x); text(kText, line);
        const float gw = full - 40 * k, gh = 74 * k; const ImVec2 p = ImGui::GetCursorScreenPos();
        float peak = 10; for (float v : history_) peak = std::max(peak, v * 1.15f);
        d->AddRectFilled(p, ImVec2(p.x + gw, p.y + gh), kKey, 7 * k);
        const float bar = gw / 120;
        for (int n = 0; n < 120; ++n) if (const float v = history_[(head_ + n) % 120]; v > 0)
            d->AddRectFilled(ImVec2(p.x + n * bar, p.y + gh - (gh - 6 * k) * v / peak), ImVec2(p.x + n * bar + std::max(1.0f, bar - 1), p.y + gh), kBars);
        ImGui::Dummy(ImVec2(gw, gh));
        std::snprintf(line, sizeof line, "%s %.1f  ·  Enlarge %.1f  ·  Prepare %.1f  ·  Copies %.1f", i.full ? "Full network" : "Network", i.split[2], i.split[3], i.split[1], i.split[0] + i.split[4]);
        if (i.running && s.on) muted(line, small);
        if (i.game_data) { std::snprintf(line, sizeof line, "Game data: %s%s%s%s", i.depth ? "depth" : "", i.depth && i.motion ? ", " : "", i.motion ? "motion" : "", i.data_file ? " (file)" : i.depth || i.motion ? "  ·  " : ""); muted((std::string(line) + (i.data_file ? "" : i.data_word)).c_str(), small);
            if (i.data_learned[0] >= 0 || i.data_learned[1] >= 0) {
                std::string t = "Learning"; for (int n = 0; n < 2; ++n) if (i.data_learned[n] >= 0) t += (n ? "  ·  motion " : "  ·  depth ") + std::to_string(i.data_learned[n]) + "%";
                if (i.data_cuts < i.data_cuts_needed) t += "  ·  scene changes " + std::to_string(i.data_cuts) + " of " + std::to_string(i.data_cuts_needed);
                muted(t.c_str(), small);
            } }
        if (i.limit_fps > 0) { std::snprintf(line, sizeof line, "Frame %.1f ms  ·  GPU %.0f%%  ·  missed %.1f%%", i.work_ms, 100 * i.gpu_busy, 100 * i.missed); muted(line, small); }
        if (switch_row("Game data", "gamedata", &s.use_data, full, k, "Trial. Looks for the game's own depth and motion, so the light follows it more closely. Used from the game's next start. Not every game has them.")) changed();
    } else {
        const auto row = [&](const char* name, int which, int key) {
            ImGui::PushID(which);
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 7 * k); text(kText, name); ImGui::SameLine();
            const std::string label = bind_ == which ? "Press a key" : key_name(key);
            const float bw = std::max(130 * k, ImGui::CalcTextSize(label.c_str()).x + 28 * k);
            ImGui::SetCursorPos(ImVec2(full - 20 * k - std::ceil(bw), ImGui::GetCursorPosY() - 7 * k));
            if (pill(label.c_str(), bind_ == which, ImVec2(bw, 36 * k), k, kKey)) bind_ = bind_ == which ? 0 : which;
            tip("Select, then press the new key or pad button. Esc or B cancels. The game sees these too.", k);
            ImGui::PopID();
        };
        row("Open menu", 1, s.key_menu); row("On or off", 2, s.key_toggle);
        static const char* const kHold[2] = {"Select + Start", "Select"}; const float y = ImGui::GetCursorPosY();
        ImGui::SetCursorPosY(y + (38 * k - ImGui::GetTextLineHeight()) / 2); text(kText, "Open by pad"); ImGui::SetCursorPos(ImVec2(130 * k, y));
        static const char* const kHeld[2] = {"Held together for half a second.", "Held alone for half a second."};
        if (const int hit = pills(kHold, 2, s.pad_open, k, nullptr, kHeld); hit >= 0 && hit != s.pad_open) { s.pad_open = hit; changed(true); }
        space(8); muted("Everlit " EVERLIT_VERSION, small);
    }
    // One height for all pages, so nothing jumps: Look, the tallest, sets it
    const float body = 427 * k, used = ImGui::GetCursorPosY() - top;
    if (used < body) ImGui::Dummy(ImVec2(0, body - used - ImGui::GetStyle().ItemSpacing.y));

    space(12); rule(); space(12);
    {
        const float y = ImGui::GetCursorPosY();
        ImGui::PushFont(nullptr, small);
        const float th = ImGui::GetTextLineHeight(), bh = 34 * k;
        ImGui::SetCursorPosY(y + (bh - th) / 2);
        text(failed_save_ ? kWarn : kMuted, failed_save_ ? "Couldn't save" : save_ > 0 ? "Saving" : "Saved");
        ImGui::SameLine(0, 0);
        const char* const hint = by_pad_ ? "LB RB  pages   ·   D-pad, A" : "[ ]  pages   ·   Arrows, Enter";
        const char* const reset = page_ == 1 ? "Reset look" : "Reset";
        const float bw = std::ceil(ImGui::CalcTextSize(reset).x + 28 * k);
        ImGui::SetCursorPos(ImVec2(full - 20 * k - bw - 14 * k - ImGui::CalcTextSize(hint).x, y + (bh - th) / 2)); text(kMuted, hint);
        ImGui::SetCursorPos(ImVec2(full - 20 * k - bw, y));
        if (pill(reset, false, ImVec2(bw, bh), k)) { const Settings def; if (page_ == 1 && advanced_) { s.edge_guard = def.edge_guard; s.sky = def.sky; s.distance = def.distance; s.subject = def.subject; s.game_motion = def.game_motion; } else if (page_ == 1) { s.style = def.style; s.strength = def.strength; s.light = def.light; s.detail = def.detail; s.skin = def.skin; s.colour = def.colour; s.sharpen = def.sharpen; s.grain = def.grain; s.keep_lights = def.keep_lights; } else if (page_ == 2) { s.passes = def.passes; s.pass2_performance = def.pass2_performance; s.pass2_strength = def.pass2_strength; s.pass2_colours = def.pass2_colours; } else if (page_ == 3) { s.fg_multiplier = def.fg_multiplier; s.fg_flow = def.fg_flow; s.fg_performance = def.fg_performance; s.fg_auto = def.fg_auto; s.fg_target = def.fg_target; s.fg_target_own = false; s.fg_own = save_fg_ = true; } else if (page_ == 4) { s.auto_hdr = def.auto_hdr; s.desktop_light = def.desktop_light; s.peak = def.peak; s.paper_white = def.paper_white; } else if (page_ == 5) { s.limit = def.limit; s.smooth = def.smooth; custom_ = false; } else { s.quality = def.quality; s.steady = def.steady; s.spread = def.spread; s.foveated = def.foveated; s.hud = def.hud; s.paper_white = def.paper_white; compare = 0; } changed(); }
        ImGui::PopFont();
    }
    space(12);
    if (!tuning_) walk();   // else the calibration has just been opened: its own controls are next
    ImGui::End();
}

void Menu::draw(VkCommandBuffer cmd) { ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmd); }
}  // namespace amdnr
