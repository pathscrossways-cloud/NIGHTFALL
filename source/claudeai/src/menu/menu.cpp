#include "menu.h"
#include <Offsets/Offsets.hpp>

#include <imgui/imgui.h>
#include <imgui/imgui_internal.h>

#include <imgui/backends/imgui_impl_dx11.h>
#include <imgui/backends/imgui_impl_win32.h>

#include <imgui/misc/imgui_freetype.h>

#include "../render/textures/texture.h"

#include "../../../ext/imgui/addons/imgui_addons.h"
#include "../../../ext/imgui/texteditor.hpp"

#include <settings.h>
#include <cache/cache.h>
#include <gamesupport/gamesupport.h>
#include <menu/keybind/keybind.h>
#include <features/deepwoken/deepwoken.h>
#include <features/config/config.h>
#include <memory/memory.h>
#include <game/game.h>
#include <Offsets/Offsets.hpp>
#include <features/avatarmanager/avatarmanager.h>
#include <features/stealers/stealers.h>
#include <render/render.h>
#include "../render/3d/main_api.hpp"
#include "../render/3d/texture/texture_cache.hpp"
#include "../../ext/font/config/font_config.h"
#include "../../ext/font/tahoma.h"
#include "../../ext/font/sp7.h"

#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cfloat>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

extern ImFont* esp_font;
extern ImFont* esp_font_tahoma;
extern ImFont* esp_font_sp7;
extern ImFont* esp_font_arial;

class AvatarManager;
extern std::unique_ptr<AvatarManager> g_avatar_manager;

namespace helper
{
    void draw_text_outlined(ImDrawList* draw, ImFont* font, float font_size, ImVec2 pos, ImU32 col, const char* text_begin, const char* text_end = nullptr);
    void corner_box(ImDrawList* draw, ImVec2 min, ImVec2 max, ImU32 col, float thickness = 1.f);
}

#define PROJECT_NAME    external_config::cheat_name.c_str()
#define PROJECT_VERSION "1.7.5"

namespace
{
    // Keeps a floating window fully inside the overlay so it can never be
    // stranded off-screen when the Roblox window is resized or moved.
    void clamp_window_to_viewport()
    {
        const ImGuiIO& io = ImGui::GetIO();
        const ImVec2 pos = ImGui::GetWindowPos();
        const ImVec2 size = ImGui::GetWindowSize();
        const float max_x = (std::max)(0.0f, io.DisplaySize.x - size.x);
        const float max_y = (std::max)(0.0f, io.DisplaySize.y - size.y);
        const ImVec2 clamped(std::clamp(pos.x, 0.0f, max_x), std::clamp(pos.y, 0.0f, max_y));
        if (clamped.x != pos.x || clamped.y != pos.y)
            ImGui::SetWindowPos(clamped);
    }

    void draw_soft_shadow(ImDrawList* draw, const ImRect& bb, float rounding, float strength)
    {
        if (!draw)
            return;

        const int layers = 7;
        for (int i = layers; i >= 1; --i)
        {
            const float spread = static_cast<float>(i) * 1.6f;
            const float alpha = strength * (1.0f - static_cast<float>(i) / static_cast<float>(layers + 1)) * 0.16f;
            draw->AddRectFilled(
                ImVec2(bb.Min.x - spread, bb.Min.y - spread + 3.0f),
                ImVec2(bb.Max.x + spread, bb.Max.y + spread + 3.0f),
                IM_COL32(0, 0, 0, static_cast<int>(alpha * 255.0f)),
                rounding + spread);
        }
    }

    // NIGHTFALL two-tone wordmark with an animated shimmer underline.
    void draw_wordmark(ImDrawList* draw, ImVec2 pos, const char* text, float scale = 1.0f)
    {
        if (!draw || !text || !*text)
            return;

        ImFont* font = ImGui::GetFont();
        const float font_size = ImGui::GetFontSize() * scale;
        const std::size_t length = std::strlen(text);
        if (!length)
            return;

        const std::size_t split = (length + 1) / 2;
        ImVec2 cursor = pos;

        for (std::size_t i = 0; i < length; ++i)
        {
            const char glyph[2] = { text[i], '\0' };

            ImU32 color = 0;
            if (i < split)
            {
                const float u = split > 1 ? static_cast<float>(i) / static_cast<float>(split - 1) : 0.f;
                color = ImGui::ColorConvertFloat4ToU32(ImVec4(
                    0.96f - 0.16f * u,
                    0.97f - 0.22f * u,
                    1.00f,
                    1.f));
            }
            else
            {
                const float u = (length - split) > 1
                    ? static_cast<float>(i - split) / static_cast<float>(length - split - 1)
                    : 0.f;
                color = ImGui::ColorConvertFloat4ToU32(ImVec4(
                    0.60f + 0.20f * u,
                    0.44f + 0.12f * u,
                    1.00f,
                    1.f));
            }

            draw->AddText(font, font_size, ImVec2(cursor.x + 1.0f, cursor.y + 1.0f), IM_COL32(0, 0, 0, 190), glyph);
            draw->AddText(font, font_size, cursor, color, glyph);
            cursor.x += ImGui::CalcTextSize(glyph).x * scale;
        }

        const float width = cursor.x - pos.x;
        const float head = std::fmodf(static_cast<float>(ImGui::GetTime()) * 90.0f, width + 60.0f) - 30.0f;
        for (int i = 0; i < 30; ++i)
        {
            const float x0 = width * (static_cast<float>(i) / 30.0f);
            const float x1 = width * (static_cast<float>(i + 1) / 30.0f);
            const float delta = (x0 + x1) * 0.5f - head;
            const float alpha = 0.10f + 0.90f * std::expf(-(delta * delta) / 1568.0f);
            draw->AddLine(
                ImVec2(pos.x + x0, pos.y + font_size + 1.0f),
                ImVec2(pos.x + x1, pos.y + font_size + 1.0f),
                IM_COL32(160, 130, 255, static_cast<int>(alpha * 210.0f)), 1.0f);
        }
    }

    enum class nav_icon
    {
        dashboard,
        moon,
        eye,
        movement,
        sliders,
        folder,
        users,
        shield
    };

    constexpr ImU32 k_sidebar_bg = IM_COL32(16, 13, 25, 255);
    constexpr ImU32 k_card_bg = IM_COL32(20, 16, 32, 255);
    constexpr ImU32 k_card_border = IM_COL32(55, 43, 82, 255);
    constexpr ImU32 k_accent = IM_COL32(178, 135, 255, 255);
    constexpr ImU32 k_accent_soft = IM_COL32(126, 92, 224, 255);
    constexpr ImU32 k_text = IM_COL32(238, 233, 250, 255);
    constexpr ImU32 k_text_muted = IM_COL32(139, 132, 160, 255);
    constexpr ImU32 k_success = IM_COL32(92, 227, 162, 255);
    constexpr ImU32 k_warning = IM_COL32(242, 181, 92, 255);

