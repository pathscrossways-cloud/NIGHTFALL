#include "menu.h"
#include <Offsets/Offsets.hpp>

#include <imgui/imgui.h>
#include <imgui/imgui_internal.h>

#include <imgui/backends/imgui_impl_dx11.h>
#include <imgui/backends/imgui_impl_win32.h>

#include <imgui/misc/imgui_freetype.h>

#include "../../render/textures/texture.h"

#include "../../../ext/imgui/addons/imgui_addons.h"
#include "../../../ext/imgui/texteditor.hpp"

#include <settings.h>
#include <cache/cache.h>
#include <gamesupport/gamesupport.h>
#include <gamesupport/LumberTycoon2/lt2.h>
#include <menu/keybind/keybind.h>
#include <features/explorer/explorer.h>
#include <features/explorer/globals.h>
#include <features/deepwoken/deepwoken.h>
#include <features/config/config.h>
#include <cache/custom_entities/custom_entities.h>
#include <memory/memory.h>
#include <game/game.h>
#include <Offsets/Offsets.hpp>
#include <features/avatarmanager/avatarmanager.h>
#include <render/render.h>
#include "../../render/3d/main_api.hpp"
#include "../../render/3d/texture/texture_cache.hpp"
#include "../../ext/font/config/font_config.h"
#include "../../ext/font/tahoma.h"
#include "../../ext/font/sp7.h"

#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <algorithm>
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

namespace
{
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

