#pragma once
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>
#include <deque>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <sdk/sdk.h>
#include <cache/cache.h>

namespace settings
{

	namespace playerlist
	{
		inline bool enabled{ false };
		inline int selected_index{ -1 };
		inline std::uint64_t selected_address{ 0 };
		inline std::string selected_name{};

		inline bool is_spectating{ false };
		inline std::string spectate_target_name{};
		inline std::uint64_t original_camera_subject{ 0 };




	}

	namespace visuals
	{

		inline bool enable_enemies{ false };
		inline bool enable_client{ false };

		inline bool box{ false };
		inline int box_type{ 0 };
		inline float box_color[4]{ 1.f, 1.f, 1.f, 1.f };
		inline bool box_fill{ false };
		inline float box_fill_color[4]{ 0.2f, 0.2f, 0.2f, 0.3f };

		inline bool name{ false };
		inline int name_type{ 0 };
		inline int name_display_type{ 0 };
		inline float name_color[4]{ 1.f, 1.f, 1.f, 1.f };
		inline float name_color_blend_start[4]{ 1.f, 1.f, 1.f, 1.f };
		inline float name_color_blend_end[4]{ 0.f, 0.f, 1.f, 1.f };
		inline bool blend{ false };
		inline bool avatar{ false };

		inline bool healthbar{ false };
		inline float healthbar_color[4]{ 0.f, 1.f, 0.f, 1.f };
		inline bool health_based_healthbar{ false };
		inline bool gradient_healthbar{ false };
		inline float gradient_healthbar_color_start[4]{ 1.f, 1.f, 1.f, 1.f };
		inline float gradient_healthbar_color_end[4]{ 0.f, 1.f, 0.f, 1.f };
		inline bool health_percent{ false };
		inline float health_percent_color[4]{ 1.f, 1.f, 1.f, 1.f };

		inline bool armorbar{ false };
		inline float armorbar_color[4]{ 0.275f, 0.627f, 1.f, 1.f };

		inline bool distance{ false };
		inline int distance_measurement{ 0 };
		inline float distance_color[4]{ 1.f, 1.f, 1.f, 1.f };

		inline bool tool{ false };
		inline float tool_color[4]{ 1.f, 1.f, 1.f, 1.f };

		inline int esp_font{ 0 };
		inline bool local_player{ false };
		inline bool chams{ false };
		inline int chams_type{ 1 };
		inline float chams_fill_color[4]{ 1.f, 0.f, 0.f, 0.5f };
		inline float chams_outline_color[4]{ 1.f, 1.f, 1.f, 1.f };
		inline bool chams_fill_enabled{ true };
		inline bool chams_outline_enabled{ true };

		inline bool target_warning_icon{ false };
		inline float target_warning_icon_size{ 24.0f };

		inline bool flags{ false };
		inline float flags_state_colour[4]{ 1.f, 1.f, 1.f, 1.f };

		inline bool client_box{ false };
		inline float client_box_color[4]{ 1.f, 1.f, 1.f, 1.f };
		inline bool client_box_fill{ false };
		inline float client_box_fill_color[4]{ 0.2f, 0.2f, 0.2f, 0.3f };

		inline bool client_name{ false };
		inline float client_name_color[4]{ 1.f, 1.f, 1.f, 1.f };
		inline bool client_avatar{ false };

		inline bool client_healthbar{ false };
		inline float client_healthbar_color[4]{ 0.f, 1.f, 0.f, 1.f };
		inline bool client_health_percent{ false };
		inline float client_health_percent_color[4]{ 1.f, 1.f, 1.f, 1.f };

		inline bool client_armorbar{ false };
		inline float client_armorbar_color[4]{ 0.275f, 0.627f, 1.f, 1.f };

		inline bool client_distance{ false };
		inline float client_distance_color[4]{ 1.f, 1.f, 1.f, 1.f };

		inline bool client_tool{ false };
		inline float client_tool_color[4]{ 1.f, 1.f, 1.f, 1.f };

		inline bool client_chams{ false };
		inline float client_chams_fill_color[4]{ 1.f, 0.f, 0.f, 0.5f };
		inline float client_chams_outline_color[4]{ 1.f, 1.f, 1.f, 1.f };