    void draw_nav_icon(ImDrawList* draw, ImVec2 center, float size, nav_icon icon, ImU32 color, ImU32 cutout)
    {
        if (!draw)
            return;

        const float half = size * 0.5f;
        switch (icon)
        {
        case nav_icon::dashboard:
        {
            const float cell = size * 0.34f;
            const float gap = size * 0.10f;
            draw->AddRectFilled(ImVec2(center.x - cell - gap * 0.5f, center.y - cell - gap * 0.5f), ImVec2(center.x - gap * 0.5f, center.y - gap * 0.5f), color, 2.0f);
            draw->AddRectFilled(ImVec2(center.x + gap * 0.5f, center.y - cell - gap * 0.5f), ImVec2(center.x + cell + gap * 0.5f, center.y - gap * 0.5f), color, 2.0f);
            draw->AddRectFilled(ImVec2(center.x - cell - gap * 0.5f, center.y + gap * 0.5f), ImVec2(center.x - gap * 0.5f, center.y + cell + gap * 0.5f), color, 2.0f);
            draw->AddRectFilled(ImVec2(center.x + gap * 0.5f, center.y + gap * 0.5f), ImVec2(center.x + cell + gap * 0.5f, center.y + cell + gap * 0.5f), color, 2.0f);
            break;
        }
        case nav_icon::moon:
            draw->AddCircleFilled(center, half * 0.86f, color, 32);
            draw->AddCircleFilled(ImVec2(center.x + half * 0.38f, center.y - half * 0.08f), half * 0.72f, cutout, 32);
            break;
        case nav_icon::eye:
            draw->AddCircle(center, half * 0.72f, color, 28, 1.5f);
            draw->AddCircleFilled(center, half * 0.24f, color, 16);
            break;
        case nav_icon::movement:
            draw->AddLine(ImVec2(center.x - half * 0.70f, center.y), ImVec2(center.x + half * 0.58f, center.y), color, 1.7f);
            draw->AddLine(ImVec2(center.x + half * 0.20f, center.y - half * 0.34f), ImVec2(center.x + half * 0.58f, center.y), color, 1.7f);
            draw->AddLine(ImVec2(center.x + half * 0.20f, center.y + half * 0.34f), ImVec2(center.x + half * 0.58f, center.y), color, 1.7f);
            break;
        case nav_icon::sliders:
            for (int i = 0; i < 3; ++i)
            {
                const float y = center.y + (static_cast<float>(i) - 1.0f) * half * 0.52f;
                draw->AddLine(ImVec2(center.x - half * 0.72f, y), ImVec2(center.x + half * 0.72f, y), color, 1.3f);
                const float knob_x = center.x + (i == 1 ? half * 0.26f : -half * 0.18f);
                draw->AddCircleFilled(ImVec2(knob_x, y), half * 0.16f, color, 12);
            }
            break;
        case nav_icon::folder:
            draw->AddRectFilled(ImVec2(center.x - half * 0.70f, center.y - half * 0.44f), ImVec2(center.x + half * 0.70f, center.y + half * 0.52f), color, 2.0f);
            draw->AddRectFilled(ImVec2(center.x - half * 0.70f, center.y - half * 0.64f), ImVec2(center.x - half * 0.10f, center.y - half * 0.30f), color, 1.5f);
            break;
        case nav_icon::users:
            draw->AddCircleFilled(ImVec2(center.x - half * 0.26f, center.y - half * 0.24f), half * 0.25f, color, 16);
            draw->AddCircleFilled(ImVec2(center.x + half * 0.36f, center.y - half * 0.14f), half * 0.19f, color, 16);
            draw->AddRectFilled(ImVec2(center.x - half * 0.64f, center.y + half * 0.10f), ImVec2(center.x + half * 0.10f, center.y + half * 0.58f), color, 4.0f);
            draw->AddRectFilled(ImVec2(center.x + half * 0.12f, center.y + half * 0.20f), ImVec2(center.x + half * 0.68f, center.y + half * 0.58f), color, 4.0f);
            break;
        case nav_icon::shield:
        {
            const ImVec2 points[] = {
                ImVec2(center.x, center.y - half * 0.72f),
                ImVec2(center.x + half * 0.62f, center.y - half * 0.40f),
                ImVec2(center.x + half * 0.50f, center.y + half * 0.38f),
                ImVec2(center.x, center.y + half * 0.72f),
                ImVec2(center.x - half * 0.50f, center.y + half * 0.38f),
                ImVec2(center.x - half * 0.62f, center.y - half * 0.40f),
                ImVec2(center.x, center.y - half * 0.72f)
            };
            draw->AddPolyline(points, 7, color, ImDrawFlags_None, 1.5f);
            break;
        }
        default:
            break;
        }
    }

