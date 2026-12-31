#include "config.h"
#include "../../settings.h"
#include "../../menu/keybind/keybind.h"
#include "../../ext/json/json.hpp"
#include <windows.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <fstream>
#include <sstream>
#include <filesystem>
#include <mutex>
#include <imgui/imgui.h>

namespace config
{
	namespace
	{
		// Exe directory (legacy config location + last-resort fallback).
		std::string exe_dir()
		{
			char buffer[MAX_PATH]{};
			const DWORD length = GetModuleFileNameA(nullptr, buffer, static_cast<DWORD>(sizeof(buffer)));
			if (length == 0 || length >= sizeof(buffer))
				return ".";
			return std::filesystem::path(std::string(buffer, length)).parent_path().string();
		}

		bool path_exists(const std::string& p)
		{
			std::error_code ec;
			return std::filesystem::exists(p, ec);
		}

		void copy_if_absent(const std::string& src, const std::string& dst)
		{
			std::error_code ec;
			if (!path_exists(src) || path_exists(dst))
				return; // never overwrite an existing shared file
			std::filesystem::create_directories(std::filesystem::path(dst).parent_path(), ec);
			std::filesystem::copy_file(src, dst, std::filesystem::copy_options::none, ec);
		}
	}

	std::string resolve_base_dir()
	{
		PWSTR wide = nullptr;
		if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &wide)) && wide)
		{
			std::filesystem::path local(wide);
			CoTaskMemFree(wide);
			if (!local.empty())
				return (local / "NIGHTFALL").string();
		}
		char env[MAX_PATH]{};
		const DWORD n = GetEnvironmentVariableA("LOCALAPPDATA", env, static_cast<DWORD>(sizeof(env)));
		if (n > 0 && n < sizeof(env))
			return (std::filesystem::path(env) / "NIGHTFALL").string();
		return exe_dir(); // fallback: legacy exe-local configs dir
	}

	std::string base_dir()
	{
		// Shared per-user root: %LOCALAPPDATA%\NIGHTFALL. Cached after first
		// resolution (env/KnownFolder do not change during a run).
		static const std::string resolved = resolve_base_dir();
		return resolved;
	}

	std::string external_config_path()
	{
		return base_dir() + "\\configs\\external\\config.json";
	}

	void migrate_legacy_configs_once()
	{
		static std::once_flag once;
		std::call_once(once, []()
		{
			const std::string shared = base_dir();
			const std::string exe = exe_dir();
			if (shared == exe)
				return; // fallback base IS the legacy dir: nothing to copy

			const std::string shared_external = external_config_path();
			const std::string legacy_external = exe + "\\configs\\external\\config.json";
			if (!path_exists(shared_external) && path_exists(legacy_external))
				copy_if_absent(legacy_external, shared_external);

			const std::string legacy_game = exe + "\\configs\\game";
			const std::string shared_game = shared + "\\configs\\game";
			std::error_code ec;
			if (std::filesystem::exists(legacy_game, ec))
			{
				for (const auto& entry : std::filesystem::directory_iterator(legacy_game, ec))
				{
					if (entry.is_regular_file(ec) && entry.path().extension() == ".json")
						copy_if_absent(entry.path().string(),
							(shared_game + "\\" + entry.path().filename().string()));
				}
			}
		});
	}

	std::string get_config_directory()
	{
		migrate_legacy_configs_once();
		return base_dir() + "\\configs\\game";
	}

	std::string get_config_path(const std::string& name)
	{
		std::string dir = get_config_directory();
		if (dir.empty())
			return "";

		std::string filename = name;
		if (filename.find(".json") == std::string::npos)
			filename += ".json";

		return dir + "\\" + filename;
	}

	bool ensure_config_directory()
	{
		std::string dir = get_config_directory();
		if (dir.empty())
			return false;

		try
		{
			(void)std::filesystem::create_directories(dir);
			return true;
		}
		catch (...)
		{
			return false;
		}
	}

	std::vector<config_info_t> get_config_list()
	{
		std::vector<config_info_t> configs;
		std::string dir = get_config_directory();

		if (dir.empty() || !std::filesystem::exists(dir))
			return configs;

		try
		{
			for (const auto& entry : std::filesystem::directory_iterator(dir))
			{
				if (entry.is_regular_file() && entry.path().extension() == ".json")
				{
					config_info_t info;
					info.name = entry.path().stem().string();
					info.path = entry.path().string();
					configs.push_back(info);
				}
			}
		}
		catch (...)
		{
		}

		return configs;
	}

	static void write_color(std::ostringstream& ss, const char* name, const float col[4])
	{
		ss << "    \"" << name << "\": [" << col[0] << ", " << col[1] << ", " << col[2] << ", " << col[3] << "],\n";
	}

	static std::string extract_section(const std::string& json, const char* section_name)
	{
		std::string search = "\"" + std::string(section_name) + "\": {";
		size_t start = json.find(search);
		if (start == std::string::npos)
			return "";

		start = json.find("{", start);
		if (start == std::string::npos)
			return "";

		int depth = 0;
		size_t pos = start;
		for (; pos < json.length(); pos++)
		{
			if (json[pos] == '{')
				depth++;
			else if (json[pos] == '}')
			{
				depth--;
				if (depth == 0)
					break;
			}
		}

		if (pos < json.length())
			return json.substr(start, pos - start + 1);
		return "";
	}

	static void read_color(const std::string& json, const char* name, float col[4])
	{
		std::string search = "\"" + std::string(name) + "\": [";
		size_t pos = json.find(search);
		if (pos != std::string::npos)
		{
			pos += search.length();
			size_t end = json.find("]", pos);
			if (end != std::string::npos)
			{
				std::string values = json.substr(pos, end - pos);
				sscanf_s(values.c_str(), "%f, %f, %f, %f", &col[0], &col[1], &col[2], &col[3]);
			}
		}
	}

	static void write_float(std::ostringstream& ss, const char* name, float value)
	{
		ss << "    \"" << name << "\": " << value << ",\n";
	}

	static float read_float(const std::string& json, const char* name, float default_value)
	{
		std::string search = "\"" + std::string(name) + "\": ";
		size_t pos = json.find(search);
		if (pos != std::string::npos)
		{
			pos += search.length();
			size_t end = json.find_first_of(",\n}", pos);
			if (end != std::string::npos)
			{
				std::string value = json.substr(pos, end - pos);
				while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) (void)value.erase(0, 1);
				while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.pop_back();
				if (!value.empty())
					return static_cast<float>(atof(value.c_str()));
			}
		}
		return default_value;
	}

	static void write_int(std::ostringstream& ss, const char* name, int value)
	{
		ss << "    \"" << name << "\": " << value << ",\n";
	}

	static int read_int(const std::string& json, const char* name, int default_value)
	{
		std::string search = "\"" + std::string(name) + "\": ";
		size_t pos = json.find(search);
		if (pos != std::string::npos)
		{
			pos += search.length();
			size_t end = json.find_first_of(",\n}", pos);
			if (end != std::string::npos)
			{
				std::string value = json.substr(pos, end - pos);
				while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) (void)value.erase(0, 1);
				while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.pop_back();
				if (!value.empty())
					return atoi(value.c_str());
			}
		}
		return default_value;
	}

	static void write_bool(std::ostringstream& ss, const char* name, bool value)
	{
		ss << "    \"" << name << "\": " << (value ? "true" : "false") << ",\n";
	}

	static bool read_bool(const std::string& json, const char* name, bool default_value)
	{
		std::string search = "\"" + std::string(name) + "\": ";
		size_t pos = json.find(search);
		if (pos != std::string::npos)
		{
			pos += search.length();
			std::string value = json.substr(pos, 4);
			if (value.find("true") == 0)
				return true;
			if (value.find("false") == 0)
				return false;
		}
		return default_value;
	}

	static void write_string(std::ostringstream& ss, const char* name, const char* value)
	{
		ss << "    \"" << name << "\": \"" << value << "\",\n";
	}

	static std::string read_string(const std::string& json, const char* name, const std::string& default_value)
	{
		std::string search = "\"" + std::string(name) + "\": \"";
		size_t pos = json.find(search);
		if (pos != std::string::npos)
		{
			pos += search.length();
			size_t end = json.find("\"", pos);
			if (end != std::string::npos)
			{
				return json.substr(pos, end - pos);
			}
		}
		return default_value;
	}

	static int key_name_to_code(const std::string& key_name)
	{
		if (key_name == "rshift") return VK_RSHIFT;
		if (key_name == "lshift") return VK_LSHIFT;
		for (int i = 0; i < keybind::key_count; i++)
		{
			if (keybind::key_names[i].name && std::string(keybind::key_names[i].name) == key_name)
			{
				return keybind::key_names[i].value;
			}
		}
		return 0;
	}

	bool save_config(const std::string& name)
	{
		if (!ensure_config_directory())
			return false;

		std::string path = get_config_path(name);
		if (path.empty())
			return false;

		std::ostringstream ss;
		ss << "{\n";

		ss << "  \"menu\": {\n";
		write_string(ss, "menu_keybind", keybind::get_key_name(settings::menu::menu_keybind));
		write_bool(ss, "streamproof", settings::menu::streamproof);
		ss << "  },\n";

		ss << "  \"visuals\": {\n";
		write_bool(ss, "enable_enemies", settings::visuals::enable_enemies);
		write_bool(ss, "enable_client", settings::visuals::enable_client);
		write_bool(ss, "use_team_color", settings::visuals::use_team_color);
	write_bool(ss, "mm2_esp", settings::visuals::mm2_esp);
		write_bool(ss, "box", settings::visuals::box);
		write_int(ss, "box_type", settings::visuals::box_type);
		write_color(ss, "box_color", settings::visuals::box_color);
		write_bool(ss, "box_fill", settings::visuals::box_fill);
		write_color(ss, "box_fill_color", settings::visuals::box_fill_color);
		write_bool(ss, "name", settings::visuals::name);
		write_int(ss, "name_type", settings::visuals::name_type);
		write_int(ss, "name_display_type", settings::visuals::name_display_type);
		write_color(ss, "name_color", settings::visuals::name_color);
		write_bool(ss, "healthbar", settings::visuals::healthbar);
		write_color(ss, "healthbar_color", settings::visuals::healthbar_color);
		write_bool(ss, "health_based_healthbar", settings::visuals::health_based_healthbar);
		write_bool(ss, "health_percent", settings::visuals::health_percent);
		write_color(ss, "health_percent_color", settings::visuals::health_percent_color);
		write_bool(ss, "armorbar", settings::visuals::armorbar);
		write_color(ss, "armorbar_color", settings::visuals::armorbar_color);
		write_bool(ss, "distance", settings::visuals::distance);
		write_int(ss, "distance_measurement", settings::visuals::distance_measurement);
		write_color(ss, "distance_color", settings::visuals::distance_color);
		write_bool(ss, "tool", settings::visuals::tool);
		write_color(ss, "tool_color", settings::visuals::tool_color);
		write_int(ss, "esp_font", settings::visuals::esp_font);
		write_bool(ss, "local_player", settings::visuals::local_player);
		write_bool(ss, "chams", settings::visuals::chams);
		write_int(ss, "chams_type", settings::visuals::chams_type);
		write_color(ss, "chams_fill_color", settings::visuals::chams_fill_color);
		write_color(ss, "chams_outline_color", settings::visuals::chams_outline_color);
		write_bool(ss, "chams_fill_enabled", settings::visuals::chams_fill_enabled);
		write_bool(ss, "chams_outline_enabled", settings::visuals::chams_outline_enabled);
		write_bool(ss, "target_warning_icon", settings::visuals::target_warning_icon);
		write_float(ss, "target_warning_icon_size", settings::visuals::target_warning_icon_size);
		write_bool(ss, "flags", settings::visuals::flags);
		write_color(ss, "flags_state_colour", settings::visuals::flags_state_colour);
		write_bool(ss, "blend", settings::visuals::blend);
		write_color(ss, "colorblend_start", settings::visuals::name_color_blend_start);
		write_color(ss, "colorblend_end", settings::visuals::name_color_blend_end);
		write_bool(ss, "client_box", settings::visuals::client_box);
		write_color(ss, "client_box_color", settings::visuals::client_box_color);
		write_bool(ss, "client_box_fill", settings::visuals::client_box_fill);
		write_color(ss, "client_box_fill_color", settings::visuals::client_box_fill_color);
		write_bool(ss, "client_name", settings::visuals::client_name);
		write_bool(ss, "client_avatar", settings::visuals::client_avatar);
		write_color(ss, "client_name_color", settings::visuals::client_name_color);
		write_bool(ss, "client_healthbar", settings::visuals::client_healthbar);
		write_color(ss, "client_healthbar_color", settings::visuals::client_healthbar_color);
		write_bool(ss, "client_health_percent", settings::visuals::client_health_percent);
		write_color(ss, "client_health_percent_color", settings::visuals::client_health_percent_color);
		write_bool(ss, "client_armorbar", settings::visuals::client_armorbar);
		write_color(ss, "client_armorbar_color", settings::visuals::client_armorbar_color);
		write_bool(ss, "client_distance", settings::visuals::client_distance);
		write_color(ss, "client_distance_color", settings::visuals::client_distance_color);
		write_bool(ss, "client_tool", settings::visuals::client_tool);
		write_color(ss, "client_tool_color", settings::visuals::client_tool_color);
		write_bool(ss, "client_chams", settings::visuals::client_chams);
		write_color(ss, "client_chams_fill_color", settings::visuals::client_chams_fill_color);
		write_color(ss, "client_chams_outline_color", settings::visuals::client_chams_outline_color);
		write_bool(ss, "client_flags", settings::visuals::client_flags);
		write_color(ss, "client_flags_state_colour", settings::visuals::client_flags_state_colour);
		write_bool(ss, "client_headless", settings::visuals::client_headless);
		write_bool(ss, "client_korblox", settings::visuals::client_korblox);
		write_float(ss, "fade_in_speed", settings::visuals::fade_in_speed);
		write_float(ss, "fade_out_speed", settings::visuals::fade_out_speed);
		ss << "  },\n";

		ss << "  \"lighting\": {\n";
		write_bool(ss, "no_fog", settings::lighting::no_fog);
		write_bool(ss, "fullbright", settings::lighting::fullbright);
		write_float(ss, "fullbright_level", settings::lighting::fullbright_level);
		ss << "  },\n";

		ss << "  \"movement\": {\n";
		ss << "    \"speedhack\": {\n";
		write_bool(ss, "enabled", settings::movement::speedhack::enabled);
		write_int(ss, "mode", settings::movement::speedhack::mode);
		write_float(ss, "speed", settings::movement::speedhack::speed);
		write_int(ss, "keybind", settings::movement::speedhack::keybind);
		write_int(ss, "activation_mode", settings::movement::speedhack::activation_mode);
		ss << "    },\n";
		ss << "    \"flyhack\": {\n";
		write_bool(ss, "enabled", settings::movement::flyhack::enabled);
		write_int(ss, "mode", settings::movement::flyhack::mode);
		write_float(ss, "speed", settings::movement::flyhack::speed);
		write_int(ss, "keybind", settings::movement::flyhack::keybind);
		write_int(ss, "activation_mode", settings::movement::flyhack::activation_mode);
		ss << "    },\n";
		ss << "    \"no_fall\": {\n";
		write_bool(ss, "enabled", settings::movement::no_fall::enabled);
		ss << "    },\n";
		ss << "    \"noclip\": {\n";
		write_bool(ss, "enabled", settings::movement::noclip::enabled);
		write_bool(ss, "collisions_while_knocked", settings::movement::noclip::collisions_while_knocked);
		write_int(ss, "keybind", settings::movement::noclip::keybind);
		write_bool(ss, "debug", settings::movement::noclip::debug);
		write_int(ss, "debug_trace_ms", settings::movement::noclip::debug_trace_ms);
		write_bool(ss, "debug_stealth_flags", settings::movement::noclip::debug_stealth_flags);
		write_bool(ss, "debug_world_parts", settings::movement::noclip::debug_world_parts);
		write_float(ss, "debug_world_radius", settings::movement::noclip::debug_world_radius);
		write_int(ss, "controller_mode", settings::movement::noclip::controller_mode);
		write_int(ss, "move_mode", settings::movement::noclip::move_mode);
		write_float(ss, "move_speed", settings::movement::noclip::move_speed);
		ss << "    },\n";
		ss << "  },\n";

		ss << "  \"deepwoken\": {\n";
		ss << "    \"combat\": {\n";
		write_bool(ss, "auto_assassinate", settings::deepwoken::auto_assassinate);
		write_int(ss, "assassinate_key", settings::deepwoken::assassinate_key);
		write_float(ss, "assassinate_range", settings::deepwoken::assassinate_range);
		write_bool(ss, "assassinate_require_behind", settings::deepwoken::assassinate_require_behind);
		write_int(ss, "assassinate_cooldown_ms", settings::deepwoken::assassinate_cooldown_ms);
		write_int(ss, "roll_key", settings::deepwoken::roll_key);
		write_bool(ss, "auto_parry", settings::deepwoken::auto_parry);
		write_bool(ss, "auto_parry_debug", settings::deepwoken::auto_parry_debug);
		write_bool(ss, "ap_debug_hitbox", settings::deepwoken::ap_debug_hitbox);
		write_int(ss, "parry_key", settings::deepwoken::parry_key);
		write_int(ss, "block_key", settings::deepwoken::block_key);
		write_int(ss, "dodge_key_setting", settings::deepwoken::dodge_key_setting);
		write_float(ss, "auto_parry_range", settings::deepwoken::auto_parry_range);
		write_int(ss, "auto_parry_bias_ms", settings::deepwoken::auto_parry_bias_ms);
		write_int(ss, "auto_parry_jitter_ms", settings::deepwoken::auto_parry_jitter_ms);
		write_float(ss, "auto_parry_facing_dot", settings::deepwoken::auto_parry_facing_dot);
		write_int(ss, "auto_parry_poll_ms", settings::deepwoken::auto_parry_poll_ms);
		write_int(ss, "auto_parry_max_targets", settings::deepwoken::auto_parry_max_targets);
		write_int(ss, "auto_parry_punishable_ms", settings::deepwoken::auto_parry_punishable_ms);
		write_int(ss, "auto_parry_after_ms", settings::deepwoken::auto_parry_after_ms);
		write_bool(ss, "auto_parry_repeat", settings::deepwoken::auto_parry_repeat);
		write_bool(ss, "ap_fallback_block", settings::deepwoken::ap_fallback_block);
		write_bool(ss, "ap_fallback_dodge", settings::deepwoken::ap_fallback_dodge);
		write_bool(ss, "ap_fallback_vent", settings::deepwoken::ap_fallback_vent);
		write_bool(ss, "ap_roll_cancel", settings::deepwoken::ap_roll_cancel);
		write_int(ss, "ap_roll_cancel_delay_ms", settings::deepwoken::ap_roll_cancel_delay_ms);
		write_int(ss, "ap_block_hold_ms", settings::deepwoken::ap_block_hold_ms);
		write_int(ss, "ap_tap_hold_ms", settings::deepwoken::ap_tap_hold_ms);
		write_int(ss, "ap_dodge_hold_ms", settings::deepwoken::ap_dodge_hold_ms);
		write_int(ss, "ap_vent_hold_ms", settings::deepwoken::ap_vent_hold_ms);
		write_int(ss, "ap_roll_cancel_hold_ms", settings::deepwoken::ap_roll_cancel_hold_ms);
		write_bool(ss, "ap_use_state_checks", settings::deepwoken::ap_use_state_checks);
		write_int(ss, "ap_vent_min_tempo", settings::deepwoken::ap_vent_min_tempo);
		write_float(ss, "ap_block_max_break_ratio", settings::deepwoken::ap_block_max_break_ratio);
		write_int(ss, "ap_tap_jitter_ms", settings::deepwoken::ap_tap_jitter_ms);
		write_int(ss, "ap_max_late_ms", settings::deepwoken::ap_max_late_ms);
		write_int(ss, "ap_attempt_resolve_ms", settings::deepwoken::ap_attempt_resolve_ms);
		write_int(ss, "ap_press_gap_ms", settings::deepwoken::ap_press_gap_ms);
		write_int(ss, "ap_parry_cd_ms", settings::deepwoken::ap_parry_cd_ms);
		write_int(ss, "ap_parry_fail_lock_ms", settings::deepwoken::ap_parry_fail_lock_ms);
		write_int(ss, "ap_dodge_cooldown_ms", settings::deepwoken::ap_dodge_cooldown_ms);
		write_int(ss, "ap_fallback_dodge_attempts", settings::deepwoken::ap_fallback_dodge_attempts);
		write_int(ss, "ap_vent_cooldown_ms", settings::deepwoken::ap_vent_cooldown_ms);
		write_float(ss, "ap_latency_ms", settings::deepwoken::ap_latency_ms);
		write_int(ss, "ap_lead_ms", settings::deepwoken::ap_lead_ms);
		write_int(ss, "ap_windup_ms", settings::deepwoken::ap_windup_ms);
		write_int(ss, "ap_post_parry_guard_ms", settings::deepwoken::ap_post_parry_guard_ms);
		write_bool(ss, "ap_human_timing", settings::deepwoken::ap_human_timing);
		ss << "    },\n";
		ss << "    \"visuals\": {\n";
		ss << "    }\n";
		ss << "  },\n";

		ss << "  \"modnotifier\": {\n";
		write_bool(ss, "enabled", settings::modnotifier::enabled);
		ss << "  },\n";

		std::ofstream file(path);
		if (!file.is_open())
			return false;

		file << ss.str();
		file.close();
		return true;
	}

	void reset_to_defaults()
	{
		settings::menu::menu_keybind = VK_RSHIFT;
		settings::menu::streamproof = false;

		settings::visuals::enable_enemies = false;
		settings::visuals::enable_client = false;
		settings::visuals::use_team_color = false;
		settings::visuals::mm2_esp = false;
		settings::visuals::box = false;
		settings::visuals::box_type = 0;
		settings::visuals::box_color[0] = 1.f; settings::visuals::box_color[1] = 1.f; settings::visuals::box_color[2] = 1.f; settings::visuals::box_color[3] = 1.f;
		settings::visuals::box_fill = false;
		settings::visuals::box_fill_color[0] = 0.2f; settings::visuals::box_fill_color[1] = 0.2f; settings::visuals::box_fill_color[2] = 0.2f; settings::visuals::box_fill_color[3] = 0.3f;
		settings::visuals::name = false;
		settings::visuals::name_type = 0;
		settings::visuals::name_display_type = 0;
		settings::visuals::name_color[0] = 1.f; settings::visuals::name_color[1] = 1.f; settings::visuals::name_color[2] = 1.f; settings::visuals::name_color[3] = 1.f;
		settings::visuals::healthbar = false;
		settings::visuals::healthbar_color[0] = 0.f; settings::visuals::healthbar_color[1] = 1.f; settings::visuals::healthbar_color[2] = 0.f; settings::visuals::healthbar_color[3] = 1.f;
		settings::visuals::health_based_healthbar = false;
		settings::visuals::blend = false;
		settings::visuals::name_color_blend_start[0] = 1.f; settings::visuals::name_color_blend_start[1] = 1.f; settings::visuals::name_color_blend_start[2] = 1.f; settings::visuals::name_color_blend_start[3] = 1.f;
		settings::visuals::name_color_blend_end[0] = 0.f; settings::visuals::name_color_blend_end[1] = 0.f; settings::visuals::name_color_blend_end[2] = 1.f; settings::visuals::name_color_blend_end[3] = 1.f;
		settings::visuals::health_percent = false;
		settings::visuals::health_percent_color[0] = 1.f; settings::visuals::health_percent_color[1] = 1.f; settings::visuals::health_percent_color[2] = 1.f; settings::visuals::health_percent_color[3] = 1.f;
		settings::visuals::armorbar = false;
		settings::visuals::armorbar_color[0] = 0.275f; settings::visuals::armorbar_color[1] = 0.627f; settings::visuals::armorbar_color[2] = 1.f; settings::visuals::armorbar_color[3] = 1.f;
		settings::visuals::distance = false;
		settings::visuals::distance_measurement = 0;
		settings::visuals::distance_color[0] = 1.f; settings::visuals::distance_color[1] = 1.f; settings::visuals::distance_color[2] = 1.f; settings::visuals::distance_color[3] = 1.f;
		settings::visuals::tool = false;
		settings::visuals::tool_color[0] = 1.f; settings::visuals::tool_color[1] = 1.f; settings::visuals::tool_color[2] = 1.f; settings::visuals::tool_color[3] = 1.f;
		settings::visuals::esp_font = 0;
		settings::visuals::local_player = false;
		settings::visuals::chams = false;
		settings::visuals::chams_type = 1;
		settings::visuals::chams_fill_color[0] = 1.f; settings::visuals::chams_fill_color[1] = 0.f; settings::visuals::chams_fill_color[2] = 0.f; settings::visuals::chams_fill_color[3] = 0.5f;
		settings::visuals::chams_outline_color[0] = 1.f; settings::visuals::chams_outline_color[1] = 1.f; settings::visuals::chams_outline_color[2] = 1.f; settings::visuals::chams_outline_color[3] = 1.f;
		settings::visuals::chams_fill_enabled = true;
		settings::visuals::chams_outline_enabled = true;
		settings::visuals::flags = false;
		settings::visuals::flags_state_colour[0] = 1.f; settings::visuals::flags_state_colour[1] = 1.f; settings::visuals::flags_state_colour[2] = 1.f; settings::visuals::flags_state_colour[3] = 1.f;
		settings::visuals::client_box = false;
		settings::visuals::client_box_color[0] = 1.f; settings::visuals::client_box_color[1] = 1.f; settings::visuals::client_box_color[2] = 1.f; settings::visuals::client_box_color[3] = 1.f;
		settings::visuals::client_box_fill = false;
		settings::visuals::client_box_fill_color[0] = 0.2f; settings::visuals::client_box_fill_color[1] = 0.2f; settings::visuals::client_box_fill_color[2] = 0.2f; settings::visuals::client_box_fill_color[3] = 0.3f;
		settings::visuals::client_name = false;
		settings::visuals::client_avatar = false;
		settings::visuals::client_name_color[0] = 1.f; settings::visuals::client_name_color[1] = 1.f; settings::visuals::client_name_color[2] = 1.f; settings::visuals::client_name_color[3] = 1.f;
		settings::visuals::client_healthbar = false;
		settings::visuals::client_healthbar_color[0] = 0.f; settings::visuals::client_healthbar_color[1] = 1.f; settings::visuals::client_healthbar_color[2] = 0.f; settings::visuals::client_healthbar_color[3] = 1.f;
		settings::visuals::client_health_percent = false;
		settings::visuals::client_health_percent_color[0] = 1.f; settings::visuals::client_health_percent_color[1] = 1.f; settings::visuals::client_health_percent_color[2] = 1.f; settings::visuals::client_health_percent_color[3] = 1.f;
		settings::visuals::client_armorbar = false;
		settings::visuals::client_armorbar_color[0] = 0.275f; settings::visuals::client_armorbar_color[1] = 0.627f; settings::visuals::client_armorbar_color[2] = 1.f; settings::visuals::client_armorbar_color[3] = 1.f;
		settings::visuals::client_distance = false;
		settings::visuals::client_distance_color[0] = 1.f; settings::visuals::client_distance_color[1] = 1.f; settings::visuals::client_distance_color[2] = 1.f; settings::visuals::client_distance_color[3] = 1.f;
		settings::visuals::client_tool = false;
		settings::visuals::client_tool_color[0] = 1.f; settings::visuals::client_tool_color[1] = 1.f; settings::visuals::client_tool_color[2] = 1.f; settings::visuals::client_tool_color[3] = 1.f;
		settings::visuals::client_chams = false;
		settings::visuals::client_chams_fill_color[0] = 1.f; settings::visuals::client_chams_fill_color[1] = 0.f; settings::visuals::client_chams_fill_color[2] = 0.f; settings::visuals::client_chams_fill_color[3] = 0.5f;
		settings::visuals::client_chams_outline_color[0] = 1.f; settings::visuals::client_chams_outline_color[1] = 1.f; settings::visuals::client_chams_outline_color[2] = 1.f; settings::visuals::client_chams_outline_color[3] = 1.f;
		settings::visuals::client_flags = false;
		settings::visuals::client_flags_state_colour[0] = 1.f; settings::visuals::client_flags_state_colour[1] = 1.f; settings::visuals::client_flags_state_colour[2] = 1.f; settings::visuals::client_flags_state_colour[3] = 1.f;
		settings::visuals::fade_in_speed = 5.0f;
		settings::visuals::fade_out_speed = 5.0f;
		settings::visuals::client_headless = false;
		settings::visuals::client_korblox = false;

		settings::movement::speedhack::enabled = false;
		settings::movement::speedhack::mode = 0;
		settings::movement::speedhack::speed = 50.0f;
		settings::movement::speedhack::keybind = 0;
		settings::movement::speedhack::activation_mode = 0; // toggle (Phase E default)


		settings::movement::flyhack::enabled = false;
		settings::movement::flyhack::mode = 0;
		settings::movement::flyhack::speed = 50.0f;
		settings::movement::flyhack::keybind = 0;
		settings::movement::flyhack::activation_mode = 0; // toggle (Phase E default)

		settings::lighting::no_fog = false;
		settings::lighting::fullbright = false;
		settings::lighting::fullbright_level = 5.0f;

		settings::movement::no_fall::enabled = false;
		settings::movement::noclip::enabled = false;
		settings::movement::noclip::collisions_while_knocked = false;
		settings::movement::noclip::keybind = 0;
		settings::movement::noclip::debug = false;
		settings::movement::noclip::debug_trace_ms = 250;
		settings::movement::noclip::debug_stealth_flags = false;
		settings::movement::noclip::debug_world_parts = false;
		settings::movement::noclip::debug_world_radius = 24.0f;
		settings::movement::noclip::controller_mode = 1;
		settings::movement::noclip::move_mode = 1;
		settings::movement::noclip::move_speed = 32.0f;




		settings::deepwoken::auto_assassinate = false;
		settings::deepwoken::assassinate_key = 'B';
		settings::deepwoken::assassinate_range = 9.f;
		settings::deepwoken::assassinate_require_behind = true;
		settings::deepwoken::assassinate_cooldown_ms = 4000;
		settings::deepwoken::roll_key = 'Q';
		settings::deepwoken::auto_parry = false;
		settings::deepwoken::auto_parry_debug = false;
		settings::deepwoken::ap_debug_hitbox = false;
		settings::deepwoken::parry_key = 'F';
		settings::deepwoken::block_key = 'F';
		settings::deepwoken::dodge_key_setting = 'Q';
		settings::deepwoken::auto_parry_range = 14.f;
		settings::deepwoken::auto_parry_bias_ms = 0;
		settings::deepwoken::auto_parry_jitter_ms = 0;
		settings::deepwoken::auto_parry_facing_dot = 0.35f;
		settings::deepwoken::auto_parry_poll_ms = 3;
		settings::deepwoken::auto_parry_max_targets = 3;
		settings::deepwoken::auto_parry_punishable_ms = 0;
		settings::deepwoken::auto_parry_after_ms = 0;
		settings::deepwoken::auto_parry_repeat = false;
		settings::deepwoken::ap_fallback_block = true;
		settings::deepwoken::ap_fallback_dodge = true;
		settings::deepwoken::ap_fallback_vent = false;
		settings::deepwoken::ap_roll_cancel = true;
		settings::deepwoken::ap_roll_cancel_delay_ms = 100;
		settings::deepwoken::ap_block_hold_ms = 120;
		settings::deepwoken::ap_tap_hold_ms = 10;
		settings::deepwoken::ap_dodge_hold_ms = 100;
		settings::deepwoken::ap_vent_hold_ms = 100;
		settings::deepwoken::ap_roll_cancel_hold_ms = 50;
		settings::deepwoken::ap_use_state_checks = true;
		settings::deepwoken::ap_vent_min_tempo = 40;
		settings::deepwoken::ap_block_max_break_ratio = 0.6f;
		settings::deepwoken::ap_tap_jitter_ms = 5;
		settings::deepwoken::ap_max_late_ms = 70;
		settings::deepwoken::ap_attempt_resolve_ms = 160;
		settings::deepwoken::ap_press_gap_ms = 30;
		settings::deepwoken::ap_parry_cd_ms = 350;
		settings::deepwoken::ap_parry_fail_lock_ms = 1200;
		settings::deepwoken::ap_dodge_cooldown_ms = 300;
		settings::deepwoken::ap_fallback_dodge_attempts = 2;
		settings::deepwoken::ap_vent_cooldown_ms = 8000;
		settings::deepwoken::ap_latency_ms = 0.0f;
		settings::deepwoken::ap_lead_ms = 96;
		settings::deepwoken::ap_windup_ms = 0;
		settings::deepwoken::ap_post_parry_guard_ms = 90;
		settings::deepwoken::ap_human_timing = false;
		
		
		
		

		settings::modnotifier::enabled = true;
	}

	bool load_config(const std::string& name)
	{
		std::string path = get_config_path(name);
		if (path.empty() || !std::filesystem::exists(path))
			return false;

		std::ifstream file(path);
		if (!file.is_open())
			return false;

		std::string json((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
		file.close();

		reset_to_defaults();

		std::string menu_section = extract_section(json, "menu");
		std::string visuals_section = extract_section(json, "visuals");
		std::string lighting_section = extract_section(json, "lighting");
		std::string movement_section = extract_section(json, "movement");
		std::string deepwoken_section = extract_section(json, "deepwoken");

		std::string speedhack_section = extract_section(movement_section, "speedhack");
		std::string flyhack_section = extract_section(movement_section, "flyhack");
		std::string dw_combat_section = extract_section(deepwoken_section, "combat");
		std::string dw_visuals_section = extract_section(deepwoken_section, "visuals");
		std::string auth_section = extract_section(json, "auth");

		if (!menu_section.empty())
		{
			std::string menu_keybind_str = read_string(menu_section, "menu_keybind", "");
			if (!menu_keybind_str.empty())
			{
				settings::menu::menu_keybind = key_name_to_code(menu_keybind_str);
			}
			else
			{
				settings::menu::menu_keybind = read_int(menu_section, "menu_keybind", settings::menu::menu_keybind);
			}
			settings::menu::streamproof = read_bool(menu_section, "streamproof", settings::menu::streamproof);
		}

		if (!visuals_section.empty())
		{
			settings::visuals::enable_enemies = read_bool(visuals_section, "enable_enemies", settings::visuals::enable_enemies);
			settings::visuals::enable_client = read_bool(visuals_section, "enable_client", settings::visuals::enable_client);
			settings::visuals::use_team_color = read_bool(visuals_section, "use_team_color", settings::visuals::use_team_color);
			settings::visuals::mm2_esp = read_bool(visuals_section, "mm2_esp", settings::visuals::mm2_esp);
			settings::visuals::box = read_bool(visuals_section, "box", settings::visuals::box);
			settings::visuals::box_type = read_int(visuals_section, "box_type", settings::visuals::box_type);
			read_color(visuals_section, "box_color", settings::visuals::box_color);
			settings::visuals::box_fill = read_bool(visuals_section, "box_fill", settings::visuals::box_fill);
			read_color(visuals_section, "box_fill_color", settings::visuals::box_fill_color);
			settings::visuals::name = read_bool(visuals_section, "name", settings::visuals::name);
			settings::visuals::name_type = read_int(visuals_section, "name_type", settings::visuals::name_type);
			settings::visuals::name_display_type = read_int(visuals_section, "name_display_type", settings::visuals::name_display_type);
			read_color(visuals_section, "name_color", settings::visuals::name_color);
			settings::visuals::healthbar = read_bool(visuals_section, "healthbar", settings::visuals::healthbar);
			read_color(visuals_section, "healthbar_color", settings::visuals::healthbar_color);
			settings::visuals::health_based_healthbar = read_bool(visuals_section, "health_based_healthbar", settings::visuals::health_based_healthbar);
			settings::visuals::health_percent = read_bool(visuals_section, "health_percent", settings::visuals::health_percent);
			read_color(visuals_section, "health_percent_color", settings::visuals::health_percent_color);
			settings::visuals::armorbar = read_bool(visuals_section, "armorbar", settings::visuals::armorbar);
			read_color(visuals_section, "armorbar_color", settings::visuals::armorbar_color);
			settings::visuals::distance = read_bool(visuals_section, "distance", settings::visuals::distance);
			settings::visuals::distance_measurement = read_int(visuals_section, "distance_measurement", settings::visuals::distance_measurement);
			read_color(visuals_section, "distance_color", settings::visuals::distance_color);
			settings::visuals::tool = read_bool(visuals_section, "tool", settings::visuals::tool);
			read_color(visuals_section, "tool_color", settings::visuals::tool_color);
			settings::visuals::esp_font = read_int(visuals_section, "esp_font", settings::visuals::esp_font);
			settings::visuals::local_player = read_bool(visuals_section, "local_player", settings::visuals::local_player);
			settings::visuals::chams = read_bool(visuals_section, "chams", settings::visuals::chams);
			settings::visuals::chams_type = read_int(visuals_section, "chams_type", settings::visuals::chams_type);
			read_color(visuals_section, "chams_fill_color", settings::visuals::chams_fill_color);
			read_color(visuals_section, "chams_outline_color", settings::visuals::chams_outline_color);
			settings::visuals::chams_fill_enabled = read_bool(visuals_section, "chams_fill_enabled", settings::visuals::chams_fill_enabled);
			settings::visuals::chams_outline_enabled = read_bool(visuals_section, "chams_outline_enabled", settings::visuals::chams_outline_enabled);
			settings::visuals::target_warning_icon = read_bool(visuals_section, "target_warning_icon", settings::visuals::target_warning_icon);
			settings::visuals::target_warning_icon_size = read_float(visuals_section, "target_warning_icon_size", settings::visuals::target_warning_icon_size);
			settings::visuals::flags = read_bool(visuals_section, "flags", settings::visuals::flags);
			read_color(visuals_section, "flags_state_colour", settings::visuals::flags_state_colour);
			settings::visuals::blend = read_bool(visuals_section, "blend", settings::visuals::blend);
			read_color(visuals_section, "name_color_blend_start", settings::visuals::name_color_blend_start);
			read_color(visuals_section, "name_color_blend_end", settings::visuals::name_color_blend_end);
			read_color(visuals_section, "colorblend_start", settings::visuals::name_color_blend_start);
			read_color(visuals_section, "colorblend_end", settings::visuals::name_color_blend_end);

			{
				bool old_blend_name = read_bool(visuals_section, "blend_name", false);
				if (old_blend_name && !settings::visuals::blend)
					settings::visuals::blend = true;
			}

			settings::visuals::client_box = read_bool(visuals_section, "client_box", settings::visuals::client_box);
			read_color(visuals_section, "client_box_color", settings::visuals::client_box_color);
			settings::visuals::client_box_fill = read_bool(visuals_section, "client_box_fill", settings::visuals::client_box_fill);
			read_color(visuals_section, "client_box_fill_color", settings::visuals::client_box_fill_color);
			settings::visuals::client_name = read_bool(visuals_section, "client_name", settings::visuals::client_name);
			settings::visuals::client_avatar = read_bool(visuals_section, "client_avatar", settings::visuals::client_avatar);
			read_color(visuals_section, "client_name_color", settings::visuals::client_name_color);
			settings::visuals::client_healthbar = read_bool(visuals_section, "client_healthbar", settings::visuals::client_healthbar);
			read_color(visuals_section, "client_healthbar_color", settings::visuals::client_healthbar_color);
			settings::visuals::client_health_percent = read_bool(visuals_section, "client_health_percent", settings::visuals::client_health_percent);
			read_color(visuals_section, "client_health_percent_color", settings::visuals::client_health_percent_color);
			settings::visuals::client_armorbar = read_bool(visuals_section, "client_armorbar", settings::visuals::client_armorbar);
			read_color(visuals_section, "client_armorbar_color", settings::visuals::client_armorbar_color);
			settings::visuals::client_distance = read_bool(visuals_section, "client_distance", settings::visuals::client_distance);
			read_color(visuals_section, "client_distance_color", settings::visuals::client_distance_color);
			settings::visuals::client_tool = read_bool(visuals_section, "client_tool", settings::visuals::client_tool);
			read_color(visuals_section, "client_tool_color", settings::visuals::client_tool_color);
			settings::visuals::client_chams = read_bool(visuals_section, "client_chams", settings::visuals::client_chams);
			read_color(visuals_section, "client_chams_fill_color", settings::visuals::client_chams_fill_color);
			read_color(visuals_section, "client_chams_outline_color", settings::visuals::client_chams_outline_color);
			settings::visuals::client_flags = read_bool(visuals_section, "client_flags", settings::visuals::client_flags);
			read_color(visuals_section, "client_flags_state_colour", settings::visuals::client_flags_state_colour);
			settings::visuals::client_headless = read_bool(visuals_section, "client_headless", settings::visuals::client_headless);
			settings::visuals::client_korblox = read_bool(visuals_section, "client_korblox", settings::visuals::client_korblox);
			settings::visuals::fade_in_speed = read_float(visuals_section, "fade_in_speed", settings::visuals::fade_in_speed);
			settings::visuals::fade_out_speed = read_float(visuals_section, "fade_out_speed", settings::visuals::fade_out_speed);
		}

		if (!lighting_section.empty())
		{
			settings::lighting::no_fog = read_bool(lighting_section, "no_fog", settings::lighting::no_fog);
			settings::lighting::fullbright = read_bool(lighting_section, "fullbright", settings::lighting::fullbright);
			settings::lighting::fullbright_level = read_float(lighting_section, "fullbright_level", settings::lighting::fullbright_level);
		}

		if (!speedhack_section.empty())
		{
			settings::movement::speedhack::enabled = read_bool(speedhack_section, "enabled", settings::movement::speedhack::enabled);
			settings::movement::speedhack::mode = read_int(speedhack_section, "mode", settings::movement::speedhack::mode);
			settings::movement::speedhack::speed = read_float(speedhack_section, "speed", settings::movement::speedhack::speed);
			settings::movement::speedhack::keybind = read_int(speedhack_section, "keybind", settings::movement::speedhack::keybind);
			settings::movement::speedhack::activation_mode = read_int(speedhack_section, "activation_mode", settings::movement::speedhack::activation_mode);
		}

		if (!flyhack_section.empty())
		{
			settings::movement::flyhack::enabled = read_bool(flyhack_section, "enabled", settings::movement::flyhack::enabled);
			settings::movement::flyhack::mode = read_int(flyhack_section, "mode", settings::movement::flyhack::mode);
			settings::movement::flyhack::speed = read_float(flyhack_section, "speed", settings::movement::flyhack::speed);
			settings::movement::flyhack::keybind = read_int(flyhack_section, "keybind", settings::movement::flyhack::keybind);
			settings::movement::flyhack::activation_mode = read_int(flyhack_section, "activation_mode", settings::movement::flyhack::activation_mode);
		}

		std::string no_fall_section = extract_section(movement_section, "no_fall");
		if (!no_fall_section.empty())
		{
			settings::movement::no_fall::enabled = read_bool(no_fall_section, "enabled", settings::movement::no_fall::enabled);
		}

		std::string noclip_section = extract_section(movement_section, "noclip");
		if (!noclip_section.empty())
		{
			settings::movement::noclip::enabled = read_bool(noclip_section, "enabled", settings::movement::noclip::enabled);
			settings::movement::noclip::collisions_while_knocked = read_bool(noclip_section, "collisions_while_knocked", settings::movement::noclip::collisions_while_knocked);
			settings::movement::noclip::keybind = read_int(noclip_section, "keybind", settings::movement::noclip::keybind);
			settings::movement::noclip::debug = read_bool(noclip_section, "debug", settings::movement::noclip::debug);
			settings::movement::noclip::debug_trace_ms = read_int(noclip_section, "debug_trace_ms", settings::movement::noclip::debug_trace_ms);
			settings::movement::noclip::debug_stealth_flags = read_bool(noclip_section, "debug_stealth_flags", settings::movement::noclip::debug_stealth_flags);
			settings::movement::noclip::debug_world_parts = read_bool(noclip_section, "debug_world_parts", settings::movement::noclip::debug_world_parts);
			settings::movement::noclip::debug_world_radius = read_float(noclip_section, "debug_world_radius", settings::movement::noclip::debug_world_radius);
			settings::movement::noclip::controller_mode = read_int(noclip_section, "controller_mode",
				read_int(noclip_section, "debug_controller_mode", settings::movement::noclip::controller_mode));
			settings::movement::noclip::move_mode = read_int(noclip_section, "move_mode", settings::movement::noclip::move_mode);
			settings::movement::noclip::move_speed = read_float(noclip_section, "move_speed", settings::movement::noclip::move_speed);
		}

		if (!dw_combat_section.empty())
		{
			settings::deepwoken::auto_assassinate = read_bool(dw_combat_section, "auto_assassinate", settings::deepwoken::auto_assassinate);
			settings::deepwoken::assassinate_key = read_int(dw_combat_section, "assassinate_key", settings::deepwoken::assassinate_key);
			settings::deepwoken::assassinate_range = read_float(dw_combat_section, "assassinate_range", settings::deepwoken::assassinate_range);
			settings::deepwoken::assassinate_require_behind = read_bool(dw_combat_section, "assassinate_require_behind", settings::deepwoken::assassinate_require_behind);
			settings::deepwoken::assassinate_cooldown_ms = read_int(dw_combat_section, "assassinate_cooldown_ms", settings::deepwoken::assassinate_cooldown_ms);
			settings::deepwoken::roll_key = read_int(dw_combat_section, "roll_key", settings::deepwoken::roll_key);
			settings::deepwoken::auto_parry = read_bool(dw_combat_section, "auto_parry", settings::deepwoken::auto_parry);
			settings::deepwoken::auto_parry_debug = read_bool(dw_combat_section, "auto_parry_debug",
				read_bool(dw_combat_section, "ap_breaker_debug",
					read_bool(dw_combat_section, "parry_debug", settings::deepwoken::auto_parry_debug)));
			settings::deepwoken::ap_debug_hitbox = read_bool(dw_combat_section, "ap_debug_hitbox",
				settings::deepwoken::ap_debug_hitbox);
			settings::deepwoken::parry_key = read_int(dw_combat_section, "parry_key", settings::deepwoken::parry_key);
			settings::deepwoken::block_key = read_int(dw_combat_section, "block_key", settings::deepwoken::block_key);
			settings::deepwoken::dodge_key_setting = read_int(dw_combat_section, "dodge_key_setting", settings::deepwoken::dodge_key_setting);
			settings::deepwoken::auto_parry_range = read_float(dw_combat_section, "auto_parry_range", settings::deepwoken::auto_parry_range);
			settings::deepwoken::auto_parry_bias_ms = read_int(dw_combat_section, "auto_parry_bias_ms", settings::deepwoken::auto_parry_bias_ms);
			settings::deepwoken::auto_parry_jitter_ms = read_int(dw_combat_section, "auto_parry_jitter_ms", settings::deepwoken::auto_parry_jitter_ms);
			settings::deepwoken::auto_parry_facing_dot = read_float(dw_combat_section, "auto_parry_facing_dot", settings::deepwoken::auto_parry_facing_dot);
			settings::deepwoken::auto_parry_poll_ms = read_int(dw_combat_section, "auto_parry_poll_ms", settings::deepwoken::auto_parry_poll_ms);
			settings::deepwoken::auto_parry_max_targets = read_int(dw_combat_section, "auto_parry_max_targets", settings::deepwoken::auto_parry_max_targets);
			settings::deepwoken::auto_parry_punishable_ms = read_int(dw_combat_section, "auto_parry_punishable_ms", settings::deepwoken::auto_parry_punishable_ms);
			settings::deepwoken::auto_parry_after_ms = read_int(dw_combat_section, "auto_parry_after_ms", settings::deepwoken::auto_parry_after_ms);
			settings::deepwoken::auto_parry_repeat = read_bool(dw_combat_section, "auto_parry_repeat", settings::deepwoken::auto_parry_repeat);
			settings::deepwoken::ap_fallback_block = read_bool(dw_combat_section, "ap_fallback_block", settings::deepwoken::ap_fallback_block);
			settings::deepwoken::ap_fallback_dodge = read_bool(dw_combat_section, "ap_fallback_dodge", settings::deepwoken::ap_fallback_dodge);
			settings::deepwoken::ap_fallback_vent = read_bool(dw_combat_section, "ap_fallback_vent", settings::deepwoken::ap_fallback_vent);
			settings::deepwoken::ap_roll_cancel = read_bool(dw_combat_section, "ap_roll_cancel", settings::deepwoken::ap_roll_cancel);
			settings::deepwoken::ap_roll_cancel_delay_ms = read_int(dw_combat_section, "ap_roll_cancel_delay_ms", settings::deepwoken::ap_roll_cancel_delay_ms);
			settings::deepwoken::ap_block_hold_ms = read_int(dw_combat_section, "ap_block_hold_ms", settings::deepwoken::ap_block_hold_ms);
			settings::deepwoken::ap_tap_hold_ms = read_int(dw_combat_section, "ap_tap_hold_ms", settings::deepwoken::ap_tap_hold_ms);
			settings::deepwoken::ap_dodge_hold_ms = read_int(dw_combat_section, "ap_dodge_hold_ms", settings::deepwoken::ap_dodge_hold_ms);
			settings::deepwoken::ap_vent_hold_ms = read_int(dw_combat_section, "ap_vent_hold_ms", settings::deepwoken::ap_vent_hold_ms);
			settings::deepwoken::ap_roll_cancel_hold_ms = read_int(dw_combat_section, "ap_roll_cancel_hold_ms", settings::deepwoken::ap_roll_cancel_hold_ms);
			settings::deepwoken::ap_use_state_checks = read_bool(dw_combat_section, "ap_use_state_checks", settings::deepwoken::ap_use_state_checks);
			settings::deepwoken::ap_vent_min_tempo = read_int(dw_combat_section, "ap_vent_min_tempo", settings::deepwoken::ap_vent_min_tempo);
			settings::deepwoken::ap_block_max_break_ratio = read_float(dw_combat_section, "ap_block_max_break_ratio", settings::deepwoken::ap_block_max_break_ratio);
			settings::deepwoken::ap_tap_jitter_ms = read_int(dw_combat_section, "ap_tap_jitter_ms", settings::deepwoken::ap_tap_jitter_ms);
			settings::deepwoken::ap_max_late_ms = read_int(dw_combat_section, "ap_max_late_ms", settings::deepwoken::ap_max_late_ms);
			settings::deepwoken::ap_attempt_resolve_ms = read_int(dw_combat_section, "ap_attempt_resolve_ms", settings::deepwoken::ap_attempt_resolve_ms);
			settings::deepwoken::ap_press_gap_ms = read_int(dw_combat_section, "ap_press_gap_ms", settings::deepwoken::ap_press_gap_ms);
			settings::deepwoken::ap_parry_cd_ms = read_int(dw_combat_section, "ap_parry_cd_ms", settings::deepwoken::ap_parry_cd_ms);
			settings::deepwoken::ap_parry_fail_lock_ms = read_int(dw_combat_section, "ap_parry_fail_lock_ms", settings::deepwoken::ap_parry_fail_lock_ms);
			settings::deepwoken::ap_dodge_cooldown_ms = read_int(dw_combat_section, "ap_dodge_cooldown_ms", settings::deepwoken::ap_dodge_cooldown_ms);
			settings::deepwoken::ap_fallback_dodge_attempts = read_int(dw_combat_section, "ap_fallback_dodge_attempts", settings::deepwoken::ap_fallback_dodge_attempts);
			settings::deepwoken::ap_vent_cooldown_ms = read_int(dw_combat_section, "ap_vent_cooldown_ms", settings::deepwoken::ap_vent_cooldown_ms);
			settings::deepwoken::ap_latency_ms = read_float(dw_combat_section, "ap_latency_ms", settings::deepwoken::ap_latency_ms);
			settings::deepwoken::ap_lead_ms = read_int(dw_combat_section, "ap_lead_ms", settings::deepwoken::ap_lead_ms);
			settings::deepwoken::ap_windup_ms = read_int(dw_combat_section, "ap_windup_ms", settings::deepwoken::ap_windup_ms);
			settings::deepwoken::ap_post_parry_guard_ms = read_int(dw_combat_section, "ap_post_parry_guard_ms", settings::deepwoken::ap_post_parry_guard_ms);
			settings::deepwoken::ap_human_timing = read_bool(dw_combat_section, "ap_human_timing", settings::deepwoken::ap_human_timing);
		}

		if (!dw_visuals_section.empty())
		{
		}

		{
			std::string modnotifier_section = extract_section(json, "modnotifier");
			if (!modnotifier_section.empty())
				settings::modnotifier::enabled = read_bool(modnotifier_section, "enabled", settings::modnotifier::enabled);
		}

		return true;
	}

	bool delete_config(const std::string& name)
	{
		std::string path = get_config_path(name);
		if (path.empty() || !std::filesystem::exists(path))
			return false;

		try
		{
			return std::filesystem::remove(path);
		}
		catch (...)
		{
			return false;
		}
	}

	bool config_exists(const std::string& name)
	{
		std::string path = get_config_path(name);
		return !path.empty() && std::filesystem::exists(path);
	}

	void open_file_location()
	{
		ensure_config_directory();
		std::string dir = get_config_directory();
		if (!dir.empty() && std::filesystem::exists(dir))
		{
			ShellExecuteA(NULL, "open", dir.c_str(), NULL, NULL, SW_SHOWDEFAULT);
		}
	}
}

void external_config::ensure()
{
	namespace fs = std::filesystem;

	config::migrate_legacy_configs_once();
	fs::create_directories(config::get_config_directory());
	fs::create_directories(config::base_dir() + "\\configs\\external");

	std::string path = config::external_config_path();
	if (!fs::exists(path))
	{
		nlohmann::json j;
		j["config_version"] = 3;
		j["cheat_name"] = "NIGHTFALL";
		j["autoload_config"] = "";
		j["offsets_auto_update"] = true;
		j["offsets_provider_url"] = "";

		std::ofstream f(path);
		if (f.is_open())
		{
			f << j.dump(4);
			f.close();
		}
	}
}

void external_config::load()
{
	ensure();

	std::string path = config::external_config_path();
	std::ifstream f(path);
	if (!f.is_open()) return;

	try
	{
		nlohmann::json j = nlohmann::json::parse(f);
		f.close();


		if (j.contains("cheat_name") && j["cheat_name"].is_string())
			external_config::cheat_name = j["cheat_name"].get<std::string>();

		if (j.contains("autoload_config") && j["autoload_config"].is_string())
			external_config::autoload_config = j["autoload_config"].get<std::string>();


		if (j.contains("offsets_auto_update") && j["offsets_auto_update"].is_boolean())
			external_config::offsets_auto_update = j["offsets_auto_update"].get<bool>();

		if (j.contains("offsets_provider_url") && j["offsets_provider_url"].is_string())
			external_config::offsets_provider_url = j["offsets_provider_url"].get<std::string>();


	}
	catch (...) {}
}

void external_config::save()
{
	ensure();

	std::string path = config::external_config_path();
	nlohmann::json j;
	j["config_version"] = 3;
	j["cheat_name"] = external_config::cheat_name;
	j["autoload_config"] = external_config::autoload_config;
	j["offsets_auto_update"] = external_config::offsets_auto_update;
	j["offsets_provider_url"] = external_config::offsets_provider_url;

	std::ofstream f(path);
	if (f.is_open())
	{
		f << j.dump(4);
		f.close();
	}
}