		inline bool client_flags{ false };
		inline float client_flags_state_colour[4]{ 1.f, 1.f, 1.f, 1.f };

		inline bool client_headless{ false };
		inline bool client_korblox{ false };


		inline float fade_in_speed{ 5.0f };
		inline float fade_out_speed{ 5.0f };

		inline bool knock_check{ false };
		inline bool teamcheck{ false };
		inline bool use_team_color{ false };

		inline bool max_distance_enabled{ false };
		inline float max_distance{ 500.f };

		inline bool mm2_esp{ false };

	}

	namespace movement
	{
		namespace speedhack
		{
			inline bool enabled{ false };
			inline int mode{ 0 };
			inline float speed{ 50.0f };
			inline int keybind{ 0 };
			inline int activation_mode{ 0 }; // legacy field (0=toggle); threads now flip `enabled` on bind press, mode kept for config compat
		}

		namespace noclip
		{
			inline bool enabled{ false };
			inline int keybind{ 0 }; // toggle bind (0 = unbound; checkbox still works)
		}

		namespace no_fall
		{
			inline bool enabled{ false };
		}


		namespace flyhack
		{
			inline bool enabled{ false };
			inline int mode{ 0 };
			inline float speed{ 50.0f };
			inline int keybind{ 0 };
			inline int activation_mode{ 0 }; // legacy field (0=toggle); threads now flip `enabled` on bind press, mode kept for config compat
		}


	}

	namespace modnotifier
	{
		// Notify (toast + log + beep) when a known staff userid joins.
		// Default ON. Persisted in profile configs ("modnotifier" section).
		inline bool enabled{ true };
	}

	namespace ui
	{
		inline int panic_key{ VK_END };
	}

	namespace menu
	{
		inline int menu_keybind{ VK_INSERT };
		inline std::atomic<bool> shutdown_requested{ false };
	}

	namespace deepwoken
	{
		// --- AP breaker (external, input only; default OFF) -------------
		// Disrupts an opponent's auto-parry by timed input feints/movement
		// (SendInput only; no animation playback/memory writes). Adapted
		// from the reference scripts' trigger/method structure: Palantir
		// methods, PR break-on conditions + varying patterns.
		inline bool ap_breaker{ false };
		inline int  ap_breaker_method{ 0 };      // 0=Feint(M1->M2) 1=Movement(roll/jump) 2=Mixed
		inline int  ap_breaker_intensity{ 3 };  // 1..10 -> burst length (2-3) + quiet-gap range within validator caps (see apb_tick)
		inline float ap_breaker_range{ 14.0f };
		inline bool apb_break_on_idle{ true };   // target not playing a known attack anim
		inline bool apb_break_on_after{ true };  // within 1.5s after target's attack anim was seen
		inline bool apb_varying{ true };         // randomize pattern + delay per activation
		inline bool ap_breaker_debug{ false };   // deepwoken-apbreaker.log next to the exe
		inline int  roll_key{ 'Q' };             // APB roll pattern key (dodge_key())

		// --- auto assassination -------------------------------------------
		inline bool auto_assassinate{ false };   // tap Execute when standing behind a target
		inline int  assassinate_key{ 'B' };
		inline float assassinate_range{ 9.0f };
		inline bool assassinate_require_behind{ true };
		inline int  assassinate_cooldown_ms{ 4000 };

		// --- DW ESP ----------------------------------------------------------
		inline bool esp_mobs{ true };
		inline bool esp_chests{ true };
		inline bool esp_campfires{ true };
		inline bool esp_names{ true };
		inline bool esp_distance{ true };
		inline bool esp_health{ true };
		inline bool esp_skeleton{ false };
		inline float esp_max_distance{ 600.0f };
		inline float mob_color[4]{ 1.00f, 0.32f, 0.36f, 1.00f };
		inline float chest_color[4]{ 1.00f, 0.82f, 0.25f, 1.00f };
		inline float campfire_color[4]{ 1.00f, 0.55f, 0.18f, 1.00f };
		inline bool esp_tracers{ false };
		inline float tracer_color[4]{ 0.70f, 0.45f, 1.00f, 1.00f };
	}

	namespace globals
	{
		inline bool is_game_active{ true };
		inline std::string offset_validation_result{};
	}

}