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

		inline math::vector3 saved_position{};
		inline bool has_saved_position{ false };

		inline std::unordered_set<std::string> whitelist{};

		inline std::string target_name{};
		inline std::uint64_t target_address{ 0 };

		inline bool is_whitelisted(const std::string& name)
		{
			return whitelist.count(name) > 0;
		}
	}

	namespace custom_entities
	{
		struct custom_entity_t
		{
			rbx::instance_t instance;
			std::string name;
			std::string container_path;
			float distance = 0.f;
			std::unordered_map<std::string, cache::part_data_t> parts;
			cache::part_data_t root_part;
			cache::part_data_t head;
			bool enabled = true;
		};

		struct custom_container_t
		{
			std::string path;
			std::string name;
			bool enabled = true;
			std::vector<custom_entity_t> entities;
		};

		inline std::vector<custom_container_t> containers;
		inline std::string current_input = "Workspace.Bots";
		inline bool show_custom_entities = false;
		inline bool auto_refresh = false;
		inline float refresh_rate = 0.005f;
	}

	namespace visuals
	{
		inline bool radar_enabled{ false };
		inline float radar_size{ 0.f };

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

		inline bool debug_wallcheck{ false };

		inline float fade_in_speed{ 5.0f };
		inline float fade_out_speed{ 5.0f };

		inline bool knock_check{ false };
		inline bool teamcheck{ false };
		inline bool use_team_color{ false };
		inline bool ignore_whitelisted{ false };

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
			inline int activation_mode{ 1 };
		}

		namespace jumphack
		{
			inline bool enabled{ false };
			inline float value{ 50.0f };
			inline int keybind{ 0 };
			inline int activation_mode{ 1 };
		}

		namespace nojumpcooldown
		{
			inline bool enabled{ false };
		}

		namespace noclip
		{
			inline bool enabled{ false };
		}

		namespace no_fall
		{
			inline bool enabled{ false };
		}

		namespace infinite_jump
		{
			inline bool enabled{ false };
		}

		namespace flyhack
		{
			inline bool enabled{ false };
			inline int mode{ 0 };
			inline float speed{ 50.0f };
			inline int keybind{ 0 };
			inline int activation_mode{ 1 };
		}

		namespace tickrate
		{
			inline bool enabled{ false };
			inline float value{ 240.0f };
		}

		namespace gravity
		{
			inline bool enabled{ false };
			inline float value{ 196.2f };
		}

	}

	namespace ui
	{
		inline bool watermark{ true };
		inline bool keybinds{ true };
		inline bool fps_counter{ true };
		inline int panic_key{ VK_END };
	}

	namespace watermark
	{
		// Elements toggle
		inline bool show_cheat_name{ true };
		inline bool show_display_name{ false };
		inline bool show_username{ false };
		inline bool show_fps{ true };
		inline bool show_server_ip{ false };

		// Separator
		inline int separator_type{ 0 }; // 0= " | ", 1= " - ", 2= " / ", 3= " :: ", 4= "  "

		// Color
		inline float text_color[4]{ 1.f, 1.f, 1.f, 1.f };
		inline bool rainbow{ false };
		inline float rainbow_speed{ 1.0f };

		// Drag position (saved)
		inline float pos_x{ 20.0f };
		inline float pos_y{ 100.0f };
		inline bool pos_initialized{ false };
	}

	namespace menu
	{
		inline int menu_keybind{ VK_INSERT };
		inline bool watermark{ false };
		inline bool streamproof{ false };
		inline bool vsync{ false };
		inline std::atomic<bool> console_startup_complete{ false };
		inline bool performance_mode{ false };
		inline bool randomize_window_identity{ true };
		inline std::atomic<bool> shutdown_requested{ false };
	}

	namespace lighting
	{
		namespace fog
		{
			inline bool enabled{ false };
			inline float fog_start{ 0.0f };
			inline float fog_end{ 500.0f };
			inline float fog_r{ 0.75f };
			inline float fog_g{ 0.75f };
			inline float fog_b{ 0.75f };
		}

		namespace shadows
		{
			inline bool disable{ false };
		}

		namespace clocktime
		{
			inline bool enabled{ false };
			inline float clock_time{ 12.0f };
		}

		namespace skybox
		{
			inline bool enabled{ false };
			inline int preset_index{ 0 };
		}

		namespace exposure
		{
			inline bool enabled{ false };
			inline float exposure{ 0.f };
		}


	}

	namespace exploits
	{
		namespace antiafk
		{
			inline bool enabled{ false };
		}

		namespace freezeplayer
		{
			inline bool enabled{ false };
			inline int keybind{ 0 };
			inline int activation_mode{ 1 };
		}

	}

	namespace cilent
	{
		namespace fpscaps
		{
			inline bool enabled{ false };
		}
	}

	// ---------------------------------------------------------------------
	// Deepwoken (external) - all automation is driven through the overlay
	// with simulated input or write-only primitive teleports.  Nothing is
	// injected into Roblox and no Lua/remotes are executed.
	// ---------------------------------------------------------------------
	namespace deepwoken
	{
		// combat
		inline bool auto_parry{ false };
		inline bool auto_dodge{ false };
		inline bool auto_attack{ false };
		inline bool m1_hold{ false };         // hold left mouse instead of clicking for auto attack
		inline bool cue_reactions{ true };      // react to new attack/effect instances in Workspace.Live
		inline bool anim_cues{ false };         // react to new animation tracks on nearby enemies
		inline int  anim_cue_delay_ms{ 90 };
		inline float anim_cue_range{ 14.0f };
		inline float anim_cue_facing_dot{ 0.35f };
		inline int  anim_cue_cooldown_ms{ 120 };
		inline int  anim_cue_baseline_ms{ 1400 };
		inline int  anim_cue_bias_ms{ 0 };       // shifts the calibrated table timing
		inline bool anim_known_only{ true };     // only react to clips in the timing table
		inline bool spam_parry{ false };        // rhythm parry fallback
		inline int  parry_delay_ms{ 90 };
		inline int  parry_jitter_ms{ 45 };
		inline int  spam_interval_ms{ 340 };
		inline int  dodge_delay_ms{ 70 };
		inline float combat_range{ 40.0f };
		inline float attack_range{ 14.0f };
		inline int  attack_interval_ms{ 180 };
		inline bool require_foreground{ true };

		// farming
		inline bool auto_farm{ false };
		inline bool farm_teleport{ false };
		inline float farm_range{ 140.0f };
		inline float farm_offset{ 5.0f };
		inline int  farm_interval_ms{ 160 };
		inline bool auto_loot{ false };
		inline float loot_range{ 160.0f };
		inline int  loot_presses{ 2 };
		inline bool auto_campfire{ false };
		inline bool bring_mobs{ false };
		inline float bring_range{ 90.0f };
		inline float bring_distance{ 6.0f };

		// visuals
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

		// stealth / anti-cheat posture
		inline bool safe_mode{ true };          // force input-only and disable server-visible writes
		inline bool input_only{ true };         // never write memory from DW automation (teleport disabled)
		inline bool legit_mode{ true };         // humanised delays, no instant multi-actions
		inline int  reaction_miss_percent{ 12 }; // deliberately miss some cues like a human
		inline bool panic_low_health{ false };  // release automation when local HP drops
		inline float panic_health{ 25.0f };

		// --- aim assist (external, input only) ---------------------------
		inline bool aim_assist{ false };        // move the mouse toward the closest on-screen target
		inline float aim_fov{ 140.0f };          // screen-space radius in pixels
		inline float aim_smooth{ 5.0f };         // higher = slower approach
		inline bool aim_target_players{ true };
		inline bool aim_target_mobs{ true };
		inline bool aim_ignore_whitelist{ true };
		inline bool aim_require_attack{ true };  // only aim while auto attack/farm or LMB is held
		inline bool aim_show_fov{ true };
		inline float aim_color[4]{ 0.70f, 0.45f, 1.00f, 1.00f };

		// --- defense extensions (ported from Mira's auto-defense) --------
		inline bool break_guard{ true };         // skip parry attempts while break meter is high
		inline int  break_guard_percent{ 60 };
		inline bool auto_vent{ false };          // vent the break meter when it gets dangerous
		inline int  vent_key{ 'G' };
		inline int  vent_cooldown_ms{ 8000 };
		inline bool roll_behind{ false };        // dodge when something is attacking from behind

		// --- Mira combat automation (external, input only) --------------
		// Each of these is a best-effort external approximation of Mira's
		// internal hooks. They only ever send keyboard/mouse input.
		inline bool auto_feint{ false };         // cancel our own swing with M2 to bait a parry
		inline int  feint_chance_percent{ 30 };
		inline int  feint_delay_ms{ 95 };
		inline int  feint_cooldown_ms{ 1600 };

		inline bool auto_assassinate{ false };   // tap Execute when standing behind a target
		inline int  assassinate_key{ 'B' };
		inline float assassinate_range{ 9.0f };
		inline bool assassinate_require_behind{ true };
		inline int  assassinate_cooldown_ms{ 4000 };

		inline bool auto_uppercut{ false };      // jump + M1 for an air uppercut
		inline bool uppercut_on_crouch{ true };  // trigger on the crouch key instead of automatically
		inline int  uppercut_key{ VK_CONTROL };
		inline float uppercut_range{ 14.0f };
		inline int  uppercut_delay_ms{ 120 };
		inline int  uppercut_cooldown_ms{ 2500 };

		inline bool auto_air_counter{ false };   // M2 when a projectile/attack cue arrives midair
		inline bool air_counter_on_ground{ false };
		inline float air_counter_range{ 25.0f };
		inline int  air_counter_delay_ms{ 80 };
		inline int  air_counter_cooldown_ms{ 600 };

		inline bool roll_cancel{ false };        // tap M1 after a dodge to cut the roll recovery
		inline int  roll_cancel_delay_ms{ 180 };
		inline int  roll_key{ 'Q' };

		// Read-only animation telemetry. Writes nearby enemies' currently
		// playing animation asset ids / playheads to deepwoken-anim.log so
		// attack animations can be mapped to timing. Sends no input.
		inline bool anim_debug{ false };

		// Per-cue auto-parry diagnostics (decision + skip reason per cue).
		// Writes deepwoken-parry.log next to the exe. Default off.
		inline bool parry_debug{ false };

		// --- world / overlay QoL -----------------------------------------
		inline bool fullbright{ false };
		inline float fullbright_brightness{ 3.0f };
		inline float fullbright_ambient{ 0.55f };
		inline bool fov_override{ false };
		inline float fov_value{ 70.0f };

		// --- extra ESP ----------------------------------------------------
		inline bool esp_tracers{ false };
		inline float tracer_color[4]{ 0.70f, 0.45f, 1.00f, 1.00f };
	}

	namespace globals
	{
		inline bool is_game_active{ true };
		inline std::string offset_validation_result{};
	}

}