    void apply_modern_theme(ImGuiStyle& style, float dpi)
    {
        style = ImGuiStyle();
        ImGui::StyleColorsDark();

        if (dpi <= 0.0f)
            dpi = 1.0f;

        // Geometry
        style.WindowRounding = 6.0f;
        style.ChildRounding = 5.0f;
        style.FrameRounding = 4.0f;
        style.PopupRounding = 6.0f;
        style.GrabRounding = 4.0f;
        style.ScrollbarRounding = 6.0f;
        style.TabRounding = 5.0f;

        style.WindowBorderSize = 1.0f;
        style.ChildBorderSize = 1.0f;
        style.FrameBorderSize = 0.0f;
        style.PopupBorderSize = 1.0f;

        style.WindowPadding = ImVec2(10.0f, 10.0f);
        style.ChildPadding = ImVec2(8.0f, 8.0f);
        style.FramePadding = ImVec2(6.0f, 5.0f);
        style.CellPadding = ImVec2(3.0f, 3.0f);
        style.ItemSpacing = ImVec2(8.0f, 8.0f);
        style.ItemInnerSpacing = ImVec2(6.0f, 6.0f);
        style.WindowMinSize = ImVec2(0.0f, 0.0f);
        style.ScrollbarSize = 7.0f;
        style.GrabMinSize = 10.0f;

        // Palette - charcoal surfaces with an indigo accent
        style.Colors[ImGuiCol_WindowBg] = ImAdd::HexToColorVec4(0x0E1016);
        style.Colors[ImGuiCol_ChildBg] = ImAdd::HexToColorVec4(0x14161D);
        style.Colors[ImGuiCol_PopupBg] = ImAdd::HexToColorVec4(0x14161D);
        style.Colors[ImGuiCol_MenuBarBg] = ImAdd::HexToColorVec4(0x12141A);

        style.Colors[ImGuiCol_Text] = ImAdd::HexToColorVec4(0xE8EAF2);
        style.Colors[ImGuiCol_TextDisabled] = ImAdd::HexToColorVec4(0x8A90A2);

        style.Colors[ImGuiCol_Border] = ImAdd::HexToColorVec4(0x262B36);
        style.Colors[ImGuiCol_BorderShadow] = ImAdd::HexToColorVec4(0x000000, 0.0f);
        style.Colors[ImGuiCol_Separator] = ImAdd::HexToColorVec4(0x262B36);
        style.Colors[ImGuiCol_SeparatorHovered] = ImAdd::HexToColorVec4(0x3A4152);
        style.Colors[ImGuiCol_SeparatorActive] = ImAdd::HexToColorVec4(0x7C5CFF);

        style.Colors[ImGuiCol_FrameBg] = ImAdd::HexToColorVec4(0x191C24);
        style.Colors[ImGuiCol_FrameBgHovered] = ImAdd::HexToColorVec4(0x1F2430);
        style.Colors[ImGuiCol_FrameBgActive] = ImAdd::HexToColorVec4(0x252B39);

        style.Colors[ImGuiCol_Button] = ImAdd::HexToColorVec4(0x1A1E27);
        style.Colors[ImGuiCol_ButtonHovered] = ImAdd::HexToColorVec4(0x222836);
        style.Colors[ImGuiCol_ButtonActive] = ImAdd::HexToColorVec4(0x2A3142);

        style.Colors[ImGuiCol_Header] = ImAdd::HexToColorVec4(0x2A2340);
        style.Colors[ImGuiCol_HeaderHovered] = ImAdd::HexToColorVec4(0x362D52);
        style.Colors[ImGuiCol_HeaderActive] = ImAdd::HexToColorVec4(0x7C5CFF);

        style.Colors[ImGuiCol_SliderGrab] = ImAdd::HexToColorVec4(0x7C5CFF);
        style.Colors[ImGuiCol_SliderGrabActive] = ImAdd::HexToColorVec4(0xA78BFA);

        style.Colors[ImGuiCol_Tab] = ImAdd::HexToColorVec4(0x0E1016);
        style.Colors[ImGuiCol_TabHovered] = ImAdd::HexToColorVec4(0x1A1E27);
        style.Colors[ImGuiCol_TabSelected] = ImAdd::HexToColorVec4(0x14161D);
        style.Colors[ImGuiCol_TabSelectedOverline] = ImAdd::HexToColorVec4(0x7C5CFF);
        style.Colors[ImGuiCol_TabDimmed] = ImAdd::HexToColorVec4(0x0E1016);
        style.Colors[ImGuiCol_TabDimmedSelected] = ImAdd::HexToColorVec4(0x14161D);

        style.Colors[ImGuiCol_ScrollbarBg] = ImAdd::HexToColorVec4(0x0E1016, 0.0f);
        style.Colors[ImGuiCol_ScrollbarGrab] = ImAdd::HexToColorVec4(0x2A3040);
        style.Colors[ImGuiCol_ScrollbarGrabHovered] = ImAdd::HexToColorVec4(0x353C4E);
        style.Colors[ImGuiCol_ScrollbarGrabActive] = ImAdd::HexToColorVec4(0x7C5CFF);

        style.Colors[ImGuiCol_CheckMark] = ImAdd::HexToColorVec4(0xFFFFFF);
        style.Colors[ImGuiCol_TextSelectedBg] = ImAdd::HexToColorVec4(0x7C5CFF, 0.35f);
        style.Colors[ImGuiCol_NavCursor] = ImAdd::HexToColorVec4(0x7C5CFF);
        style.Colors[ImGuiCol_NavWindowingHighlight] = ImAdd::HexToColorVec4(0x7C5CFF, 0.70f);
        style.Colors[ImGuiCol_ModalWindowDimBg] = ImAdd::HexToColorVec4(0x000000, 0.55f);

        style.Colors[ImGuiCol_FrameBgShadow] = ImAdd::HexToColorVec4(0x000000, 0.38f);
        style.Colors[ImGuiCol_ButtonShadow] = ImAdd::HexToColorVec4(0xFFFFFF, 0.035f);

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


void Menu::DrawWatermark()
{
    if (!settings::menu::watermark)
        return;

    ImGuiStyle& style = ImGui::GetStyle();

    // Build watermark text from enabled elements
    static const char* separators[] = { " | ", " - ", " / ", " :: ", "  ", " \xC2\xB7 " };
    const char* sep = separators[std::clamp(settings::watermark::separator_type, 0, 5)];

    std::string wm_text;
    auto append = [&](const std::string& s) {
        if (s.empty()) return;
        if (!wm_text.empty()) wm_text += sep;
        wm_text += s;
    };

    if (settings::watermark::show_cheat_name)
        append(external_config::cheat_name);

    if (settings::watermark::show_display_name || settings::watermark::show_username)
    {
        std::string player_str;
        if (cache::cached_local_player.instance.address != 0)
        {
            if (settings::watermark::show_display_name && !cache::cached_local_player.display_name.empty())
                player_str = cache::cached_local_player.display_name;
            if (settings::watermark::show_username && !cache::cached_local_player.name.empty())
            {
                if (!player_str.empty())
                    player_str += " (@" + cache::cached_local_player.name + ")";
                else
                    player_str = "@" + cache::cached_local_player.name;
            }
        }
        append(player_str);
    }

    if (settings::watermark::show_fps)
        append(std::to_string(static_cast<int>(ImGui::GetIO().Framerate)) + " fps");

    if (settings::watermark::show_server_ip)
    {
        try
        {
            if (game::datamodel.address)
            {
                std::string ip = memory->read_string(game::datamodel.address + Offsets::DataModel::ServerIP);
                if (!ip.empty() && ip != "Unknown")
                {
                    // Replace | separator with :
                    for (auto& c : ip)
                        if (c == '|') c = ':';
                    append(ip);
                }
            }
        }
        catch (...) {}
    }

    if (wm_text.empty()) wm_text = external_config::cheat_name;

    // Calculate color
    ImU32 text_col;
    if (settings::watermark::rainbow)
    {
        float t = static_cast<float>(ImGui::GetTime()) * settings::watermark::rainbow_speed;
        float r = sinf(t) * 0.5f + 0.5f;
        float g = sinf(t + 2.094f) * 0.5f + 0.5f;
        float b = sinf(t + 4.189f) * 0.5f + 0.5f;
        text_col = IM_COL32(static_cast<int>(r * 255), static_cast<int>(g * 255), static_cast<int>(b * 255), 255);
    }
    else
    {
        text_col = ImGui::ColorConvertFloat4ToU32({
            settings::watermark::text_color[0],
            settings::watermark::text_color[1],
            settings::watermark::text_color[2],
            settings::watermark::text_color[3]
        });
    }

    float text_width = ImGui::CalcTextSize(wm_text.c_str()).x;
    float wm_width = text_width + style.FramePadding.x * 2.0f + style.CellPadding.x * 2.0f + 8.0f;
    float wm_height = ImGui::GetFrameHeight() + style.CellPadding.y * 2.0f + style.WindowBorderSize * 5.0f;

    // Draggable when menu is open, fixed when closed
    ImGuiWindowFlags wm_flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNav;
    if (!m_bMenuVisible)
        wm_flags |= ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs;

    ImGui::SetNextWindowSize(ImVec2(wm_width, wm_height), ImGuiCond_Always);
    if (!settings::watermark::pos_initialized)
    {
        ImGui::SetNextWindowPos(ImVec2(settings::watermark::pos_x, settings::watermark::pos_y), ImGuiCond_Always);
        settings::watermark::pos_initialized = true;
    }

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    bool wm_open = ImGui::Begin("##Watermark", (bool*)0, wm_flags);
    ImGui::PopStyleVar(2);

    if (wm_open)
    {
        // Save position for next launch
        ImVec2 pos = ImGui::GetWindowPos();
        settings::watermark::pos_x = pos.x;
        settings::watermark::pos_y = pos.y;

        ImRect window_bb(ImGui::GetCurrentWindow()->Rect());
        ImGuiWindow* window = ImGui::GetCurrentWindow();

        // Soft drop shadow behind the card
        draw_soft_shadow(ImGui::GetBackgroundDrawList(), window_bb, style.WindowRounding, 0.9f);

        // Card background
        window->DrawList->AddRectFilled(window_bb.Min, window_bb.Max, IM_COL32(14, 16, 22, 238), style.WindowRounding);
        window->DrawList->AddRect(window_bb.Min, window_bb.Max, ImGui::GetColorU32(ImGuiCol_Border), style.WindowRounding, ImDrawFlags_None, 1.0f);

        // Left accent bar (rainbow aware)
        ImU32 accent_col = ImGui::GetColorU32(ImGuiCol_HeaderActive);
        if (settings::watermark::rainbow)
        {
            float t = static_cast<float>(ImGui::GetTime()) * settings::watermark::rainbow_speed;
            accent_col = IM_COL32(
                static_cast<int>((sinf(t) * 0.5f + 0.5f) * 255),
                static_cast<int>((sinf(t + 2.094f) * 0.5f + 0.5f) * 255),
                static_cast<int>((sinf(t + 4.189f) * 0.5f + 0.5f) * 255),
                255);
        }
        window->DrawList->AddRectFilled(
            ImVec2(window_bb.Min.x + 1.0f, window_bb.Min.y + 1.0f),
            ImVec2(window_bb.Min.x + 4.0f, window_bb.Max.y - 1.0f),
            accent_col,
            style.WindowRounding, ImDrawFlags_RoundCornersLeft);

        // Subtle top highlight
        window->DrawList->AddLine(window_bb.Min + ImVec2(6.0f, 1.0f), ImVec2(window_bb.Max.x - 6.0f, window_bb.Min.y + 1.0f), IM_COL32(255, 255, 255, 18), 1.0f);

        // Text
        ImVec2 text_pos = window_bb.Min + ImVec2(style.FramePadding.x + style.CellPadding.x + 8.0f, style.CellPadding.y + style.WindowBorderSize * 4.0f);

        // Outline
        window->DrawList->AddText(text_pos + ImVec2(1, 1), IM_COL32(0, 0, 0, 180), wm_text.c_str());
        window->DrawList->AddText(text_pos + ImVec2(-1, -1), IM_COL32(0, 0, 0, 180), wm_text.c_str());
        window->DrawList->AddText(text_pos + ImVec2(1, -1), IM_COL32(0, 0, 0, 180), wm_text.c_str());
        window->DrawList->AddText(text_pos + ImVec2(-1, 1), IM_COL32(0, 0, 0, 180), wm_text.c_str());
        // Main text
        window->DrawList->AddText(text_pos, text_col, wm_text.c_str());
    }
    ImGui::End();
}

void Menu::DrawKeybindList()
{
    if (!settings::ui::keybinds)
        return;

    struct entry_t
    {
        const char* name;
        int key;
        int mode;
    };

    std::vector<entry_t> entries;
    auto add = [&](const char* name, bool enabled, int key, int mode)
    {
        if (enabled)
            entries.push_back({ name, key, mode });
    };

    add("Speedhack", settings::movement::speedhack::enabled, settings::movement::speedhack::keybind, settings::movement::speedhack::activation_mode);
    add("Jump Power", settings::movement::jumphack::enabled, settings::movement::jumphack::keybind, settings::movement::jumphack::activation_mode);
    add("Fly", settings::movement::flyhack::enabled, settings::movement::flyhack::keybind, settings::movement::flyhack::activation_mode);
    add("Freeze Player", settings::exploits::freezeplayer::enabled, settings::exploits::freezeplayer::keybind, settings::exploits::freezeplayer::activation_mode);

    if (entries.empty())
        return;

    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* draw = ImGui::GetBackgroundDrawList();

    const float pad = 10.0f;
    const float row_h = ImGui::GetTextLineHeight() + 5.0f;
    const float header_h = ImGui::GetTextLineHeight() + 11.0f;
    const float width = 196.0f;
    const float height = header_h + row_h * static_cast<float>(entries.size()) + row_h + pad + 14.0f;

    const ImVec2 pos(16.0f, io.DisplaySize.y - height - 16.0f);
    const ImVec2 end(pos.x + width, pos.y + height);

    draw->AddRectFilled(pos, end, IM_COL32(14, 16, 22, 228), 6.0f);
    draw->AddRect(pos, end, IM_COL32(38, 43, 54, 255), 6.0f);
    draw->AddRectFilled(pos, ImVec2(pos.x + 3.0f, end.y), IM_COL32(124, 92, 255, 255), 6.0f, ImDrawFlags_RoundCornersLeft);

    draw->AddText(ImVec2(pos.x + pad + 3.0f, pos.y + 6.0f), IM_COL32(167, 139, 250, 255), "KEYBINDS");

    float y = pos.y + header_h;
    draw->AddLine(ImVec2(pos.x + pad, y), ImVec2(end.x - pad, y), IM_COL32(38, 43, 54, 255));
    y += 4.0f;

    for (const auto& entry : entries)
    {
        const char* key_name = keybind::get_key_name(entry.key);
        const char* mode_name = entry.mode == 0 ? "Toggle" : (entry.mode == 1 ? "Hold" : "Always");

        draw->AddText(ImVec2(pos.x + pad + 3.0f, y), IM_COL32(232, 234, 242, 255), entry.name);

        if (entry.key != 0)
        {
            const float key_w = ImGui::CalcTextSize(key_name).x;
            const float mode_w = ImGui::CalcTextSize(mode_name).x;
            draw->AddText(ImVec2(end.x - pad - mode_w, y), IM_COL32(126, 132, 148, 255), mode_name);
            draw->AddText(ImVec2(end.x - pad - mode_w - key_w - 8.0f, y), IM_COL32(167, 139, 250, 255), key_name);
        }
        else
        {
            const float mode_w = ImGui::CalcTextSize(mode_name).x;
            draw->AddText(ImVec2(end.x - pad - mode_w, y), IM_COL32(126, 132, 148, 255), mode_name);
        }

        y += row_h;
    }

    y += 6.0f;
    draw->AddLine(ImVec2(pos.x + pad, y), ImVec2(end.x - pad, y), IM_COL32(38, 43, 54, 255));
    y += 4.0f;

    draw->AddText(ImVec2(pos.x + pad + 3.0f, y), IM_COL32(126, 132, 148, 255), "PANIC");
    const char* panic_name = keybind::get_key_name(settings::ui::panic_key);
    const float panic_w = ImGui::CalcTextSize(panic_name).x;
    draw->AddText(ImVec2(end.x - pad - panic_w, y), IM_COL32(255, 122, 122, 255), panic_name);
}

void Menu::DrawFpsCounter()
{
    if (!settings::ui::fps_counter)
        return;

    static float samples[90] = {};
    static int cursor = 0;
    static float accumulated = 0.0f;
    static float display_fps = 0.0f;

    ImGuiIO& io = ImGui::GetIO();
    const float dt = io.DeltaTime > 0.0f ? io.DeltaTime : 0.0f;

    if (dt > 0.0f)
    {
        samples[cursor] = dt;
        cursor = (cursor + 1) % 90;
        accumulated += dt;
        if (accumulated >= 0.25f)
        {
            display_fps = io.Framerate;
            accumulated = 0.0f;
        }
    }

    ImDrawList* draw = ImGui::GetBackgroundDrawList();
    const ImVec2 pos(io.DisplaySize.x - 166.0f, 16.0f);
    const ImVec2 end(pos.x + 150.0f, pos.y + 62.0f);

    draw->AddRectFilled(pos, end, IM_COL32(14, 16, 22, 210), 6.0f);
    draw->AddRect(pos, end, IM_COL32(38, 43, 54, 255), 6.0f);
    draw->AddRectFilled(pos, ImVec2(end.x, pos.y + 2.0f), IM_COL32(124, 92, 255, 200), 6.0f, ImDrawFlags_RoundCornersTop);

    char fps_buf[32];
    snprintf(fps_buf, sizeof(fps_buf), "%.0f", display_fps);
    draw->AddText(ImGui::GetFont(), ImGui::GetFontSize() * 1.55f, pos + ImVec2(10.0f, 7.0f), IM_COL32(232, 234, 242, 255), fps_buf);
    draw->AddText(pos + ImVec2(10.0f + ImGui::CalcTextSize(fps_buf).x * 1.55f + 4.0f, 14.0f), IM_COL32(126, 132, 148, 255), "FPS");

    // Frametime graph
    const ImVec2 graph_min(pos.x + 8.0f, pos.y + 36.0f);
    const ImVec2 graph_max(end.x - 8.0f, end.y - 8.0f);
    const float graph_w = graph_max.x - graph_min.x;
    const float graph_h = graph_max.y - graph_min.y;

    draw->AddRectFilled(graph_min, graph_max, IM_COL32(20, 23, 31, 180), 3.0f);

    ImVec2 prev(graph_min.x, graph_max.y);
    for (int i = 0; i < 90; ++i)
    {
        const int idx = (cursor + i) % 90;
        const float sample = samples[idx] > 0.0f ? samples[idx] : 1.0f / 240.0f;
        const float norm = ImClamp((sample - 1.0f / 240.0f) / (1.0f / 30.0f - 1.0f / 240.0f), 0.0f, 1.0f);
        const ImVec2 point(graph_min.x + graph_w * (static_cast<float>(i) / 89.0f), graph_max.y - graph_h * norm);
        draw->AddLine(prev, point, IM_COL32(124, 92, 255, 220), 1.0f);
        prev = point;
    }
}

void Menu::HandlePanicKey()
{
    static bool was_down = false;
    const bool is_down = (GetAsyncKeyState(settings::ui::panic_key) & 0x8000) != 0;

    if (is_down && !was_down)
    {
        settings::movement::noclip::enabled = false;
        settings::movement::no_fall::enabled = false;
        settings::movement::infinite_jump::enabled = false;
        settings::movement::speedhack::enabled = false;
        settings::movement::jumphack::enabled = false;
        settings::movement::flyhack::enabled = false;
        settings::movement::tickrate::enabled = false;

        settings::exploits::freezeplayer::enabled = false;

        settings::deepwoken::auto_parry = false;
        settings::deepwoken::auto_dodge = false;
        settings::deepwoken::auto_attack = false;
        settings::deepwoken::m1_hold = false;
        settings::deepwoken::auto_farm = false;
        settings::deepwoken::auto_loot = false;
        settings::deepwoken::auto_campfire = false;
        settings::deepwoken::bring_mobs = false;
    }

    was_down = is_down;
}

void Menu::DrawMenu()
{
    static bool m_bMainWindowOpen = true;
    static bool m_bExplorerWindowOpen = false;
    static bool m_bPlayerListOpen = false;
    ImGuiStyle& style = ImGui::GetStyle();
    ImGuiIO& io = ImGui::GetIO(); (void)io;

    ImGui::SetNextWindowSize(ImVec2(io.DisplaySize.x, ImGui::GetFrameHeight() + style.CellPadding.y * 2.0f + style.WindowBorderSize * 5.0f), ImGuiCond_Always);
    ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    bool menubar_window = ImGui::Begin("paste", (bool*)0, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoResize);
    ImGui::PopStyleVar(2);

    if (menubar_window)
    {
        ImRect window_bb(ImGui::GetCurrentWindow()->Rect());

        if (ImGui::GetCurrentWindow()->Flags & ImGuiWindowFlags_NoBackground)
        {
            ImGuiWindow* window = ImGui::GetCurrentWindow();

            window->DrawList->AddRectFilled(window_bb.Min, window_bb.Max, ImGui::GetColorU32(ImGuiCol_WindowBg), style.WindowRounding);
            window->DrawList->AddRect(window_bb.Min, window_bb.Max, ImGui::GetColorU32(ImGuiCol_Border), style.WindowRounding, ImDrawFlags_None, style.WindowBorderSize);

            // Accent gradient strip along the bottom edge
            const float strip_h = 2.0f;
            window->DrawList->AddRectFilledMultiColor(
                ImVec2(window_bb.Min.x, window_bb.Max.y - strip_h),
                ImVec2(window_bb.Max.x, window_bb.Max.y),
                IM_COL32(124, 92, 255, 255), IM_COL32(167, 139, 250, 255),
                IM_COL32(167, 139, 250, 70), IM_COL32(124, 92, 255, 70));
        }

        ImGui::SetCursorScreenPos(window_bb.Min + ImVec2(0.0f, style.ChildBorderSize));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, style.CellPadding);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, style.CellPadding);
        if (ImGui::BeginChild("body", ImVec2(window_bb.GetWidth(), ImGui::GetFrameHeight() + style.CellPadding.y * 2.0f), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoBackground))
        {

            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, style.FramePadding.y));
            if (ImGui::BeginChild("logo", ImVec2(ImGui::CalcTextSize(PROJECT_NAME).x + 10.0f, ImGui::GetFrameHeight()), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoBackground))
            {
                ImVec2 logo_pos = ImGui::GetCursorScreenPos();
                ImGui::GetWindowDrawList()->AddCircleFilled(
                    ImVec2(logo_pos.x + 3.0f, logo_pos.y + ImGui::GetFontSize() * 0.5f),
                    2.5f, ImGui::GetColorU32(ImGuiCol_HeaderActive));
                draw_wordmark(ImGui::GetWindowDrawList(), logo_pos + ImVec2(10.0f, 0.0f), PROJECT_NAME, 1.0f);
            }
            ImGui::EndChild();
            ImGui::PopStyleVar();

