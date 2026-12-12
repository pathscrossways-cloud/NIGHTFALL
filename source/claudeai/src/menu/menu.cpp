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
#include <menu/splash/splash.h>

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
#define PROJECT_VERSION "1.4.0"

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

    void sidebar_section(const char* label)
    {
        ImGui::Dummy(ImVec2(0.0f, 5.0f));
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddText(
            ImGui::GetFont(),
            ImGui::GetFontSize() * 0.72f,
            ImVec2(pos.x + 6.0f, pos.y),
            IM_COL32(112, 104, 136, 255),
            label);
        ImGui::Dummy(ImVec2(0.0f, ImGui::GetFontSize() * 0.85f));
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

    bool begin_card(const char* id, const char* title, const char* subtitle, const ImVec2& size)
    {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::ColorConvertU32ToFloat4(k_card_bg));
        ImGui::PushStyleColor(ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4(k_card_border));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 12.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 12.0f));

        const bool open = ImGui::BeginChild(id, size, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
        if (open)
        {
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(k_accent), "%s", title);
            if (subtitle && *subtitle)
                ImGui::TextDisabled("%s", subtitle);
            ImGui::Separator();
        }
        return open;
    }

    void end_card()
    {
        ImGui::EndChild();
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(2);
    }

    void stat_row(const char* label, const char* value, ImU32 value_color = k_text)
    {
        ImGui::TextDisabled("%s", label);
        const float value_width = ImGui::CalcTextSize(value).x;
        ImGui::SameLine(ImGui::GetContentRegionAvail().x - value_width + ImGui::GetStyle().ChildPadding.x);
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(value_color), "%s", value);
    }

    void feature_meter(const char* label, int enabled, int total)
    {
        ImGui::Text("%s", label);
        ImGui::SameLine(ImGui::GetContentRegionAvail().x - 48.0f + ImGui::GetStyle().ChildPadding.x);
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(enabled > 0 ? k_accent : k_text_muted), "%d/%d", enabled, total);

        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const float width = ImGui::GetContentRegionAvail().x;
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(pos, ImVec2(pos.x + width, pos.y + 4.0f), IM_COL32(255, 255, 255, 18), 2.0f);
        if (total > 0 && enabled > 0)
        {
            const float fraction = std::clamp(static_cast<float>(enabled) / static_cast<float>(total), 0.0f, 1.0f);
            draw->AddRectFilled(pos, ImVec2(pos.x + width * fraction, pos.y + 4.0f), k_accent, 2.0f);
        }
        ImGui::Dummy(ImVec2(0.0f, 11.0f));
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

    void draw_dashboard()
    {
        ImGuiStyle& style = ImGui::GetStyle();
        ImGuiIO& io = ImGui::GetIO();

        static const auto session_start = std::chrono::steady_clock::now();
        const int session_seconds = static_cast<int>(std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now() - session_start).count());
        char uptime[32];
        snprintf(uptime, sizeof(uptime), "%02d:%02d", session_seconds / 60, session_seconds % 60);

        const float column_width = ImTrunc((ImGui::GetContentRegionAvail().x - style.ItemSpacing.x) * 0.5f);
        const float card_height = 232.0f;

        ImGui::BeginGroup();
        if (begin_card("##session_card", "SESSION", "Live overlay telemetry", ImVec2(column_width, card_height)))
        {
            const char* game_name = game::is_deepwoken
                ? "Deepwoken"
                : (game::is_lumber_tycoon_2 ? "Lumber Tycoon 2" : "Roblox");

            stat_row("Target", game_name, k_text);
            stat_row("Process", memory->get_process_id() ? "ATTACHED" : "WAITING", memory->get_process_id() ? k_success : k_warning);

            char fps_text[32];
            snprintf(fps_text, sizeof(fps_text), "%.0f FPS", io.Framerate);
            stat_row("Overlay", fps_text, k_text);

            stat_row("Uptime", uptime, k_text);
            stat_row("Streamproof", settings::menu::streamproof ? "ON" : "OFF", settings::menu::streamproof ? k_accent : k_text_muted);
            stat_row("Menu key", keybind::get_key_name(settings::menu::menu_keybind), k_text);
        }
        end_card();

        if (begin_card("##actions_card", "QUICK ACTIONS", "Common toggles without leaving the dashboard", ImVec2(column_width, card_height)))
        {
            ImAdd::CheckBox("Auto Parry", &settings::deepwoken::auto_parry);
            ImAdd::CheckBox("Auto Dodge", &settings::deepwoken::auto_dodge);
            ImAdd::CheckBox("Auto Attack", &settings::deepwoken::auto_attack);
            ImAdd::CheckBox("Auto Farm", &settings::deepwoken::auto_farm);
            ImAdd::CheckBox("Anti-AFK", &settings::exploits::antiafk::enabled);
            ImAdd::CheckBox("Streamproof", &settings::menu::streamproof);
        }
        end_card();
        ImGui::EndGroup();

        ImGui::SameLine();

        ImGui::BeginGroup();
        if (begin_card("##safety_card", "SAFETY POSTURE", "Server-Safe Mode is the default posture", ImVec2(column_width, card_height)))
        {
            if (ImAdd::CheckBox("Server-Safe Mode", &settings::deepwoken::safe_mode))
            {
                if (settings::deepwoken::safe_mode)
                {
                    settings::deepwoken::input_only = true;
                    settings::deepwoken::farm_teleport = false;
                }
            }
            ImAdd::CheckBox("Input-Only Automation", &settings::deepwoken::input_only);
            ImAdd::CheckBox("Humanized Timing", &settings::deepwoken::legit_mode);
            ImAdd::SliderInt("Reaction miss", &settings::deepwoken::reaction_miss_percent, 0, 45, "%d%%");
            ImAdd::CheckBox("Panic on Low Health", &settings::deepwoken::panic_low_health);
        }
        end_card();

        if (begin_card("##matrix_card", "FEATURE MATRIX", "Enabled surface area at a glance", ImVec2(column_width, card_height)))
        {
            const int visual_count =
                (settings::visuals::enable_enemies ? 1 : 0) +
                (settings::visuals::enable_client ? 1 : 0) +
                (settings::visuals::box ? 1 : 0) +
                (settings::visuals::radar_enabled ? 1 : 0);

            const int movement_count =
                (settings::movement::noclip::enabled ? 1 : 0) +
                (settings::movement::no_fall::enabled ? 1 : 0) +
                (settings::movement::infinite_jump::enabled ? 1 : 0) +
                (settings::movement::speedhack::enabled ? 1 : 0);

            const int combat_count =
                (settings::deepwoken::auto_parry ? 1 : 0) +
                (settings::deepwoken::auto_dodge ? 1 : 0) +
                (settings::deepwoken::auto_attack ? 1 : 0) +
                (settings::deepwoken::auto_farm ? 1 : 0);

            feature_meter("Visuals", visual_count, 4);
            feature_meter("Movement", movement_count, 4);
            feature_meter("Deepwoken automation", combat_count, 4);

            ImGui::Spacing();
            if (settings::deepwoken::safe_mode)
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(k_success), "Safe posture active");
            else
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(k_warning), "Safe posture disabled");
        }
        end_card();
        ImGui::EndGroup();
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

    splash::initialize(pDevice, pDeviceContext);

    m_bInitialized = true;
    return true;
}