    bool sidebar_item(const char* id, const char* label, nav_icon icon, bool selected, float width)
    {
        ImGuiWindow* window = ImGui::GetCurrentWindow();
        if (window->SkipItems)
            return false;

        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const ImVec2 size(width, 38.0f);
        ImGui::InvisibleButton(id, size);

        const bool hovered = ImGui::IsItemHovered();
        const bool pressed = ImGui::IsItemClicked();

        const ImU32 row_bg = selected
            ? IM_COL32(43, 33, 68, 255)
            : (hovered ? IM_COL32(28, 23, 43, 255) : IM_COL32(0, 0, 0, 0));
        ImDrawList* draw = window->DrawList;
        draw->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), row_bg, 9.0f);

        if (selected)
        {
            draw->AddRectFilled(pos, ImVec2(pos.x + 3.0f, pos.y + size.y), k_accent, 2.0f);
            draw->AddRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), IM_COL32(116, 88, 190, 120), 9.0f);
        }

        const ImU32 icon_color = selected ? k_accent : (hovered ? IM_COL32(203, 193, 230, 255) : k_text_muted);
        draw_nav_icon(draw, ImVec2(pos.x + 21.0f, pos.y + size.y * 0.5f), 17.0f, icon, icon_color, row_bg);

        const ImVec2 text_size = ImGui::CalcTextSize(label);
        draw->AddText(
            ImGui::GetFont(),
            ImGui::GetFontSize(),
            ImVec2(pos.x + 42.0f, pos.y + (size.y - text_size.y) * 0.5f),
            selected ? k_text : (hovered ? IM_COL32(222, 214, 241, 255) : IM_COL32(177, 169, 198, 255)),
            label);

        if (selected)
            draw->AddCircleFilled(ImVec2(pos.x + size.x - 14.0f, pos.y + size.y * 0.5f), 3.0f, k_accent, 12);

        return pressed;
    }

    float status_pill(ImDrawList* draw, ImVec2 pos, const char* text, ImU32 color, bool dot = true)
    {
        const float text_width = ImGui::CalcTextSize(text).x;
        const float width = text_width + (dot ? 30.0f : 20.0f);
        const ImVec2 pill_max(pos.x + width, pos.y + 22.0f);
        draw->AddRectFilled(pos, pill_max, IM_COL32(22, 18, 34, 230), 11.0f);
        draw->AddRect(pos, pill_max, (color & 0x00FFFFFFu) | 0x60000000u, 11.0f);
        if (dot)
            draw->AddCircleFilled(ImVec2(pos.x + 11.0f, pos.y + 11.0f), 3.2f, color, 12);
        draw->AddText(
            ImGui::GetFont(),
            ImGui::GetFontSize() * 0.74f,
            ImVec2(pos.x + (dot ? 20.0f : 10.0f), pos.y + 5.0f),
            IM_COL32(219, 211, 238, 255),
            text);
        return width;
    }

    // Flat page section header (Phase F): accent title + rule, same
    // colors/spacing as the old card titles, no card nesting.
    void section_header(const char* title)
    {
        ImGui::Spacing();
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(k_accent), "%s", title);
        ImGui::Separator();
        ImGui::Spacing();
    }

    void draw_page_header(const char* title, const char* subtitle, const char* badge_text, ImU32 badge_color)
    {
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const float title_size = ImGui::GetFontSize() * 1.55f;
        const float subtitle_size = ImGui::GetFontSize() * 0.78f;

        draw->AddText(ImGui::GetFont(), title_size, pos, k_text, title);
        draw->AddText(
            ImGui::GetFont(),
            subtitle_size,
            ImVec2(pos.x + 1.0f, pos.y + title_size + 3.0f),
            k_text_muted,
            subtitle);

        if (badge_text && *badge_text)
        {
            const float badge_width = ImGui::CalcTextSize(badge_text).x + 30.0f;
            status_pill(draw, ImVec2(pos.x + ImGui::GetContentRegionAvail().x - badge_width, pos.y + 2.0f), badge_text, badge_color);
        }

        ImGui::Dummy(ImVec2(0.0f, title_size + subtitle_size + 14.0f));
        draw->AddLine(
            ImGui::GetCursorScreenPos(),
            ImVec2(ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y),
            IM_COL32(48, 39, 70, 200));
        ImGui::Dummy(ImVec2(0.0f, 9.0f));
    }

    void apply_modern_theme(ImGuiStyle& style, float dpi)
    {
        style = ImGuiStyle();
        ImGui::StyleColorsDark();

        if (dpi <= 0.0f)
            dpi = 1.0f;

        // Geometry
        style.WindowRounding = 12.0f;
        style.ChildRounding = 10.0f;
        style.FrameRounding = 6.0f;
        style.PopupRounding = 10.0f;
        style.GrabRounding = 5.0f;
        style.ScrollbarRounding = 8.0f;
        style.TabRounding = 7.0f;

        style.WindowBorderSize = 1.0f;
        style.ChildBorderSize = 1.0f;
        style.FrameBorderSize = 0.0f;
        style.PopupBorderSize = 1.0f;

        style.WindowPadding = ImVec2(12.0f, 12.0f);
        style.ChildPadding = ImVec2(10.0f, 10.0f);
        style.FramePadding = ImVec2(7.0f, 5.0f);
        style.CellPadding = ImVec2(3.0f, 3.0f);
        style.ItemSpacing = ImVec2(9.0f, 8.0f);
        style.ItemInnerSpacing = ImVec2(6.0f, 6.0f);
        style.WindowMinSize = ImVec2(0.0f, 0.0f);
        style.ScrollbarSize = 7.0f;
        style.GrabMinSize = 10.0f;

        // Palette - near-black plum surfaces with violet / orchid accents.
        style.Colors[ImGuiCol_WindowBg] = ImAdd::HexToColorVec4(0x0A0911);
        style.Colors[ImGuiCol_ChildBg] = ImAdd::HexToColorVec4(0x141020);
        style.Colors[ImGuiCol_PopupBg] = ImAdd::HexToColorVec4(0x151121);
        style.Colors[ImGuiCol_MenuBarBg] = ImAdd::HexToColorVec4(0x100D19);

        style.Colors[ImGuiCol_Text] = ImAdd::HexToColorVec4(0xEEE9FA);
        style.Colors[ImGuiCol_TextDisabled] = ImAdd::HexToColorVec4(0x8B84A0);

        style.Colors[ImGuiCol_Border] = ImAdd::HexToColorVec4(0x372B52);
        style.Colors[ImGuiCol_BorderShadow] = ImAdd::HexToColorVec4(0x000000, 0.0f);
        style.Colors[ImGuiCol_Separator] = ImAdd::HexToColorVec4(0x302646);
        style.Colors[ImGuiCol_SeparatorHovered] = ImAdd::HexToColorVec4(0x544174);
        style.Colors[ImGuiCol_SeparatorActive] = ImAdd::HexToColorVec4(0xB287FF);

        style.Colors[ImGuiCol_FrameBg] = ImAdd::HexToColorVec4(0x1A1529);
        style.Colors[ImGuiCol_FrameBgHovered] = ImAdd::HexToColorVec4(0x241D38);
        style.Colors[ImGuiCol_FrameBgActive] = ImAdd::HexToColorVec4(0x2C2344);

        style.Colors[ImGuiCol_Button] = ImAdd::HexToColorVec4(0x211A33);
        style.Colors[ImGuiCol_ButtonHovered] = ImAdd::HexToColorVec4(0x2D2346);
        style.Colors[ImGuiCol_ButtonActive] = ImAdd::HexToColorVec4(0x3B2C5C);

        style.Colors[ImGuiCol_Header] = ImAdd::HexToColorVec4(0x2A2142);
        style.Colors[ImGuiCol_HeaderHovered] = ImAdd::HexToColorVec4(0x392B59);
        style.Colors[ImGuiCol_HeaderActive] = ImAdd::HexToColorVec4(0xB287FF);

        style.Colors[ImGuiCol_SliderGrab] = ImAdd::HexToColorVec4(0xB287FF);
        style.Colors[ImGuiCol_SliderGrabActive] = ImAdd::HexToColorVec4(0xD6B8FF);

        style.Colors[ImGuiCol_Tab] = ImAdd::HexToColorVec4(0x0F0C18);
        style.Colors[ImGuiCol_TabHovered] = ImAdd::HexToColorVec4(0x241D38);
        style.Colors[ImGuiCol_TabSelected] = ImAdd::HexToColorVec4(0x1A1529);
        style.Colors[ImGuiCol_TabSelectedOverline] = ImAdd::HexToColorVec4(0xB287FF);
        style.Colors[ImGuiCol_TabDimmed] = ImAdd::HexToColorVec4(0x0F0C18);
        style.Colors[ImGuiCol_TabDimmedSelected] = ImAdd::HexToColorVec4(0x1A1529);

        style.Colors[ImGuiCol_ScrollbarBg] = ImAdd::HexToColorVec4(0x0A0911, 0.0f);
        style.Colors[ImGuiCol_ScrollbarGrab] = ImAdd::HexToColorVec4(0x3A2E55);
        style.Colors[ImGuiCol_ScrollbarGrabHovered] = ImAdd::HexToColorVec4(0x4B3B6C);
        style.Colors[ImGuiCol_ScrollbarGrabActive] = ImAdd::HexToColorVec4(0xB287FF);

        style.Colors[ImGuiCol_CheckMark] = ImAdd::HexToColorVec4(0xFFFFFF);
        style.Colors[ImGuiCol_TextSelectedBg] = ImAdd::HexToColorVec4(0xB287FF, 0.35f);
        style.Colors[ImGuiCol_NavCursor] = ImAdd::HexToColorVec4(0xB287FF);
        style.Colors[ImGuiCol_NavWindowingHighlight] = ImAdd::HexToColorVec4(0xB287FF, 0.70f);
        style.Colors[ImGuiCol_ModalWindowDimBg] = ImAdd::HexToColorVec4(0x000000, 0.62f);

        style.Colors[ImGuiCol_FrameBgShadow] = ImAdd::HexToColorVec4(0x000000, 0.42f);
        style.Colors[ImGuiCol_ButtonShadow] = ImAdd::HexToColorVec4(0xFFFFFF, 0.04f);

        style.ScaleAllSizes(dpi);
        style.FontScaleDpi = dpi;
    }
}

bool Menu::Initialize(HWND hWnd, ID3D11Device* pDevice, ID3D11DeviceContext* pDeviceContext)
{
    bool result = true;

    IMGUI_CHECKVERSION();
    if (!ImGui::GetCurrentContext())
    {
        ImGui::CreateContext();
    }

    ImGuiStyle& style = ImGui::GetStyle();
    ImGuiIO& io = ImGui::GetIO(); (void)io;

    io.IniFilename = nullptr;

    apply_modern_theme(style, ImGui_ImplWin32_GetDpiScaleForHwnd(hWnd));

    ImFontConfig font_cfg_main;
    font_cfg_main.FontLoaderFlags = ImGuiFreeTypeLoaderFlags_ForceAutoHint;
    font_cfg_main.GlyphOffset = ImVec2(0, 1);
    font_cfg_main.SizePixels = 12.0f;
    font_cfg_main.GlyphExtraAdvanceX = 1.0f;
    io.Fonts->AddFontDefault(&font_cfg_main);

    result = ImGui_ImplWin32_Init(hWnd);
    if (!result) return false;

    result = ImGui_ImplDX11_Init(pDevice, pDeviceContext);
    if (!result) return false;


    m_bInitialized = true;
    return true;
}

