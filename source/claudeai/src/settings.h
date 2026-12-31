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

	namespace lighting
	{
		inline bool no_fog{ false };
		inline bool fullbright{ false };
		inline float fullbright_level{ 5.0f }; // Palantir FullBrightLevel, clamped 0..10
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

		namespace no_fall
		{
			inline bool enabled{ false };
		}

		namespace noclip
		{
			inline bool enabled{ false };
			inline bool collisions_while_knocked{ false };
			inline int keybind{ 0 };

			// Movement bypass: 0 = flags only (script parity), 1 = position
			// bypass (camera-relative WASD/Space/Ctrl writes root position and
			// zeroes velocity, gravity off while active).
			inline int move_mode{ 1 };
			inline float move_speed{ 32.0f };
			// 0 off, 1 force AirController while noclip active, 2 force GroundController.
			inline int controller_mode{ 1 };

			// Noclip bypass lab (diagnostics + opt-in experiments).
			inline bool debug{ false };
			inline int debug_trace_ms{ 250 };
			inline bool debug_stealth_flags{ false };   // also clear CanQuery/CanTouch per tick
			inline bool debug_world_parts{ false };     // also clear nearby workspace parts
			inline float debug_world_radius{ 24.0f };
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
		inline int menu_keybind{ VK_RSHIFT };
		inline bool streamproof{ false }; // exclude overlay from screen capture (Discord/Medal/OBS)
		inline std::atomic<bool> shutdown_requested{ false };
	}

	namespace deepwoken
	{
		// --- auto parry (live; log-gated diagnostics) ----------------------
		// Live pressing is implemented: calibrated Timing actions send the
		// configured key at clip_start + when. Uncalibrated rows only log.
		// There is no mandatory shadow/dry-run switch.
		inline bool auto_parry{ false };
		inline bool auto_parry_debug{ false };  // deepwoken-autoparry.log next to the exe
		inline bool ap_debug_hitbox{ false };   // draw caught/unknown attack hitboxes + local body box
		inline int  parry_key{ 'F' };
		inline int  block_key{ 'F' };
		inline int  dodge_key_setting{ 'Q' };
		inline float auto_parry_range{ 14.0f };
		inline int  auto_parry_bias_ms{ 0 };
		inline int  auto_parry_jitter_ms{ 0 };
		inline float auto_parry_facing_dot{ 0.35f };
		inline int  auto_parry_poll_ms{ 3 };
		inline int  auto_parry_max_targets{ 3 };
		inline int  auto_parry_punishable_ms{ 0 };  // reference Timing.punishable (0=off until spreadsheet)
		inline int  auto_parry_after_ms{ 0 };       // reference Timing.after (0=off until spreadsheet)
		inline bool auto_parry_repeat{ false };     // reference Timing.rpue repeat-parry (logged in shadow)
		inline bool ap_fallback_block{ true };      // Parry on cooldown -> hold Block
		inline bool ap_fallback_dodge{ true };      // Parry on cooldown -> roll (Dodge)
		inline bool ap_fallback_vent{ false };      // Parry on cooldown -> Vent (G)
		inline bool ap_roll_cancel{ true };         // Dodge action -> roll cancel (M2 feint after roll starts)
		inline int  ap_roll_cancel_delay_ms{ 100 }; // delay from dodge press to M2 feint (script RollCancelDelay 0.1s)
		inline int  ap_block_hold_ms{ 120 };        // short block hold: F up quickly, never a long F hold
		inline int  ap_tap_hold_ms{ 10 };           // parry key-down tap from the actual press (short tap; up before the game can latch block)
		inline int  ap_dodge_hold_ms{ 100 };        // dodge key-down (reference releases Q after 0.1s)
		inline int  ap_vent_hold_ms{ 100 };         // vent key-down (reference releases G after 0.1s)
		inline int  ap_roll_cancel_hold_ms{ 50 };   // M2 feint hold after the roll starts (reference 0.05s)
		inline bool ap_use_state_checks{ true };    // Tempo / BreakMeter gates from reference StateListener
		inline int  ap_vent_min_tempo{ 40 };        // reference StateListener.cvent: Tempo.Value >= 40
		inline float ap_block_max_break_ratio{ 0.6f }; // reference StateListener.cblock: BreakMeter <= 0.6
		inline int  ap_tap_jitter_ms{ 5 };          // +/- jitter on the tap hold
		inline int  ap_max_late_ms{ 70 };           // a parry later than due+this is skipped (stale task, no mash)
		inline int  ap_attempt_resolve_ms{ 160 };   // wait this long past the expected hit before a clean press frees parry
		inline int  ap_press_gap_ms{ 30 };          // minimum spacing between two parry taps (same-swing repeats are already deduped)
		inline int  ap_parry_cd_ms{ 350 };          // own parry lock after a clean (no-damage) parry
		inline int  ap_parry_fail_lock_ms{ 1200 };  // game's real whiffed-parry cooldown (1.2s); prevents fail cascades
		inline int  ap_dodge_cooldown_ms{ 300 };    // own roll cooldown estimate; short enough for a second roll-cancel fallback
		inline int  ap_fallback_dodge_attempts{ 2 }; // consecutive roll-cancel fallbacks before block/vent
		inline int  ap_vent_cooldown_ms{ 8000 };    // script StateListener.cvent: 8s vent cooldown
		inline float ap_latency_ms{ 0.0f };         // extra one-way latency subtracted at schedule time (0=off)
		inline int  ap_lead_ms{ 96 };              // press this early: covers RTT + input latency (reference subtracts full RTT)
	inline int  ap_windup_ms{ 0 };              // extra global windup shift added to every scheduled when (per-anim windups live in anim_windup.hpp)
	inline bool ap_human_timing{ false };      // optional human timing mode: pause auto presses, record manual parry press delays per attack and schedule from them
	inline int  ap_post_parry_guard_ms{ 90 };   // drop enemy recoil clips (speed .80-.92) whose clip_start sits within +/-this of a pending clean parry hit; 0=off
		inline int  roll_key{ 'Q' };             // APB roll pattern key (dodge_key())

		// --- auto assassination -------------------------------------------
		inline bool auto_assassinate{ false };   // tap Execute when standing behind a target
		inline int  assassinate_key{ 'B' };
		inline float assassinate_range{ 9.0f };
		inline bool assassinate_require_behind{ true };
		inline int  assassinate_cooldown_ms{ 4000 };

		// --- DW ESP ----------------------------------------------------------
	}

	namespace globals
	{
		inline bool is_game_active{ true };
		inline std::string offset_validation_result{};
	}

}