void Menu::DrawSplash()
{
    splash::update();
    splash::draw();
}

bool Menu::IsSplashActive()
{
    return splash::active();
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
    static int sidebar_page = 0;
    ImGuiStyle& style = ImGui::GetStyle();
    ImGuiIO& io = ImGui::GetIO(); (void)io;

    m_bMenuVisible = m_bMainWindowOpen && render->running;
    if (!m_bMainWindowOpen)
        return;

    if (!game::is_deepwoken && sidebar_page == 1)
        sidebar_page = 0;
    if (!game::is_lumber_tycoon_2 && sidebar_page == 5)
        sidebar_page = 0;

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

        const char* version_text = "v" PROJECT_VERSION;
        const float version_width = ImGui::CalcTextSize(version_text).x + 20.0f;
        pill_x -= version_width;
        status_pill(draw, ImVec2(pill_x, window_bb.Min.y + 22.0f), version_text, k_text_muted, false);

        pill_x -= 8.0f;
        const char* safety_text = settings::deepwoken::safe_mode ? "SAFE MODE" : "UNSAFE";
        const float safety_width = ImGui::CalcTextSize(safety_text).x + 30.0f;
        pill_x -= safety_width;
        status_pill(draw, ImVec2(pill_x, window_bb.Min.y + 22.0f), safety_text, settings::deepwoken::safe_mode ? k_success : k_warning);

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
        ImGui::BeginChild("##sidebar", ImVec2(sidebar_width, body_height), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
        {
            sidebar_section("WORKSPACE");
            if (sidebar_item("##nav_dashboard", "Dashboard", nav_icon::dashboard, sidebar_page == 0, sidebar_width - 24.0f))
                sidebar_page = 0;

            if (game::is_deepwoken)
            {
                sidebar_section("DEEPWOKEN");
                if (sidebar_item("##nav_deepwoken", "Combat Suite", nav_icon::moon, sidebar_page == 1, sidebar_width - 24.0f))
                    sidebar_page = 1;
            }

            sidebar_section("OVERLAY");
            if (sidebar_item("##nav_visuals", "Visuals", nav_icon::eye, sidebar_page == 2, sidebar_width - 24.0f))
                sidebar_page = 2;
            if (sidebar_item("##nav_movement", "Movement", nav_icon::movement, sidebar_page == 3, sidebar_width - 24.0f))
                sidebar_page = 3;
            if (game::is_lumber_tycoon_2)
            {
                if (sidebar_item("##nav_lt2", "Lumber Tycoon 2", nav_icon::folder, sidebar_page == 5, sidebar_width - 24.0f))
                    sidebar_page = 5;
            }

            sidebar_section("SYSTEM");
            if (sidebar_item("##nav_settings", "Settings", nav_icon::sliders, sidebar_page == 4, sidebar_width - 24.0f))
                sidebar_page = 4;
            if (sidebar_item("##nav_explorer", "Explorer", nav_icon::folder, m_bExplorerWindowOpen, sidebar_width - 24.0f))
                m_bExplorerWindowOpen = !m_bExplorerWindowOpen;
            if (sidebar_item("##nav_players", "Players", nav_icon::users, m_bPlayerListOpen, sidebar_width - 24.0f))
                m_bPlayerListOpen = !m_bPlayerListOpen;

            const float footer_height = 108.0f;
            ImGui::SetCursorPosY(ImGui::GetWindowHeight() - footer_height - 10.0f);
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
            sidebar_draw->AddCircleFilled(
                ImVec2(footer_pos.x + 15.0f, footer_pos.y + 18.0f),
                4.0f,
                settings::deepwoken::safe_mode ? k_success : k_warning,
                16);
            sidebar_draw->AddText(
                ImGui::GetFont(),
                ImGui::GetFontSize() * 0.78f,
                ImVec2(footer_pos.x + 26.0f, footer_pos.y + 11.0f),
                k_text,
                settings::deepwoken::safe_mode ? "SERVER-SAFE" : "SAFE MODE OFF");
            sidebar_draw->AddText(
                ImGui::GetFont(),
                ImGui::GetFontSize() * 0.68f,
                ImVec2(footer_pos.x + 14.0f, footer_pos.y + 35.0f),
                k_text_muted,
                "Input-only default");
            sidebar_draw->AddText(
                ImGui::GetFont(),
                ImGui::GetFontSize() * 0.68f,
                ImVec2(footer_pos.x + 14.0f, footer_pos.y + 51.0f),
                k_text_muted,
                "Read-only memory path");
            char footer_fps[48];
            snprintf(footer_fps, sizeof(footer_fps), "%.0f FPS // %s", io.Framerate, PROJECT_VERSION);
            sidebar_draw->AddText(
                ImGui::GetFont(),
                ImGui::GetFontSize() * 0.68f,
                ImVec2(footer_pos.x + 14.0f, footer_pos.y + 71.0f),
                settings::menu::streamproof ? k_accent : k_text_muted,
                footer_fps);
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
            int logical_tab = 2;
            if (sidebar_page == 0) logical_tab = 0;
            else if (sidebar_page == 1) logical_tab = 6;
            else if (sidebar_page == 2) logical_tab = 2;
            else if (sidebar_page == 3) logical_tab = 3;
            else if (sidebar_page == 4) logical_tab = 4;
            else if (sidebar_page == 5) logical_tab = 5;

            const char* page_title = "Visuals";
            const char* page_subtitle = "Overlay rendering and entity presentation";
            if (logical_tab == 0)
            {
                page_title = "Dashboard";
                page_subtitle = "Live session overview and safety posture";
            }
            else if (logical_tab == 6)
            {
                page_title = "Combat Suite";
                page_subtitle = "Deepwoken automation, parry timing and stealth posture";
            }
            else if (logical_tab == 3)
            {
                page_title = "Movement";
                page_subtitle = "Locomotion and physics controls";
            }
            else if (logical_tab == 4)
            {
                page_title = "Settings";
                page_subtitle = "Overlay, configs and startup behavior";
            }
            else if (logical_tab == 5)
            {
                page_title = "Lumber Tycoon 2";
                page_subtitle = "Game-specific teleport locations";
            }

            draw_page_header(
                page_title,
                page_subtitle,
                settings::deepwoken::safe_mode ? "SAFE MODE" : "UNSAFE",
                settings::deepwoken::safe_mode ? k_success : k_warning);

            float group_width = ImTrunc((ImGui::GetContentRegionAvail().x - style.ItemSpacing.x) / 2);

            if (logical_tab == 0)
            {
                draw_dashboard();
            }
            else if (logical_tab == 2)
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
                        ImAdd::CheckBox("Randomize Window Identity", &settings::menu::randomize_window_identity);
                        if (ImGui::IsItemHovered())
                            ImGui::SetTooltip("Generates a private overlay class and title each launch. Takes effect on the next start.");
                        ImGui::Spacing();
                        ImGui::Separator();
                        ImGui::Spacing();
                        ImGui::Text("Startup Splash");
                        if (ImAdd::CheckBox("Enable Splash Playlist", &external_config::splash_enabled))
                        {
                            external_config::save();
                        }
                        ImGui::TextDisabled("Folder: %s", external_config::splash_folder.c_str());
                        ImGui::TextDisabled("PNG, JPG, BMP, GIF, MP4, WMV, AVI, MOV");
                        if (ImAdd::ButtonAccent("Open Splash Folder", ImVec2(ImGui::GetContentRegionAvail().x, 0.0f)))
                        {
                            splash::open_folder();
                        }
                        if (ImAdd::ButtonAccent("Replay Splash", ImVec2(ImGui::GetContentRegionAvail().x, 0.0f)))
                        {
                            splash::replay();
                        }
                        ImGui::Spacing();
                        ImGui::Separator();
                        ImGui::Spacing();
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

    if (m_bExplorerWindowOpen)
    {
        ImGui::SetNextWindowSize(ImVec2(
            (std::max)(360.0f, (std::min)(800.0f, io.DisplaySize.x - 20.0f)),
            (std::max)(260.0f, (std::min)(600.0f, io.DisplaySize.y - 20.0f))), ImGuiCond_Always);
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Once, ImVec2(0.5f, 0.5f));

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
        bool explorer_window = ImGui::Begin("Explorer", &m_bExplorerWindowOpen, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoResize);
        ImGui::PopStyleVar(2);

        if (explorer_window)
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

    splash::shutdown();

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
}