void Menu::HandlePanicKey()
{
    static bool was_down = false;
    const bool is_down = (GetAsyncKeyState(settings::ui::panic_key) & 0x8000) != 0;

    if (is_down && !was_down)
    {
        settings::movement::noclip::enabled = false;
        settings::movement::no_fall::enabled = false;
        settings::movement::speedhack::enabled = false;
        settings::movement::flyhack::enabled = false;


        settings::deepwoken::ap_breaker = false;
    }

    was_down = is_down;
}

void Menu::DrawMenu()
{
    static bool m_bMainWindowOpen = true;
    static bool m_bPlayerListOpen = false;
    static int sidebar_page = 0;
    ImGuiStyle& style = ImGui::GetStyle();
    ImGuiIO& io = ImGui::GetIO(); (void)io;

    m_bMenuVisible = m_bMainWindowOpen && render->running;
    if (!m_bMainWindowOpen)
        return;

    // sidebar_page: 0=Combat, 1=Visuals, 2=Settings (flat, Phase F).
    // Deepwoken-only sections gate inside their pages via game::is_deepwoken.

    // Fit the window inside the Roblox client area so it stays usable in
    // small/windowed games instead of spilling off the overlay.
    const float available_w = io.DisplaySize.x > 1.0f ? io.DisplaySize.x : 1120.0f;
    const float available_h = io.DisplaySize.y > 1.0f ? io.DisplaySize.y : 720.0f;
    const ImVec2 menu_size(
        (std::max)(420.0f, (std::min)(1120.0f, available_w - 20.0f)),
        (std::max)(300.0f, (std::min)(720.0f, available_h - 20.0f)));
    ImGui::SetNextWindowSize(menu_size, ImGuiCond_Always);
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Once, ImVec2(0.5f, 0.5f));

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    bool main_window = ImGui::Begin("##NightfallMain", &m_bMainWindowOpen, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoResize);
    ImGui::PopStyleVar(2);

    if (main_window)
    {
        clamp_window_to_viewport();

        ImRect window_bb(ImGui::GetCurrentWindow()->Rect());
        ImDrawList* draw = ImGui::GetWindowDrawList();

        draw_soft_shadow(ImGui::GetBackgroundDrawList(), window_bb, 14.0f, 1.25f);
        draw->AddRectFilled(window_bb.Min, window_bb.Max, ImGui::GetColorU32(ImGuiCol_WindowBg), 14.0f);
        draw->AddCircleFilled(ImVec2(window_bb.Max.x - 30.0f, window_bb.Min.y + 8.0f), 170.0f, IM_COL32(98, 57, 184, 18), 64);
        draw->AddRect(window_bb.Min, window_bb.Max, ImGui::GetColorU32(ImGuiCol_Border), 14.0f, 0, 1.0f);

        const float header_height = 66.0f;
        draw->AddRectFilled(
            window_bb.Min,
            ImVec2(window_bb.Max.x, window_bb.Min.y + header_height),
            IM_COL32(12, 9, 20, 255),
            14.0f,
            ImDrawFlags_RoundCornersTop);
        draw->AddLine(
            ImVec2(window_bb.Min.x, window_bb.Min.y + header_height),
            ImVec2(window_bb.Max.x, window_bb.Min.y + header_height),
            IM_COL32(43, 34, 64, 255));

        draw_nav_icon(
            draw,
            ImVec2(window_bb.Min.x + 33.0f, window_bb.Min.y + 33.0f),
            24.0f,
            nav_icon::moon,
            k_accent,
            IM_COL32(12, 9, 20, 255));
        draw_wordmark(draw, ImVec2(window_bb.Min.x + 55.0f, window_bb.Min.y + 14.0f), PROJECT_NAME, 1.02f);
        draw->AddText(
            ImGui::GetFont(),
            ImGui::GetFontSize() * 0.66f,
            ImVec2(window_bb.Min.x + 57.0f, window_bb.Min.y + 41.0f),
            k_text_muted,
            "EXTERNAL DEEPWOKEN SUITE");

        // The window has no title bar, so make the header a drag handle.
        {
            static bool dragging = false;
            static ImVec2 drag_offset{};
            const ImVec2 mouse = ImGui::GetIO().MousePos;

            ImGui::SetCursorScreenPos(window_bb.Min);
            ImGui::InvisibleButton("##header_drag", ImVec2(
                (std::max)(120.0f, window_bb.GetWidth() - 420.0f), header_height));

            if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
            {
                dragging = true;
                drag_offset = mouse - ImGui::GetWindowPos();
            }
            if (dragging && ImGui::IsMouseDown(ImGuiMouseButton_Left))
                ImGui::SetWindowPos(mouse - drag_offset);
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
                dragging = false;
        }

        const bool attached = memory->get_process_id() != 0;
        float pill_x = window_bb.Max.x - 16.0f;

        pill_x -= 8.0f;
        const char* attach_text = attached ? "ATTACHED" : "WAITING";
        const float attach_width = ImGui::CalcTextSize(attach_text).x + 30.0f;
        pill_x -= attach_width;
        status_pill(draw, ImVec2(pill_x, window_bb.Min.y + 22.0f), attach_text, attached ? k_success : k_warning);

        ImGui::SetCursorScreenPos(ImVec2(pill_x - 144.0f, window_bb.Min.y + 19.0f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::ColorConvertU32ToFloat4(IM_COL32(31, 24, 47, 255)));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImGui::ColorConvertU32ToFloat4(IM_COL32(46, 35, 70, 255)));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImGui::ColorConvertU32ToFloat4(IM_COL32(60, 46, 88, 255)));
        if (ImGui::Button("HIDE", ImVec2(62.0f, 28.0f)))
        {
            render->running = false;
            render->apply_window_style();
            m_bMenuVisible = false;
        }
        ImGui::SameLine(0.0f, 6.0f);
        if (ImGui::Button("EXIT", ImVec2(62.0f, 28.0f)))
            settings::menu::shutdown_requested = true;
        ImGui::PopStyleColor(3);

        const float sidebar_width = std::clamp(window_bb.GetWidth() * 0.23f, 188.0f, 248.0f);
        const float body_top = window_bb.Min.y + header_height + 10.0f;
        const float body_height = window_bb.Max.y - body_top - 12.0f;

        ImGui::SetCursorScreenPos(ImVec2(window_bb.Min.x + 12.0f, body_top));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::ColorConvertU32ToFloat4(k_sidebar_bg));
        ImGui::PushStyleColor(ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4(IM_COL32(41, 32, 62, 255)));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 14.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 12.0f));
        ImGui::BeginChild("##sidebar", ImVec2(sidebar_width, body_height), ImGuiChildFlags_Borders);
        {
            const float item_width = ImGui::GetContentRegionAvail().x;
            // Flat navigation (Phase F): Combat / Visuals / Settings /
            // Players. No section groups, no Dashboard page. Deepwoken-
            // only sections are gated inside the pages, not the sidebar.
            if (sidebar_item("##nav_combat", "Combat", nav_icon::moon, sidebar_page == 0, item_width))
                sidebar_page = 0;
            if (sidebar_item("##nav_visuals", "Visuals", nav_icon::eye, sidebar_page == 1, item_width))
                sidebar_page = 1;
            if (sidebar_item("##nav_settings", "Settings", nav_icon::sliders, sidebar_page == 2, item_width))
                sidebar_page = 2;
            if (sidebar_item("##nav_players", "Players", nav_icon::users, m_bPlayerListOpen, item_width))
                m_bPlayerListOpen = !m_bPlayerListOpen;

            const float footer_height = 58.0f;
            const float footer_bottom_aligned_y = ImGui::GetWindowHeight() - footer_height - 12.0f;
            ImGui::SetCursorPosY((std::max)(ImGui::GetCursorPosY() + 8.0f, footer_bottom_aligned_y));
            const ImVec2 footer_pos = ImGui::GetCursorScreenPos();
            const ImVec2 footer_size(ImGui::GetContentRegionAvail().x, footer_height);
            ImDrawList* sidebar_draw = ImGui::GetWindowDrawList();
            sidebar_draw->AddRectFilled(
                footer_pos,
                ImVec2(footer_pos.x + footer_size.x, footer_pos.y + footer_size.y),
                IM_COL32(21, 17, 33, 255),
                11.0f);
            sidebar_draw->AddRect(
                footer_pos,
                ImVec2(footer_pos.x + footer_size.x, footer_pos.y + footer_size.y),
                IM_COL32(52, 41, 78, 255),
                11.0f);
            // Compact one-line session telemetry (replaces the deleted
            // Dashboard page + static ACTIVE badge): game, FPS, uptime.
            {
                static const auto session_start = std::chrono::steady_clock::now();
                const int session_seconds = static_cast<int>(std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::steady_clock::now() - session_start).count());
                char telemetry[96];
                snprintf(telemetry, sizeof(telemetry), "%s  %.0f FPS  %02d:%02d  v%s",
                    game::is_deepwoken ? "Deepwoken" : "Roblox",
                    io.Framerate, session_seconds / 60, session_seconds % 60, PROJECT_VERSION);
                const ImVec2 telemetry_size = ImGui::CalcTextSize(telemetry);
                sidebar_draw->AddText(
                    ImGui::GetFont(),
                    ImGui::GetFontSize() * 0.72f,
                    ImVec2(footer_pos.x + (footer_size.x - telemetry_size.x) * 0.5f,
                        footer_pos.y + (footer_size.y - telemetry_size.y) * 0.5f),
                    k_text_muted,
                    telemetry);
            }
            ImGui::Dummy(footer_size);
        }
        ImGui::EndChild();
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(2);

        const float content_x = window_bb.Min.x + 12.0f + sidebar_width + 12.0f;
        const float content_width = window_bb.Max.x - content_x - 12.0f;
        ImGui::SetCursorScreenPos(ImVec2(content_x, body_top));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildPadding, ImVec2(14.0f, 12.0f));
        bool content_open = ImAdd::BeginChild("##content", ImVec2(content_width, body_height));
        ImGui::PopStyleVar();

        if (content_open)
        {
            // Flat pages (Phase F): 0=Combat, 1=Visuals, 2=Settings.
            const char* page_title = "Combat";
            const char* page_subtitle = "Deepwoken combat, assassination and movement";
            if (sidebar_page == 1)
            {
                page_title = "Visuals";
                page_subtitle = "Overlay rendering and entity presentation";
            }
            else if (sidebar_page == 2)
            {
                page_title = "Settings";
                page_subtitle = "Configs and startup behavior";
            }
            draw_page_header(page_title, page_subtitle, nullptr, 0);

            float group_width = ImTrunc((ImGui::GetContentRegionAvail().x - style.ItemSpacing.x) / 2);

            if (sidebar_page == 0)
            {
                // Combat page: (1) AP Breaker + (2) Auto Assassination
                // (Deepwoken only, from deepwoken::draw_combat_menu),
                // then (3) Movement (always). Bind presses toggle the
                // enabled flags directly (Phase E), so the KeyBind
                // widgets here carry no activation-mode selector.
                if (game::is_deepwoken)
                    deepwoken::draw_combat_menu();

                section_header("Movement");

                ImAdd::CheckBox("Speed", &settings::movement::speedhack::enabled);
                ImGui::SameLine();
                static ImGuiKey speedhack_key = ImGuiKey_None;
                speedhack_key = keybind::vk_to_imgui_key(settings::movement::speedhack::keybind);
                if (ImAdd::KeyBind("##speedhack_keybind", &speedhack_key, ImVec2(0, 0)))
                {
                    settings::movement::speedhack::keybind = keybind::imgui_key_to_vk(speedhack_key);
                }

                ImAdd::CheckBox("Fly", &settings::movement::flyhack::enabled);
                ImGui::SameLine();
                static ImGuiKey flyhack_key = ImGuiKey_None;
                flyhack_key = keybind::vk_to_imgui_key(settings::movement::flyhack::keybind);
                if (ImAdd::KeyBind("##flyhack_keybind", &flyhack_key, ImVec2(0, 0)))
                {
                    settings::movement::flyhack::keybind = keybind::imgui_key_to_vk(flyhack_key);
                }

                ImAdd::CheckBox("Noclip", &settings::movement::noclip::enabled);
                ImGui::SameLine();
                static ImGuiKey noclip_key = ImGuiKey_None;
                noclip_key = keybind::vk_to_imgui_key(settings::movement::noclip::keybind);
                if (ImAdd::KeyBind("##noclip_keybind", &noclip_key, ImVec2(0, 0)))
                {
                    settings::movement::noclip::keybind = keybind::imgui_key_to_vk(noclip_key);
                }

                ImAdd::CheckBox("No Fall##deepwoken", &settings::movement::no_fall::enabled);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Deepwoken: clamps downward velocity so long falls do not build lethal impact speed.");

                if (settings::movement::speedhack::enabled)
                {
                    ImGui::Text("Speed Mode");
                    ImAdd::Combo("##speedhack_mode", &settings::movement::speedhack::mode, { "Velocity", "WalkSpeed" });
                    ImAdd::SliderFloat("Speed", &settings::movement::speedhack::speed, 1.0f, 1000.0f, "%.1f");
                }

                if (settings::movement::flyhack::enabled)
                {
                    ImGui::Text("Fly Mode");
                    ImAdd::Combo("##flyhack_mode", &settings::movement::flyhack::mode, { "Velocity", "Position", "CFrame" });
                    ImAdd::SliderFloat("Fly Speed", &settings::movement::flyhack::speed, 1.0f, 1000.0f, "%.1f");
                }

                if (settings::movement::no_fall::enabled)
                {
                    ImGui::Spacing();
                    ImGui::TextWrapped("No Fall writes the local HumanoidRootPart velocity only while falling. It is a replicated write.");
                }
            }
            else if (sidebar_page == 1)
            {
                // Visuals page (flat): Enemy ESP / Self ESP / Deepwoken
                // ESP / ESP Settings, formerly the three subtabs of one
                // tabbed child. Control bodies below are verbatim.
                {
                    section_header("Enemy ESP");
                    {
                            if (game::is_murder_mystery_2)
                            {
                                ImGui::Text("MM2 ESP");
                                ImAdd::CheckBox("Show Roles", &settings::visuals::mm2_esp);
                                if (settings::visuals::mm2_esp)
                                {
                                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.15f, 0.15f, 1.0f));
                                    ImGui::Text("Red = Murderer");
                                    ImGui::PopStyleColor();
                                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.15f, 0.4f, 1.0f, 1.0f));
                                    ImGui::Text("Blue = Sheriff");
                                    ImGui::PopStyleColor();
                                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.6f, 0.6f, 0.6f, 1.0f));
                                    ImGui::Text("Gray = Innocent");
                                    ImGui::PopStyleColor();
                                }
                                ImGui::Separator();
                            }

                            ImAdd::CheckBox("Enable Enemies", &settings::visuals::enable_enemies);
                            ImAdd::CheckBox("Team Check", &settings::visuals::teamcheck);

                            ImAdd::CheckBox("Box", &settings::visuals::box);
                            ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth() + style.ChildPadding.x);
                            ImAdd::ColorEdit4("## box color", settings::visuals::box_color);

                            ImAdd::CheckBox("Box Fill", &settings::visuals::box_fill);
                            ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth() + style.ChildPadding.x);
                            ImAdd::ColorEdit4("## box fill color", settings::visuals::box_fill_color);

                            ImAdd::CheckBox("Name", &settings::visuals::name);
                            ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth() + style.ChildPadding.x);
                            ImAdd::ColorEdit4("## name color", settings::visuals::name_color);

                            ImAdd::CheckBox("Avatar", &settings::visuals::avatar);

                            ImAdd::CheckBox("Healthbar", &settings::visuals::healthbar);
                            ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth() + style.ChildPadding.x);
                            ImAdd::ColorEdit4("## healthbar color", settings::visuals::healthbar_color);

                            ImAdd::CheckBox("Health Percent", &settings::visuals::health_percent);
                            ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth() + style.ChildPadding.x);
                            ImAdd::ColorEdit4("## health percent color", settings::visuals::health_percent_color);

                            ImAdd::CheckBox("Armor Bar", &settings::visuals::armorbar);
                            ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth() + style.ChildPadding.x);
                            ImAdd::ColorEdit4("## armorbar color", settings::visuals::armorbar_color);

                            ImAdd::CheckBox("Distance", &settings::visuals::distance);
                            ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth() + style.ChildPadding.x);
                            ImAdd::ColorEdit4("## distance color", settings::visuals::distance_color);

                            ImAdd::CheckBox("Tool", &settings::visuals::tool);
                            ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth() + style.ChildPadding.x);
                            ImAdd::ColorEdit4("## tool color", settings::visuals::tool_color);

                            ImAdd::CheckBox("Flags", &settings::visuals::flags);
                            ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth() + style.ChildPadding.x);
                            ImAdd::ColorEdit4("## flags state color", settings::visuals::flags_state_colour);

                            ImAdd::CheckBox("Chams", &settings::visuals::chams);
                            ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth() * 2 - style.ItemSpacing.x + style.ChildPadding.x);
                            ImAdd::ColorEdit4("## chams fill color", settings::visuals::chams_fill_color);
                            ImGui::SameLine();
                            ImAdd::ColorEdit4("Outline Color", settings::visuals::chams_outline_color);

                            ImAdd::CheckBox("Target Warning Icon", &settings::visuals::target_warning_icon);
                        }
                    }
                    section_header("Self ESP");
                    {
                            ImAdd::CheckBox("Enable Client", &settings::visuals::enable_client);

                            ImAdd::CheckBox("Box", &settings::visuals::client_box);
                            ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth() + style.ChildPadding.x);
                            ImAdd::ColorEdit4("## local box color", settings::visuals::client_box_color);

                            ImAdd::CheckBox("Box Fill", &settings::visuals::client_box_fill);
                            ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth() + style.ChildPadding.x);
                            ImAdd::ColorEdit4("## local box fill color", settings::visuals::client_box_fill_color);

                            ImAdd::CheckBox("Name", &settings::visuals::client_name);
                            ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth() + style.ChildPadding.x);
                            ImAdd::ColorEdit4("## local name color", settings::visuals::client_name_color);

                            ImAdd::CheckBox("Avatar", &settings::visuals::client_avatar);

                            ImAdd::CheckBox("Healthbar", &settings::visuals::client_healthbar);
                            ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth() + style.ChildPadding.x);
                            ImAdd::ColorEdit4("## local healthbar color", settings::visuals::client_healthbar_color);

                            ImAdd::CheckBox("Health Percent", &settings::visuals::client_health_percent);
                            ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth() + style.ChildPadding.x);
                            ImAdd::ColorEdit4("## local health percent color", settings::visuals::client_health_percent_color);

                            ImAdd::CheckBox("Armor Bar", &settings::visuals::client_armorbar);
                            ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth() + style.ChildPadding.x);
                            ImAdd::ColorEdit4("## local armorbar color", settings::visuals::client_armorbar_color);

                            ImAdd::CheckBox("Distance", &settings::visuals::client_distance);
                            ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth() + style.ChildPadding.x);
                            ImAdd::ColorEdit4("## local distance color", settings::visuals::client_distance_color);

                            ImAdd::CheckBox("Tool", &settings::visuals::client_tool);
                            ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth() + style.ChildPadding.x);
                            ImAdd::ColorEdit4("## local tool color", settings::visuals::client_tool_color);

                            ImAdd::CheckBox("Flags", &settings::visuals::client_flags);
                            ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth() + style.ChildPadding.x);
                            ImAdd::ColorEdit4("## local flags state color", settings::visuals::client_flags_state_colour);

                            ImAdd::CheckBox("Chams", &settings::visuals::client_chams);
                            ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth() * 2 - style.ItemSpacing.x + style.ChildPadding.x);
                            ImAdd::ColorEdit4("## local chams fill color", settings::visuals::client_chams_fill_color);
                            ImGui::SameLine();
                            ImAdd::ColorEdit4("## local chams outline color", settings::visuals::client_chams_outline_color);

                            ImAdd::CheckBox("Headless", &settings::visuals::client_headless);
                            ImAdd::CheckBox("Korblox", &settings::visuals::client_korblox);
                        }
                    if (game::is_deepwoken)
                    {
                        section_header("Deepwoken ESP");
                        deepwoken::draw_dw_visuals_menu();
                    }
                    section_header("ESP Settings");
                    {
                            ImGui::Text("Font Type");
                            ImAdd::Combo("## Font Type", &settings::visuals::esp_font, { "Tahoma", "Smallest Pixel", "Arial" });

                            ImGui::Text("Box Type");
                            ImAdd::Combo("## Box Type", &settings::visuals::box_type, { "Bounding Box", "Cornered Box" });

                            ImGui::Text("Name Display Type");
                            ImAdd::Combo("## Name Display Type", &settings::visuals::name_display_type, { "Display Name", "Username" });

                            ImGui::Text("Distance Measurement");
                            ImAdd::Combo("## Distance Measurement", &settings::visuals::distance_measurement, { "Studs", "Meters" });

                            ImGui::Text("Chams Type");
                            ImAdd::Combo("## Chams Type", &settings::visuals::chams_type, { "Cube", "Highlight", "Mesh" });

                            ImAdd::CheckBox("Dynamic Healthbar", &settings::visuals::health_based_healthbar);

                            ImAdd::CheckBox("Blend", &settings::visuals::blend);
                            if (settings::visuals::blend)
                            {
                                ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth() * 2 - style.ItemSpacing.x + style.ChildPadding.x);
                                ImAdd::ColorEdit4("## colorblend start", settings::visuals::name_color_blend_start);
                                ImGui::SameLine();
                                ImAdd::ColorEdit4("## colorblend end", settings::visuals::name_color_blend_end);
                            }

                            ImAdd::CheckBox("Knock Check", &settings::visuals::knock_check);
                            ImAdd::CheckBox("Team Color", &settings::visuals::use_team_color);

                            ImAdd::CheckBox("Max Distance", &settings::visuals::max_distance_enabled);
                            if (settings::visuals::max_distance_enabled)
                            {
                                ImAdd::SliderFloat("Max Dist", &settings::visuals::max_distance, 1.0f, 5000.0f, "%.0f studs");
                                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
                                ImGui::InputFloat("## max_dist_input", &settings::visuals::max_distance, 10.0f, 100.0f, "%.0f");
                                if (settings::visuals::max_distance < 1.0f) settings::visuals::max_distance = 1.0f;
                            }

                            ImAdd::SliderFloat("Fade In Speed", &settings::visuals::fade_in_speed, 0.1f, 50.0f, "%.1f");
                            ImAdd::SliderFloat("Fade Out Speed", &settings::visuals::fade_out_speed, 0.1f, 50.0f, "%.1f");
                        }
                    }
                else if (sidebar_page == 2)
                {
                    float group_width = ImTrunc((ImGui::GetContentRegionAvail().x - style.ItemSpacing.x) / 2);

                    ImGui::BeginGroup();
                    if (ImAdd::BeginChild("Configs", ImVec2(group_width, ImGui::GetContentRegionAvail().y)))
                    {
                        static char config_name[64] = "";
                        static int selected_config = -1;
                        static std::vector<config::config_info_t> config_list;
                        static bool refresh_list = true;

                        if (refresh_list)
                        {
                            config_list = config::get_config_list();
                            refresh_list = false;
                        }

                        ImGui::TextDisabled("Profiles: %s", config::get_config_directory().c_str());

                        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
                        const bool input_active = ImGui::InputTextWithHint("## Config Name", "Config name", config_name, sizeof(config_name));

                        if (input_active && ImGui::IsItemActive() && selected_config >= 0)
                        {
                            selected_config = -1;
                        }

                        ImGui::Spacing();

                        if (ImAdd::ButtonAccent("Save Config", ImVec2(ImGui::GetContentRegionAvail().x, 0)))
                        {
                            if (strlen(config_name) > 0)
                            {
                                if (config::save_config(config_name))
                                {
                                    config_list = config::get_config_list();
                                    selected_config = -1;
                                    memset(config_name, 0, sizeof(config_name));
                                    ImGui::SetKeyboardFocusHere(-1);
                                }
                            }
                        }

                        ImGui::Spacing();
                        ImGui::Separator();
                        ImGui::Spacing();

                        const float config_actions_height = 4.0f * ImGui::GetFrameHeightWithSpacing() + 4.0f * style.ItemSpacing.y;
                        const float config_list_height = (std::max)(ImGui::GetTextLineHeightWithSpacing() * 3.0f,
                            ImGui::GetContentRegionAvail().y - config_actions_height);
                        if (ImGui::BeginChild("## Config List", ImVec2(0.0f, config_list_height), ImGuiChildFlags_Borders))
                        {
                            if (config_list.empty())
                            {
                                ImGui::TextDisabled("No configs found");
                            }
                            else
                            {
                                for (size_t i = 0; i < config_list.size(); i++)
                                {
                                    bool is_selected = (selected_config == static_cast<int>(i));
                                    if (ImGui::Selectable(config_list[i].name.c_str(), is_selected))
                                    {
                                        selected_config = static_cast<int>(i);
                                        strncpy_s(config_name, sizeof(config_name), config_list[i].name.c_str(), _TRUNCATE);
                                        if (ImGui::IsItemFocused())
                                        {
                                            ImGui::SetKeyboardFocusHere(-1);
                                        }
                                    }
                                }
                            }
                        }
                        ImGui::EndChild();

                        ImGui::Spacing();

                        if (selected_config >= 0 && selected_config < static_cast<int>(config_list.size()))
                        {
                            if (ImAdd::ButtonAccent("Load Config", ImVec2((ImGui::GetContentRegionAvail().x - style.ItemSpacing.x) / 2, 0)))
                            {
                                config::load_config(config_list[selected_config].name.c_str());
                            }

                            ImGui::SameLine();

                            if (ImAdd::ButtonAccent("Delete Config", ImVec2(ImGui::GetContentRegionAvail().x, 0)))
                            {
                                if (config::delete_config(config_list[selected_config].name))
                                {
                                    config_list = config::get_config_list();
                                    selected_config = -1;
                                    memset(config_name, 0, sizeof(config_name));
                                }
                            }
                        }

                        ImGui::Spacing();

                        if (selected_config >= 0)
                        {
                            if (ImAdd::ButtonAccent("Open File Location", ImVec2(ImGui::GetContentRegionAvail().x, 0)))
                            {
                                config::open_file_location();
                            }
                        }

                        ImGui::Spacing();
                        ImGui::Separator();
                        ImGui::Spacing();

                        if (selected_config >= 0 && selected_config < static_cast<int>(config_list.size()))
                        {
                            bool is_autoload = (external_config::autoload_config == config_list[selected_config].name);
                            if (ImAdd::ButtonAccent(is_autoload ? "Remove Autoload" : "Set Autoload", ImVec2(ImGui::GetContentRegionAvail().x, 0)))
                            {
                                if (is_autoload)
                                    external_config::autoload_config = "";
                                else
                                    external_config::autoload_config = config_list[selected_config].name;
                                external_config::save();
                            }
                        }

                        if (!external_config::autoload_config.empty())
                        {
                            ImGui::TextDisabled("Autoload: %s", external_config::autoload_config.c_str());
                        }

                        ImGui::Spacing();

                        if (ImAdd::ButtonAccent("Reset to Defaults", ImVec2(ImGui::GetContentRegionAvail().x, 0)))
                        {
                            config::reset_to_defaults();
                        }

                        ImAdd::EndChild();
                    }
                    ImGui::EndGroup();

                    ImGui::SameLine(0, style.ItemSpacing.x);

                    ImGui::BeginGroup();
                    if (ImAdd::BeginChild("Settings", ImVec2(group_width, ImGui::GetContentRegionAvail().y)))
                    {
                        ImAdd::CheckBox("Mod Notifier", &settings::modnotifier::enabled);
                        if (ImGui::IsItemHovered())
                            ImGui::SetTooltip("Toast + log (mod-notifier.log) when a known staff userid joins.");
                        ImGui::AlignTextToFramePadding();
                        static ImGuiKey menu_key = ImGuiKey_None;
                        menu_key = keybind::vk_to_imgui_key(settings::menu::menu_keybind);
                        if (ImAdd::KeyBind("## Menu Keybind", &menu_key))
                        {
                            settings::menu::menu_keybind = keybind::imgui_key_to_vk(menu_key);
                        }

                        ImGui::AlignTextToFramePadding();
                        static ImGuiKey panic_key = ImGuiKey_None;
                        panic_key = keybind::vk_to_imgui_key(settings::ui::panic_key);
                        if (ImAdd::KeyBind("## Panic Keybind", &panic_key))
                        {
                            settings::ui::panic_key = keybind::imgui_key_to_vk(panic_key);
                        }
                        ImGui::Spacing();
                        ImGui::Separator();
                        ImGui::Spacing();
                        ImGui::Spacing();
                        ImGui::Separator();
                        ImGui::Spacing();
                        if (ImAdd::ButtonAccent("Unload", ImVec2(ImGui::GetContentRegionAvail().x, 0)))
                        {
                            exit(0);
                        }

                        ImAdd::EndChild();
                    }
                    ImGui::EndGroup();
                }
            }
            ImAdd::EndChild();
        }
        ImGui::End();

    // ESP Preview window removed

    // === Player List Window (styled like Explorer) ===
    if (m_bPlayerListOpen)
    {
        settings::playerlist::enabled = true;
        ImGui::SetNextWindowSize(ImVec2(
            (std::max)(360.0f, (std::min)(750.0f, io.DisplaySize.x - 20.0f)),
            (std::max)(260.0f, (std::min)(500.0f, io.DisplaySize.y - 20.0f))), ImGuiCond_Always);
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Once, ImVec2(0.5f, 0.5f));

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
        bool pl_window = ImGui::Begin("##PlayerListWnd", &m_bPlayerListOpen, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::PopStyleVar(2);

        if (pl_window)
        {
            clamp_window_to_viewport();
            ImRect window_bb(ImGui::GetCurrentWindow()->Rect());
            if (ImGui::GetCurrentWindow()->Flags & ImGuiWindowFlags_NoBackground)
            {
                ImGuiWindow* window = ImGui::GetCurrentWindow();
                window->DrawList->AddRectFilled(window_bb.Min, window_bb.Max, ImGui::GetColorU32(ImGuiCol_WindowBg));
                if (style.WindowBorderSize > 0.0f)
                {
                    window->DrawList->AddRect(window_bb.Min, window_bb.Max, ImGui::GetColorU32(ImGuiCol_Border), style.WindowRounding, ImDrawFlags_None, style.WindowBorderSize);
                    window->DrawList->AddRect(window_bb.Min + ImVec2(style.WindowBorderSize, style.WindowBorderSize), window_bb.Max - ImVec2(style.WindowBorderSize, style.WindowBorderSize), ImGui::GetColorU32(ImGuiCol_Border), style.WindowRounding, ImDrawFlags_None, style.WindowBorderSize);
                    window->DrawList->AddLine(window_bb.Min + ImVec2(style.WindowBorderSize * 2.0f, style.WindowBorderSize * 2.0f), ImVec2(window_bb.Max.x - style.WindowBorderSize, window_bb.Min.y + style.WindowBorderSize * 2.0f), ImGui::GetColorU32(ImGuiCol_Header), style.WindowBorderSize);
                    window->DrawList->AddLine(window_bb.Min + ImVec2(style.WindowBorderSize * 2.0f, style.WindowBorderSize * 3.0f), ImVec2(window_bb.Max.x - style.WindowBorderSize, window_bb.Min.y + style.WindowBorderSize * 3.0f), ImGui::GetColorU32(ImGuiCol_HeaderActive), style.WindowBorderSize);
                    window->DrawList->AddLine(window_bb.Min + ImVec2(style.WindowBorderSize * 2.0f, style.WindowBorderSize * 4.0f), ImVec2(window_bb.Max.x - style.WindowBorderSize, window_bb.Min.y + style.WindowBorderSize * 4.0f), ImGui::GetColorU32(ImGuiCol_Border), style.WindowBorderSize);
                }
                ImAdd::RenderText(window_bb.Min + ImVec2(style.FramePadding.x + style.WindowBorderSize * 3.0f, style.FramePadding.y + style.WindowBorderSize * 4.0f), "Player List", NULL, false, true);
            }

            ImGui::SetCursorScreenPos(window_bb.Min + ImVec2(style.WindowPadding.x, ImGui::GetFrameHeight() + style.WindowBorderSize * 3.0f + 3.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, style.WindowPadding);
            ImGui::PushStyleVar(ImGuiStyleVar_ChildPadding, ImVec2(style.WindowPadding.x, 4.6f));
            if (ImAdd::BeginChild("pl_body", ImGui::GetContentRegionAvail() - style.WindowPadding))
            {
                std::vector<cache::entity_t> players_snapshot;
                cache::entity_t local_snapshot;
                { std::lock_guard<std::mutex> lock(cache::mtx); players_snapshot = cache::cached_players; local_snapshot = cache::cached_local_player; }

                float left_w = ImTrunc(ImGui::GetContentRegionAvail().x * 0.55f);
                float right_w = ImGui::GetContentRegionAvail().x - left_w - style.ItemSpacing.x;
                float list_h = ImGui::GetContentRegionAvail().y;

                // Re-resolve selected player by name (stable across respawns)
                if (!settings::playerlist::selected_name.empty())
                {
                    bool resolved = false;
                    for (const auto& e : players_snapshot)
                    {
                        if (e.name == settings::playerlist::selected_name)
                        {
                            settings::playerlist::selected_address = e.instance.address;
                            resolved = true;
                            break;
                        }
                    }
                    if (!resolved) settings::playerlist::selected_address = 0;
                }

                // Spectate maintenance: shared implementation (game.cpp),
                // also driven from the render loop while the menu is closed
                // (in-game leaderboard clicks). Semantics unchanged.
                game::spectate_maintain();

                ImGui::PushStyleVar(ImGuiStyleVar_ChildPadding, ImVec2(style.WindowPadding.x, 3.0f));
                if (ImAdd::BeginChild("##PL_List", ImVec2(left_w, list_h)))
                {
                    if (players_snapshot.empty()) { ImGui::TextDisabled("No players found"); }
                    else
                    {
                        bool first_entry = true;
                        for (int i = 0; i < static_cast<int>(players_snapshot.size()); i++)
                        {
                            const auto& entity = players_snapshot[i];
                            if (entity.instance.address == local_snapshot.instance.address) continue;

                            if (!first_entry) ImGui::Separator();
                            first_entry = false;

                            const bool is_spec_target = settings::playerlist::is_spectating
                                && entity.name == settings::playerlist::spectate_target_name;
                            char label[300];
                            snprintf(label, sizeof(label), "%s%s (@%s) | HP: %.0f/%.0f",
                                is_spec_target ? "[SPEC] " : "",
                                entity.display_name.c_str(), entity.name.c_str(),
                                entity.health, entity.max_health);

                            bool is_selected = (!settings::playerlist::selected_name.empty() && entity.name == settings::playerlist::selected_name);
                            ImGui::PushID(i);
                            if (ImGui::Selectable(label, is_selected, ImGuiSelectableFlags_SpanAllColumns))
                            {
                                settings::playerlist::selected_index = i;
                                settings::playerlist::selected_address = entity.instance.address;
                                settings::playerlist::selected_name = entity.name;

                                // Row click toggles spectate on this player (click again to unspectate).
                                game::spectate_toggle(entity.name);
                            }
                            ImGui::PopID();
                        }
                    }
                    ImAdd::EndChild();
                }
                ImGui::PopStyleVar();

                ImGui::SameLine();
                ImAdd::VSeparator(2.0f);
                ImGui::SameLine();

                ImGui::PushStyleVar(ImGuiStyleVar_ChildPadding, ImVec2(style.WindowPadding.x, 3.0f));
                if (ImAdd::BeginChild("##PL_Actions", ImVec2(right_w - 6.0f, list_h)))
                {
                    cache::entity_t sel{}; bool found = false;
                    if (!settings::playerlist::selected_name.empty())
                    {
                        std::lock_guard<std::mutex> lock(cache::mtx);
                        for (const auto& e : cache::cached_players)
                        {
                            if (e.name == settings::playerlist::selected_name)
                            { sel = e; found = true; break; }
                        }
                    }

                    if (!found || settings::playerlist::selected_name.empty()) { ImGui::TextDisabled("Select a player"); }
                    else
                    {
                        ImGui::Text("Name: %s", sel.display_name.c_str());
                        ImGui::Text("User: @%s", sel.name.c_str());
                        ImGui::Text("HP: %.0f / %.0f", sel.health, sel.max_health);

                        ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();

                        // Spectate / Unspectate (shared toggle; when already
                        // spectating someone, the button unspectates them,
                        // matching the previous button semantics exactly).
                        bool is_spec = settings::playerlist::is_spectating;
                        if (ImAdd::ButtonAccent(is_spec ? "Unspectate" : "Spectate", ImVec2(ImGui::GetContentRegionAvail().x, 0)))
                        {
                            game::spectate_toggle(is_spec
                                ? settings::playerlist::spectate_target_name
                                : sel.name);
                        }

                        ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();

                        // Build Stealer (on-demand only; clipboard + Stealers/<user>-build.txt)
                        if (ImAdd::ButtonAccent("Steal Build", ImVec2(ImGui::GetContentRegionAvail().x, 0)))
                        {
                            try
                            {
                                const std::string report = stealers::steal_build_report(sel);
                                stealers::write_report_file(sel.name, "build", report);
                                ImGui::SetClipboardText(report.c_str());
                            }
                            catch (...) {}
                        }

                        // Hair ID Stealer (on-demand only; clipboard + Stealers/<user>-hair.txt)
                        if (ImAdd::ButtonAccent("Steal Hair ID", ImVec2(ImGui::GetContentRegionAvail().x, 0)))
                        {
                            try
                            {
                                const std::string report = stealers::steal_hair_report(sel);
                                stealers::write_report_file(sel.name, "hair", report);
                                ImGui::SetClipboardText(report.c_str());
                            }
                            catch (...) {}
                        }
                    }
                    ImAdd::EndChild();
                }
                ImGui::PopStyleVar();

                ImAdd::EndChild();
            }
            ImGui::PopStyleVar(2);
        }
        ImGui::End();
        if (!m_bPlayerListOpen) settings::playerlist::enabled = false;
    }
    else { settings::playerlist::enabled = false; }

}

void Menu::Shutdown()
{
    if (!m_bInitialized) return;


    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
}