            ImGui::SameLine();
            ImAdd::VSeparator(style.CellPadding.y);
            ImGui::SameLine();

            if (ImAdd::ButtonAccent("Main"))
                m_bMainWindowOpen = !m_bMainWindowOpen;
            m_bMenuVisible = m_bMainWindowOpen;
            ImGui::SameLine();
            if (ImAdd::ButtonAccent("Explorer"))
                m_bExplorerWindowOpen = !m_bExplorerWindowOpen;
            ImGui::SameLine();
            if (ImAdd::ButtonAccent("Players"))
                m_bPlayerListOpen = !m_bPlayerListOpen;
        }
        ImGui::EndChild();
        ImGui::PopStyleVar(2);
    }
    ImGui::End();

    if (m_bMainWindowOpen)
    {
        ImGui::SetNextWindowSize(ImVec2(487, 588), ImGuiCond_Once);
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Once, ImVec2(0.5f, 0.5f));

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
        bool main_window = ImGui::Begin("NIGHTFALL - Menu", &m_bMainWindowOpen, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoResize);
        ImGui::PopStyleVar(2);

        if (main_window)
        {
            ImRect window_bb(ImGui::GetCurrentWindow()->Rect());

            if (ImGui::GetCurrentWindow()->Flags & ImGuiWindowFlags_NoBackground)
            {
                ImGuiWindow* window = ImGui::GetCurrentWindow();

                draw_soft_shadow(ImGui::GetBackgroundDrawList(), window_bb, style.WindowRounding, 1.0f);

                window->DrawList->AddRectFilled(window_bb.Min, window_bb.Max, ImGui::GetColorU32(ImGuiCol_WindowBg), style.WindowRounding);
                window->DrawList->AddRect(window_bb.Min, window_bb.Max, ImGui::GetColorU32(ImGuiCol_Border), style.WindowRounding, ImDrawFlags_None, style.WindowBorderSize);

                // Accent gradient strip along the top edge
                const float strip_h = 2.0f;
                window->DrawList->AddRectFilledMultiColor(
                    ImVec2(window_bb.Min.x, window_bb.Min.y),
                    ImVec2(window_bb.Max.x, window_bb.Min.y + strip_h),
                    IM_COL32(124, 92, 255, 255), IM_COL32(167, 139, 250, 255),
                    IM_COL32(167, 139, 250, 70), IM_COL32(124, 92, 255, 70));

                draw_wordmark(window->DrawList, window_bb.Min + ImVec2(style.FramePadding.x + style.WindowBorderSize * 3.0f, style.FramePadding.y + style.WindowBorderSize * 4.0f), PROJECT_NAME, 1.08f);

                if (settings::ui::fps_counter)
                {
                    char fps_buf[48];
                    snprintf(fps_buf, sizeof(fps_buf), "%.0f FPS", io.Framerate);
                    const ImVec2 fps_size = ImGui::CalcTextSize(fps_buf);
                    window->DrawList->AddText(
                        ImVec2(window_bb.Max.x - fps_size.x - style.WindowPadding.x, window_bb.Min.y + style.FramePadding.y + style.WindowBorderSize * 4.0f),
                        ImGui::GetColorU32(ImGuiCol_TextDisabled), fps_buf);
                }
            }

            static int tab_index = 0;

            ImGui::SetCursorScreenPos(window_bb.Min + ImVec2(style.WindowPadding.x, ImGui::GetFrameHeight() + style.WindowBorderSize * 3.0f));

            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, style.WindowPadding);

            ImGui::PushStyleVar(ImGuiStyleVar_ChildPadding, style.WindowPadding);
            std::vector<const char*> tab_names;
            if (game::is_lumber_tycoon_2)
                tab_names = { "Visuals", "LT2", "Movement", "Settings" };
            else if (game::is_deepwoken)
                tab_names = { "Deepwoken", "Visuals", "Movement", "Settings" };
            else
                tab_names = { "Visuals", "Movement", "Settings" };

            bool main_content_child = ImAdd::BeginChild("body", tab_names, &tab_index, ImGui::GetContentRegionAvail() - style.WindowPadding);
            ImGui::PopStyleVar(2);

            if (main_content_child)
            {
                float group_width = ImTrunc((ImGui::GetContentRegionAvail().x - style.ItemSpacing.x) / 2);
                float group_height = ImTrunc((ImGui::GetContentRegionAvail().y - style.ItemSpacing.y) / 2);

                // Remap tab_index based on game mode
                int logical_tab = 2;
                if (game::is_lumber_tycoon_2) {
                    // LT2 tabs: { "Visuals", "LT2", "Movement", "Settings" }
                    if (tab_index == 0) logical_tab = 2;
                    else if (tab_index == 1) logical_tab = 5;
                    else if (tab_index == 2) logical_tab = 3;
                    else if (tab_index == 3) logical_tab = 4;
                } else if (game::is_deepwoken) {
                    // Deepwoken tabs: { "Deepwoken", "Visuals", "Movement", "Settings" }
                    if (tab_index == 0) logical_tab = 6;
                    else if (tab_index == 1) logical_tab = 2;
                    else if (tab_index == 2) logical_tab = 3;
                    else if (tab_index == 3) logical_tab = 4;
                } else {
                    // Generic tabs: { "Visuals", "Movement", "Settings" }
                    logical_tab = tab_index + 2;
                }

                if (logical_tab == 2)
                {
                    float group_width = ImTrunc((ImGui::GetContentRegionAvail().x - style.ItemSpacing.x) / 2);

                    static int enemy_client_settings_tab = 0;

                    ImGui::BeginGroup();

                    if (ImAdd::BeginChild("group1", { "Enemy", "Client", "Settings" }, &enemy_client_settings_tab, ImVec2(group_width, 0.0f)))
                    {
                        if (enemy_client_settings_tab == 0)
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
                        else if (enemy_client_settings_tab == 1)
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
                        else if (enemy_client_settings_tab == 2)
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
                            ImAdd::CheckBox("Ignore Whitelisted", &settings::visuals::ignore_whitelisted);

                            ImAdd::CheckBox("Max Distance", &settings::visuals::max_distance_enabled);
                            if (settings::visuals::max_distance_enabled)
                            {
                                ImAdd::SliderFloat("Max Dist", &settings::visuals::max_distance, 1.0f, 5000.0f, "%.0f studs");
                                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
                                ImGui::InputFloat("## max_dist_input", &settings::visuals::max_distance, 10.0f, 100.0f, "%.0f");
                                if (settings::visuals::max_distance < 1.0f) settings::visuals::max_distance = 1.0f;
                            }

                            ImAdd::CheckBox("Debug Wallcheck", &settings::visuals::debug_wallcheck);

                            ImAdd::CheckBox("Enable Radar", &settings::visuals::radar_enabled);
                            if (settings::visuals::radar_enabled)
                            {
                                ImAdd::SliderFloat("Radar Size", &settings::visuals::radar_size, 50.0f, 300.0f, "%.0f");
                            }

                            ImAdd::SliderFloat("Fade In Speed", &settings::visuals::fade_in_speed, 0.1f, 50.0f, "%.1f");
                            ImAdd::SliderFloat("Fade Out Speed", &settings::visuals::fade_out_speed, 0.1f, 50.0f, "%.1f");
                        }
                    }
                    ImAdd::EndChild();

                    ImGui::EndGroup();
                    ImGui::SameLine();
                    ImGui::BeginGroup();

                    if (ImAdd::BeginChild("group3", ImVec2(0.0f, 0.0f)))
                    {
                        ImAdd::CheckBox("Fog", &settings::lighting::fog::enabled);
                        ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth() + style.ChildPadding.x);
                        float fog_color[4] = { settings::lighting::fog::fog_r, settings::lighting::fog::fog_g, settings::lighting::fog::fog_b, 1.0f };
                        ImAdd::ColorEdit4("## fog color", fog_color);
                        settings::lighting::fog::fog_r = fog_color[0];
                        settings::lighting::fog::fog_g = fog_color[1];
                        settings::lighting::fog::fog_b = fog_color[2];

                        ImAdd::CheckBox("Disable Shadows", &settings::lighting::shadows::disable);

                        ImAdd::CheckBox("Exposure", &settings::lighting::exposure::enabled);

                        ImAdd::CheckBox("Clock Time", &settings::lighting::clocktime::enabled);

                        if (settings::lighting::clocktime::enabled)
                        {
                            ImAdd::SliderFloat("Time", &settings::lighting::clocktime::clock_time, 0.0f, 24.0f, "%.1f");
                        }

                        if (settings::lighting::fog::enabled)
                        {
                            ImAdd::SliderFloat("Fog Start", &settings::lighting::fog::fog_start, 0.0f, 1000.0f, "%.1f");
                            ImAdd::SliderFloat("Fog End", &settings::lighting::fog::fog_end, 0.0f, 1000.0f, "%.1f");
                        }

                        if (settings::lighting::exposure::enabled)
                        {
                            ImAdd::SliderFloat("Exposure##lighting", &settings::lighting::exposure::exposure, -10.0f, 10.0f, "%.1f");
                        }

                        ImAdd::EndChild();
                    }

                    ImGui::EndGroup();
                }
                else if (logical_tab == 3)
                {
                    const bool dw_safe = game::is_deepwoken && settings::deepwoken::safe_mode;

                    ImGui::BeginGroup();
                    if (ImAdd::BeginChild("Movement", ImVec2(group_width, ImGui::GetContentRegionAvail().y)))
                    {
                        if (dw_safe)
                        {
                            ImGui::TextColored(ImVec4(0.42f, 0.92f, 0.58f, 1.f), "Deepwoken Server-Safe Mode");
                            ImGui::TextWrapped("Replicated movement writes are disabled while this mode is active. Disable it in Deepwoken > Stealth if you accept the risk.");
                            ImGui::Separator();
                        }

                        ImGui::BeginDisabled(dw_safe);
                        ImAdd::CheckBox("Speed", &settings::movement::speedhack::enabled);
                        ImGui::SameLine();
                        static ImGuiKey speedhack_key = ImGuiKey_None;
                        speedhack_key = keybind::vk_to_imgui_key(settings::movement::speedhack::keybind);
                        if (ImAdd::KeyBind("##speedhack_keybind", &speedhack_key, ImVec2(0, 0), &settings::movement::speedhack::activation_mode))
                        {
                            settings::movement::speedhack::keybind = keybind::imgui_key_to_vk(speedhack_key);
                        }

                        ImAdd::CheckBox("Jump Power", &settings::movement::jumphack::enabled);
                        ImGui::SameLine();
                        static ImGuiKey jumppower_key = ImGuiKey_None;
                        jumppower_key = keybind::vk_to_imgui_key(settings::movement::jumphack::keybind);
                        if (ImAdd::KeyBind("##jumppower_keybind", &jumppower_key, ImVec2(0, 0), &settings::movement::jumphack::activation_mode))
                        {
                            settings::movement::jumphack::keybind = keybind::imgui_key_to_vk(jumppower_key);
                        }

                        ImAdd::CheckBox("Fly", &settings::movement::flyhack::enabled);
                        ImGui::SameLine();
                        static ImGuiKey flyhack_key = ImGuiKey_None;
                        flyhack_key = keybind::vk_to_imgui_key(settings::movement::flyhack::keybind);
                        if (ImAdd::KeyBind("##flyhack_keybind", &flyhack_key, ImVec2(0, 0), &settings::movement::flyhack::activation_mode))
                        {
                            settings::movement::flyhack::keybind = keybind::imgui_key_to_vk(flyhack_key);
                        }

                        ImAdd::CheckBox("Noclip", &settings::movement::noclip::enabled);
                        ImAdd::CheckBox("No Fall##deepwoken", &settings::movement::no_fall::enabled);
                        if (ImGui::IsItemHovered())
                            ImGui::SetTooltip("Deepwoken: clamps downward velocity so long falls do not build lethal impact speed.");
                        ImAdd::CheckBox("Infinite Jump##deepwoken", &settings::movement::infinite_jump::enabled);
                        if (ImGui::IsItemHovered())
                            ImGui::SetTooltip("Deepwoken: repeats synthetic SPACE taps while SPACE is held. Input-only, but still very visible to server-side behavioral checks.");

                        ImAdd::CheckBox("Tickrate", &settings::movement::tickrate::enabled);
                        ImAdd::CheckBox("Gravity", &settings::movement::gravity::enabled);
                        ImAdd::CheckBox("No Jump Cooldown", &settings::movement::nojumpcooldown::enabled);

                        ImAdd::CheckBox("Freeze Player", &settings::exploits::freezeplayer::enabled);
                        ImGui::SameLine();
                        static ImGuiKey freeze_key = ImGuiKey_None;
                        freeze_key = keybind::vk_to_imgui_key(settings::exploits::freezeplayer::keybind);
                        if (ImAdd::KeyBind("## Freeze Keybind", &freeze_key, ImVec2(0, 0), &settings::exploits::freezeplayer::activation_mode))
                        {
                            settings::exploits::freezeplayer::keybind = keybind::imgui_key_to_vk(freeze_key);
                        }

                        ImGui::EndDisabled();

                        ImAdd::CheckBox("Anti AFK", &settings::exploits::antiafk::enabled);

                        ImAdd::EndChild();
                    }

                    ImGui::SameLine();

                    if (ImAdd::BeginChild("Movement Settings", ImVec2(group_width, ImGui::GetContentRegionAvail().y)))
                    {
                        ImGui::TextDisabled("Deepwoken movement");
                        ImGui::Separator();

                        if (settings::movement::speedhack::enabled)
                        {
                            ImGui::Text("Speed Mode");
                            ImAdd::Combo("##speedhack_mode", &settings::movement::speedhack::mode, { "Velocity", "WalkSpeed" });
                            ImAdd::SliderFloat("Speed", &settings::movement::speedhack::speed, 1.0f, 1000.0f, "%.1f");
                        }

                        if (settings::movement::jumphack::enabled)
                        {
                            ImAdd::SliderFloat("Jump Power", &settings::movement::jumphack::value, 50.0f, 300.0f, "%.1f");
                        }

                        if (settings::movement::gravity::enabled)
                        {
                            ImAdd::SliderFloat("Gravity", &settings::movement::gravity::value, 0.0f, 400.0f, "%.1f");
                        }

                        if (settings::movement::flyhack::enabled)
                        {
                            ImGui::Text("Fly Mode");
                            ImAdd::Combo("##flyhack_mode", &settings::movement::flyhack::mode, { "Velocity", "Position", "CFrame" });
                            ImAdd::SliderFloat("Fly Speed", &settings::movement::flyhack::speed, 1.0f, 1000.0f, "%.1f");
                        }

                        if (settings::movement::tickrate::enabled)
                        {
                            ImAdd::SliderFloat("Tickrate", &settings::movement::tickrate::value, 0.0f, 1000.0f, "%.1f");
                        }

                        if (dw_safe)
                        {
                            ImGui::Spacing();
                            ImGui::TextColored(ImVec4(0.42f, 0.92f, 0.58f, 1.f), "Safe Mode is active.");
                            ImGui::TextWrapped("Speed, jump power, fly, noclip, no-fall, infinite jump, tickrate, gravity, no-jump-cooldown and freeze-player are forced off in Deepwoken. This is the lowest-risk configuration.");
                        }

                        if (settings::movement::no_fall::enabled)
                        {
                            ImGui::Spacing();
                            ImGui::TextWrapped("No Fall writes the local HumanoidRootPart velocity only while falling. It is a replicated write and is off in Input-Only/Safe Mode.");
                        }

                        if (settings::movement::infinite_jump::enabled)
                        {
                            ImGui::Spacing();
                            ImGui::TextWrapped("Infinite Jump repeats synthetic SPACE taps while SPACE is held. It does not write Humanoid.Jump, but repeated airborne jumps are still detectable.");
                        }

                        ImAdd::EndChild();
                    }

                    ImGui::EndGroup();
                }
                else if (logical_tab == 4)
                {
                    float group_width = ImTrunc((ImGui::GetContentRegionAvail().x - style.ItemSpacing.x) / 2);

                    ImGui::BeginGroup();
                    if (ImAdd::BeginChild("Settings", ImVec2(group_width, ImGui::GetContentRegionAvail().y)))
                    {
                        ImGui::AlignTextToFramePadding();
                        static ImGuiKey menu_key = ImGuiKey_None;
                        menu_key = keybind::vk_to_imgui_key(settings::menu::menu_keybind);
                        if (ImAdd::KeyBind("## Menu Keybind", &menu_key))
                        {
                            settings::menu::menu_keybind = keybind::imgui_key_to_vk(menu_key);
                        }

                        ImAdd::CheckBox("Watermark", &settings::menu::watermark);

                        if (settings::menu::watermark)
                        {
                            ImGui::Text("Elements:");
                            ImAdd::CheckBox("Cheat Name", &settings::watermark::show_cheat_name);
                            ImAdd::CheckBox("Display Name", &settings::watermark::show_display_name);
                            ImAdd::CheckBox("Username", &settings::watermark::show_username);
                            ImAdd::CheckBox("FPS", &settings::watermark::show_fps);
                                ImAdd::CheckBox("Server IP", &settings::watermark::show_server_ip);

                            ImGui::Spacing();
                            ImGui::Text("Separator:");
                            ImAdd::Combo("##wm_sep", &settings::watermark::separator_type, std::vector<const char*>({ " | ", " - ", " / ", " :: ", "   ", " \xC2\xB7 " }));

                            ImGui::Spacing();
                            ImAdd::CheckBox("Rainbow", &settings::watermark::rainbow);
                            if (settings::watermark::rainbow)
                            {
                                ImAdd::SliderFloat("Speed", &settings::watermark::rainbow_speed, 0.1f, 5.0f, "%.1f");
                            }
                            else
                            {
                                ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth() + style.ChildPadding.x);
                                ImAdd::ColorEdit4("##wm_color", settings::watermark::text_color);
                            }
                            ImGui::Spacing();
                            ImGui::Separator();
                            ImGui::Spacing();
                        }

                        ImAdd::CheckBox("Streamproof", &settings::menu::streamproof);
                        ImAdd::CheckBox("V-Sync", &settings::menu::vsync);
                        ImAdd::CheckBox("Keybind List", &settings::ui::keybinds);
                        ImAdd::CheckBox("FPS Counter", &settings::ui::fps_counter);
                        ImGui::AlignTextToFramePadding();
                        static ImGuiKey panic_key = ImGuiKey_None;
                        panic_key = keybind::vk_to_imgui_key(settings::ui::panic_key);
                        if (ImAdd::KeyBind("## Panic Keybind", &panic_key))
                        {
                            settings::ui::panic_key = keybind::imgui_key_to_vk(panic_key);
                        }
                        if (ImAdd::CheckBox("Hide Console After Startup", &external_config::hide_console))
                        {
                            external_config::save();
                        }
                        ImAdd::CheckBox("Performance Mode", &settings::menu::performance_mode);
                        ImAdd::CheckBox("Cilent uncap fps", &settings::cilent::fpscaps::enabled);
                        ImGui::Spacing();
                        ImGui::Separator();
                        ImGui::Spacing();
                        ImAdd::CheckBox("Show Custom Entities", &settings::custom_entities::show_custom_entities);
                        ImAdd::CheckBox("Auto Refresh", &settings::custom_entities::auto_refresh);
                        if (settings::custom_entities::auto_refresh)
                        {
                            ImAdd::SliderFloat("Refresh Rate", &settings::custom_entities::refresh_rate, 0.001f, 1.0f, "%.3f");
                        }
                        static char path_input[256];
                        strncpy_s(path_input, settings::custom_entities::current_input.c_str(), sizeof(path_input));
                        if (ImGui::InputText("Path", path_input, sizeof(path_input)))
                        {
                            settings::custom_entities::current_input = path_input;
                        }
                        if (ImGui::Button("Set"))
                        {
                            custom_entities::set_container(settings::custom_entities::current_input);
                        }
                        ImGui::Text("Entities:");
                        std::vector<settings::custom_entities::custom_container_t> containers_snapshot;
                        {
                            std::lock_guard<std::mutex> lock(custom_entities::containers_mtx);
                            containers_snapshot = settings::custom_entities::containers;
                        }
                        for (const auto& container : containers_snapshot)
                        {
                            ImGui::Text(container.path.c_str());
                        }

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

                    ImGui::SameLine(0, style.ItemSpacing.x);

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

                        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
                        bool input_active = ImGui::InputText("## Config Name", config_name, sizeof(config_name));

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

                        if (ImGui::BeginChild("## Config List", ImVec2(0, ImGui::GetContentRegionAvail().y - ImGui::GetFontSize() - style.ItemSpacing.y * 2 - 60), true))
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
                }
                else if (logical_tab == 5)
                {
                    // LT2 Game Support Tab Ã¢â‚¬â€ Teleport only
                    float group_width = ImTrunc((ImGui::GetContentRegionAvail().x - style.ItemSpacing.x) / 2);

                    ImGui::BeginGroup();

                    if (ImAdd::BeginChild("LT2 Teleport", ImVec2(group_width, ImGui::GetContentRegionAvail().y)))
                    {
                        ImGui::Text("Teleport Locations");
                        ImGui::Separator();

                        const auto& locations = lt2::get_teleport_locations();
                        for (size_t i = 0; i < locations.size(); i++)
                        {
                            if (ImGui::Button(locations[i].name, ImVec2(ImGui::GetContentRegionAvail().x, 0)))
                            {
                                lt2::teleport_to(locations[i].position);
                            }
                        }
                    }
                    ImAdd::EndChild();

                    ImGui::EndGroup();
                }
                else if (logical_tab == 6)
                {
                    deepwoken::draw_menu();
                }
            }
            ImAdd::EndChild();
        }
        ImGui::End();
    }

    if (m_bExplorerWindowOpen)
    {
        ImGui::SetNextWindowSize(ImVec2(800, 600), ImGuiCond_Always);
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Once, ImVec2(0.5f, 0.5f));

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
        bool explorer_window = ImGui::Begin("Explorer", &m_bExplorerWindowOpen, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoResize);
        ImGui::PopStyleVar(2);

        if (explorer_window)
        {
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

                ImAdd::RenderText(window_bb.Min + ImVec2(style.FramePadding.x + style.WindowBorderSize * 3.0f, style.FramePadding.y + style.WindowBorderSize * 4.0f), "Explorer", NULL, false, true);
            }

            ImGui::SetCursorScreenPos(window_bb.Min + ImVec2(style.WindowPadding.x, ImGui::GetFrameHeight() + style.WindowBorderSize * 3.0f + 3.0f));

            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, style.WindowPadding);
            ImGui::PushStyleVar(ImGuiStyleVar_ChildPadding, ImVec2(style.WindowPadding.x, 4.6f));
            if (ImAdd::BeginChild("explorer_body", ImGui::GetContentRegionAvail() - style.WindowPadding))
            {

                float bottom_height = ImGui::GetFontSize() * 12.0f;

                const float bottom_gap = 3.0f;
                float available_height = ImGui::GetContentRegionAvail().y - bottom_gap;
                float explorer_height = available_height - bottom_height - style.ItemSpacing.y;

                if (explorer_height > 0 && available_height > 0 && bottom_height > 0)
                {

                    ImGui::PushStyleVar(ImGuiStyleVar_ChildPadding, ImVec2(style.WindowPadding.x, 3.0f));
                    if (ImAdd::BeginChild("Explorer", ImVec2(0, explorer_height)))
                    {
                        if (explorer::explorer && !explorer::explorer->is_refreshing.load())
                        {
                            if (explorer::explorer->root)
                            {
                                try
                                {
                                    explorer::explorer->render_node(explorer::explorer->root);
                                }
                                catch (...)
                                {
                                    ImGui::TextDisabled("Error rendering explorer tree");
                                }
                            }
                            else
                            {
                                ImGui::TextDisabled("No game instance found");
                            }
                        }
                        else if (explorer::explorer && explorer::explorer->is_refreshing.load())
                        {
                            ImGui::TextDisabled("Refreshing...");
                        }
                        else
                        {
                            ImGui::TextDisabled("Explorer not initialized");
                        }
                        ImAdd::EndChild();
                        ImGui::PopStyleVar();
                    }

                }

                ImGui::PushStyleVar(ImGuiStyleVar_ChildPadding, ImVec2(style.WindowPadding.x, 3.0f));
                if (ImAdd::BeginChild("Settings", ImVec2(0, bottom_height)))
                {
                    if (explorer::explorer && !explorer::explorer->is_refreshing.load())
                    {
                        try
                        {
                            explorer::explorer->render_settings();
                            explorer::explorer->render_properties();
                        }
                        catch (...)
                        {
                            ImGui::TextDisabled("Error rendering explorer settings/properties");
                        }
                    }
                    else if (explorer::explorer && explorer::explorer->is_refreshing.load())
                    {
                        ImGui::TextDisabled("Refreshing...");
                    }
                    else
                    {
                        ImGui::TextDisabled("Explorer not initialized");
                    }
                    ImAdd::EndChild();
                }
                ImGui::PopStyleVar();
            }
            ImGui::EndChild();
            ImGui::PopStyleVar(2);
        }
        ImGui::End();
    }

    // ESP Preview window removed

    // === Player List Window (styled like Explorer) ===
    if (m_bPlayerListOpen)
    {
        settings::playerlist::enabled = true;
        ImGui::SetNextWindowSize(ImVec2(750, 500), ImGuiCond_Once);
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f + 50, io.DisplaySize.y * 0.5f), ImGuiCond_Once, ImVec2(0.5f, 0.5f));

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
        bool pl_window = ImGui::Begin("##PlayerListWnd", &m_bPlayerListOpen, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::PopStyleVar(2);

        if (pl_window)
        {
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

                // Spectate: continuously re-apply CameraSubject for target (survives respawn)
                if (settings::playerlist::is_spectating && !settings::playerlist::spectate_target_name.empty() && game::camera != 0)
                {
                    for (const auto& e : players_snapshot)
                    {
                        if (e.name == settings::playerlist::spectate_target_name)
                        {
                            auto hi = e.parts.find("Head");
                            if (hi == e.parts.end() || !hi->second.address)
                                hi = e.parts.find("HumanoidRootPart");
                            if (hi != e.parts.end() && hi->second.address)
                            {
                                try { memory->write<std::uint64_t>(game::camera + Offsets::Camera::CameraSubject, hi->second.address); } catch (...) {}
                            }
                            break;
                        }
                    }
                }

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

                            bool wl = settings::playerlist::whitelist.count(entity.name) > 0;
                            bool is_tgt = (!settings::playerlist::target_name.empty() && entity.name == settings::playerlist::target_name);
                            char label[300];
                            snprintf(label, sizeof(label), "%s%s%s (@%s) | HP: %.0f/%.0f",
                                is_tgt ? "[TGT] " : "",
                                wl ? "[WL] " : "",
                                entity.display_name.c_str(), entity.name.c_str(),
                                entity.health, entity.max_health);

                            bool is_selected = (!settings::playerlist::selected_name.empty() && entity.name == settings::playerlist::selected_name);
                            ImGui::PushID(i);
                            if (is_tgt) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.4f, 0.4f, 1.0f));
                            else if (wl) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.3f, 1.0f, 0.3f, 1.0f));
                            if (ImGui::Selectable(label, is_selected, ImGuiSelectableFlags_SpanAllColumns))
                            {
                                settings::playerlist::selected_index = i;
                                settings::playerlist::selected_address = entity.instance.address;
                                settings::playerlist::selected_name = entity.name;
                            }
                            if (is_tgt || wl) ImGui::PopStyleColor();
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
                        math::vector3 tp{}; bool has_tp = false;
                        { auto rit = sel.parts.find("HumanoidRootPart"); if (rit != sel.parts.end() && rit->second.address) { try { rbx::primitive_t p = rit->second.get_primitive(); if (p.address) { tp = p.get_position(); has_tp = true; } } catch (...) {} } }
                        if (has_tp) ImGui::Text("Pos: %.0f, %.0f, %.0f", tp.x, tp.y, tp.z);

                        bool wl = settings::playerlist::whitelist.count(sel.name) > 0;
                        if (wl)
                        {
                            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.3f, 1.0f, 0.3f, 1.0f));
                            ImGui::Text("WHITELISTED");
                            ImGui::PopStyleColor();
                        }

                        ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();

                        // Target / Untarget
                        bool is_targeted = (!settings::playerlist::target_name.empty() && sel.name == settings::playerlist::target_name);
                        if (is_targeted)
                        {
                            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.4f, 0.4f, 1.0f));
                            ImGui::Text("TARGETED");
                            ImGui::PopStyleColor();
                        }
                        if (ImAdd::ButtonAccent(is_targeted ? "Untarget" : "Target", ImVec2(ImGui::GetContentRegionAvail().x, 0)))
                        {
                            if (is_targeted)
                            {
                                settings::playerlist::target_name.clear();
                                settings::playerlist::target_address = 0;
                            }
                            else
                            {
                                settings::playerlist::target_name = sel.name;
                                settings::playerlist::target_address = sel.instance.address;
                            }
                        }

                        ImGui::Spacing();

                        // Whitelist / Unwhitelist
                        if (ImAdd::ButtonAccent(wl ? "Remove Whitelist" : "Whitelist", ImVec2(ImGui::GetContentRegionAvail().x, 0)))
                        {
                            if (wl) settings::playerlist::whitelist.erase(sel.name);
                            else settings::playerlist::whitelist.insert(sel.name);
                        }

                        ImGui::Spacing();

                        // Teleport To
                        if (ImAdd::ButtonAccent("Teleport To", ImVec2(ImGui::GetContentRegionAvail().x, 0)) && has_tp)
                        {
                            try {
                                std::lock_guard<std::mutex> lock(cache::mtx);
                                auto ri = cache::cached_local_player.parts.find("HumanoidRootPart");
                                if (ri != cache::cached_local_player.parts.end() && ri->second.address)
                                {
                                    uintptr_t lp = memory->read<uintptr_t>(ri->second.address + Offsets::BasePart::Primitive);
                                    if (lp)
                                    {
                                        settings::playerlist::saved_position = memory->read<math::vector3>(lp + Offsets::Primitive::Position);
                                        settings::playerlist::has_saved_position = true;
                                        math::vector3 t = tp; t.x += 3.0f;
                                        for (int w = 0; w < 10000; w++) { memory->write<math::vector3>(lp + Offsets::Primitive::Position, t); memory->write<math::vector3>(lp + Offsets::Primitive::AssemblyLinearVelocity, math::vector3(0, 0, 0)); }
                                    }
                                }
                            } catch (...) {}
                        }

                        // Teleport Back
                        if (settings::playerlist::has_saved_position)
                        {
                            if (ImAdd::ButtonAccent("Teleport Back", ImVec2(ImGui::GetContentRegionAvail().x, 0)))
                            {
                                try {
                                    std::lock_guard<std::mutex> lock(cache::mtx);
                                    auto ri = cache::cached_local_player.parts.find("HumanoidRootPart");
                                    if (ri != cache::cached_local_player.parts.end() && ri->second.address)
                                    {
                                        uintptr_t lp = memory->read<uintptr_t>(ri->second.address + Offsets::BasePart::Primitive);
                                        if (lp)
                                        {
                                            for (int w = 0; w < 10000; w++) { memory->write<math::vector3>(lp + Offsets::Primitive::Position, settings::playerlist::saved_position); memory->write<math::vector3>(lp + Offsets::Primitive::AssemblyLinearVelocity, math::vector3(0, 0, 0)); }
                                            settings::playerlist::has_saved_position = false;
                                        }
                                    }
                                } catch (...) {}
                            }
                        }

                        ImGui::Spacing();

                        // Spectate / Unspectate
                        bool is_spec = settings::playerlist::is_spectating;
                        if (ImAdd::ButtonAccent(is_spec ? "Unspectate" : "Spectate", ImVec2(ImGui::GetContentRegionAvail().x, 0)))
                        {
                            if (is_spec)
                            {
                                if (game::camera != 0 && settings::playerlist::original_camera_subject != 0)
                                    memory->write<std::uint64_t>(game::camera + Offsets::Camera::CameraSubject, settings::playerlist::original_camera_subject);
                                settings::playerlist::is_spectating = false;
                                settings::playerlist::spectate_target_name.clear();
                                settings::playerlist::original_camera_subject = 0;
                            }
                            else
                            {
                                if (game::camera != 0)
                                {
                                    settings::playerlist::original_camera_subject = memory->read<std::uint64_t>(game::camera + Offsets::Camera::CameraSubject);
                                    settings::playerlist::spectate_target_name = sel.name;
                                    settings::playerlist::is_spectating = true;
                                }
                            }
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

    // --- Target leave notification ---
    {
        static std::string notif_text;
        static float notif_timer = 0.0f;
        static bool was_target_present = false;
        const float NOTIF_DURATION = 4.0f; // seconds

        // Check if targeted player is still in the server
        if (!settings::playerlist::target_name.empty())
        {
            bool target_found = false;
            {
                std::lock_guard<std::mutex> lock(cache::mtx);
                for (const auto& e : cache::cached_players)
                {
                    if (e.name == settings::playerlist::target_name)
                    { target_found = true; break; }
                }
            }

            if (!target_found && was_target_present)
            {
                notif_text = settings::playerlist::target_name + " left the server";
                notif_timer = NOTIF_DURATION;
                settings::playerlist::target_name.clear();
                settings::playerlist::target_address = 0;
            }
            was_target_present = target_found;
        }
        else
        {
            was_target_present = false;
        }

        // Draw notification
        if (notif_timer > 0.0f)
        {
            notif_timer -= io.DeltaTime;
            float alpha = (notif_timer < 1.0f) ? notif_timer : 1.0f; // fade out last second

            ImVec2 text_size = ImGui::CalcTextSize(notif_text.c_str());
            float pad_x = 12.0f;
            float pad_y = 8.0f;
            float notif_w = text_size.x + pad_x * 2.0f;
            float notif_h = text_size.y + pad_y * 2.0f;
            float screen_w = io.DisplaySize.x;

            ImVec2 notif_pos(screen_w - notif_w - 20.0f, 60.0f);
            ImVec2 notif_end(notif_pos.x + notif_w, notif_pos.y + notif_h);

            ImDrawList* draw = ImGui::GetForegroundDrawList();

            // Background
            draw->AddRectFilled(notif_pos, notif_end,
                IM_COL32(24, 24, 24, static_cast<int>(220 * alpha)), 4.0f);

            // Border
            draw->AddRect(notif_pos, notif_end,
                IM_COL32(60, 60, 60, static_cast<int>(255 * alpha)), 4.0f);

            // Red accent line on top
            draw->AddLine(
                ImVec2(notif_pos.x + 1.0f, notif_pos.y + 1.0f),
                ImVec2(notif_end.x - 1.0f, notif_pos.y + 1.0f),
                IM_COL32(255, 80, 80, static_cast<int>(255 * alpha)), 2.0f);

            // Text
            draw->AddText(
                ImVec2(notif_pos.x + pad_x, notif_pos.y + pad_y),
                IM_COL32(255, 100, 100, static_cast<int>(255 * alpha)),
                notif_text.c_str());
        }
    }

}

void Menu::Shutdown()
{
    if (!m_bInitialized) return;

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
}

