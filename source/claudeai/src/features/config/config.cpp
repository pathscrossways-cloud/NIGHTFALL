#include "config.h"
#include "../../settings.h"
#include "../../menu/keybind/keybind.h"
#include "../../ext/json/json.hpp"
#include <windows.h>
#include <shlobj.h>
#include <fstream>
#include <sstream>
#include <filesystem>
#include <imgui/imgui.h>

namespace config
{
	std::string get_config_directory()
	{
		return "configs\\game";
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
		write_bool(ss, "watermark", settings::menu::watermark);
		write_bool(ss, "streamproof", settings::menu::streamproof);
		write_bool(ss, "vsync", settings::menu::vsync);
		write_bool(ss, "performance_mode", settings::menu::performance_mode);
		write_bool(ss, "randomize_window_identity", settings::menu::randomize_window_identity);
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
		write_bool(ss, "debug_wallcheck", settings::visuals::debug_wallcheck);
		write_float(ss, "fade_in_speed", settings::visuals::fade_in_speed);
		write_float(ss, "fade_out_speed", settings::visuals::fade_out_speed);
		ss << "  },\n";

		ss << "  \"movement\": {\n";
		ss << "    \"speedhack\": {\n";
		write_bool(ss, "enabled", settings::movement::speedhack::enabled);
		write_int(ss, "mode", settings::movement::speedhack::mode);
		write_float(ss, "speed", settings::movement::speedhack::speed);
		write_int(ss, "keybind", settings::movement::speedhack::keybind);
		write_int(ss, "activation_mode", settings::movement::speedhack::activation_mode);
		ss << "    },\n";
		ss << "    \"jumphack\": {\n";
		write_bool(ss, "enabled", settings::movement::jumphack::enabled);
		write_float(ss, "value", settings::movement::jumphack::value);
		write_int(ss, "keybind", settings::movement::jumphack::keybind);
		write_int(ss, "activation_mode", settings::movement::jumphack::activation_mode);
		ss << "    },\n";
		ss << "    \"flyhack\": {\n";
		write_bool(ss, "enabled", settings::movement::flyhack::enabled);
		write_int(ss, "mode", settings::movement::flyhack::mode);
		write_float(ss, "speed", settings::movement::flyhack::speed);
		write_int(ss, "keybind", settings::movement::flyhack::keybind);
		write_int(ss, "activation_mode", settings::movement::flyhack::activation_mode);
		ss << "    },\n";
		ss << "    \"tickrate\": {\n";
		write_bool(ss, "enabled", settings::movement::tickrate::enabled);
		write_float(ss, "value", settings::movement::tickrate::value);
		ss << "    },\n";
		ss << "    \"nojumpcooldown\": {\n";
		write_bool(ss, "enabled", settings::movement::nojumpcooldown::enabled);
		ss << "    },\n";
		ss << "    \"noclip\": {\n";
		write_bool(ss, "enabled", settings::movement::noclip::enabled);
		ss << "    },\n";
		ss << "    \"no_fall\": {\n";
		write_bool(ss, "enabled", settings::movement::no_fall::enabled);
		ss << "    },\n";
		ss << "    \"infinite_jump\": {\n";
		write_bool(ss, "enabled", settings::movement::infinite_jump::enabled);
		ss << "    }\n";
		ss << "  },\n";

		ss << "  \"exploits\": {\n";
		ss << "    \"antiafk\": {\n";
		write_bool(ss, "enabled", settings::exploits::antiafk::enabled);
		ss << "    },\n";
		ss << "    \"freezeplayer\": {\n";
		write_bool(ss, "enabled", settings::exploits::freezeplayer::enabled);
		write_int(ss, "keybind", settings::exploits::freezeplayer::keybind);
		write_int(ss, "activation_mode", settings::exploits::freezeplayer::activation_mode);
		ss << "    }\n";
		ss << "  },\n";

		ss << "  \"lighting\": {\n";
		ss << "    \"fog\": {\n";
		write_bool(ss, "enabled", settings::lighting::fog::enabled);
		write_float(ss, "fog_start", settings::lighting::fog::fog_start);
		write_float(ss, "fog_end", settings::lighting::fog::fog_end);
		write_float(ss, "fog_r", settings::lighting::fog::fog_r);
		write_float(ss, "fog_g", settings::lighting::fog::fog_g);
		write_float(ss, "fog_b", settings::lighting::fog::fog_b);
		ss << "    },\n";
		ss << "    \"exposure\": {\n";
		write_bool(ss, "enabled", settings::lighting::exposure::enabled);
		write_float(ss, "value", settings::lighting::exposure::exposure);
		ss << "    },\n";
		ss << "    \"shadows\": {\n";
		write_bool(ss, "disable", settings::lighting::shadows::disable);
		ss << "    },\n";
		ss << "    \"clocktime\": {\n";
		write_bool(ss, "enabled", settings::lighting::clocktime::enabled);
		write_float(ss, "clock_time", settings::lighting::clocktime::clock_time);
		ss << "    }\n";
		ss << "  },\n";

		ss << "  \"deepwoken\": {\n";
		ss << "    \"combat\": {\n";
		write_bool(ss, "auto_parry", settings::deepwoken::auto_parry);
		write_bool(ss, "auto_dodge", settings::deepwoken::auto_dodge);
		write_bool(ss, "auto_attack", settings::deepwoken::auto_attack);
		write_bool(ss, "m1_hold", settings::deepwoken::m1_hold);
		write_bool(ss, "cue_reactions", settings::deepwoken::cue_reactions);
		write_bool(ss, "anim_cues", settings::deepwoken::anim_cues);
		write_int(ss, "anim_cue_delay_ms", settings::deepwoken::anim_cue_delay_ms);
		write_float(ss, "anim_cue_range", settings::deepwoken::anim_cue_range);
		write_float(ss, "anim_cue_facing_dot", settings::deepwoken::anim_cue_facing_dot);
		write_int(ss, "anim_cue_cooldown_ms", settings::deepwoken::anim_cue_cooldown_ms);
		write_int(ss, "anim_cue_baseline_ms", settings::deepwoken::anim_cue_baseline_ms);
	write_int(ss, "anim_cue_bias_ms", settings::deepwoken::anim_cue_bias_ms);
	write_bool(ss, "anim_known_only", settings::deepwoken::anim_known_only);
		write_bool(ss, "spam_parry", settings::deepwoken::spam_parry);
		write_int(ss, "parry_delay_ms", settings::deepwoken::parry_delay_ms);
		write_int(ss, "parry_jitter_ms", settings::deepwoken::parry_jitter_ms);
		write_int(ss, "spam_interval_ms", settings::deepwoken::spam_interval_ms);
		write_int(ss, "dodge_delay_ms", settings::deepwoken::dodge_delay_ms);
		write_float(ss, "combat_range", settings::deepwoken::combat_range);
		write_float(ss, "attack_range", settings::deepwoken::attack_range);
		write_int(ss, "attack_interval_ms", settings::deepwoken::attack_interval_ms);
		write_bool(ss, "require_foreground", settings::deepwoken::require_foreground);
		write_bool(ss, "aim_assist", settings::deepwoken::aim_assist);
		write_float(ss, "aim_fov", settings::deepwoken::aim_fov);
		write_float(ss, "aim_smooth", settings::deepwoken::aim_smooth);
		write_bool(ss, "aim_target_players", settings::deepwoken::aim_target_players);
		write_bool(ss, "aim_target_mobs", settings::deepwoken::aim_target_mobs);
		write_bool(ss, "aim_ignore_whitelist", settings::deepwoken::aim_ignore_whitelist);
		write_bool(ss, "aim_require_attack", settings::deepwoken::aim_require_attack);
		write_bool(ss, "aim_show_fov", settings::deepwoken::aim_show_fov);
		write_color(ss, "aim_color", settings::deepwoken::aim_color);
		write_bool(ss, "break_guard", settings::deepwoken::break_guard);
		write_int(ss, "break_guard_percent", settings::deepwoken::break_guard_percent);
		write_bool(ss, "auto_vent", settings::deepwoken::auto_vent);
		write_int(ss, "vent_key", settings::deepwoken::vent_key);
		write_int(ss, "vent_cooldown_ms", settings::deepwoken::vent_cooldown_ms);
		write_bool(ss, "roll_behind", settings::deepwoken::roll_behind);
		write_bool(ss, "auto_feint", settings::deepwoken::auto_feint);
		write_int(ss, "feint_chance_percent", settings::deepwoken::feint_chance_percent);
		write_int(ss, "feint_delay_ms", settings::deepwoken::feint_delay_ms);
		write_int(ss, "feint_cooldown_ms", settings::deepwoken::feint_cooldown_ms);
		write_bool(ss, "auto_assassinate", settings::deepwoken::auto_assassinate);
		write_int(ss, "assassinate_key", settings::deepwoken::assassinate_key);
		write_float(ss, "assassinate_range", settings::deepwoken::assassinate_range);
		write_bool(ss, "assassinate_require_behind", settings::deepwoken::assassinate_require_behind);
		write_int(ss, "assassinate_cooldown_ms", settings::deepwoken::assassinate_cooldown_ms);
		write_bool(ss, "auto_uppercut", settings::deepwoken::auto_uppercut);
		write_bool(ss, "uppercut_on_crouch", settings::deepwoken::uppercut_on_crouch);
		write_int(ss, "uppercut_key", settings::deepwoken::uppercut_key);
		write_float(ss, "uppercut_range", settings::deepwoken::uppercut_range);
		write_int(ss, "uppercut_delay_ms", settings::deepwoken::uppercut_delay_ms);
		write_int(ss, "uppercut_cooldown_ms", settings::deepwoken::uppercut_cooldown_ms);
		write_bool(ss, "auto_air_counter", settings::deepwoken::auto_air_counter);
		write_bool(ss, "air_counter_on_ground", settings::deepwoken::air_counter_on_ground);
		write_float(ss, "air_counter_range", settings::deepwoken::air_counter_range);
		write_int(ss, "air_counter_delay_ms", settings::deepwoken::air_counter_delay_ms);
		write_int(ss, "air_counter_cooldown_ms", settings::deepwoken::air_counter_cooldown_ms);
		write_bool(ss, "roll_cancel", settings::deepwoken::roll_cancel);
		write_int(ss, "roll_cancel_delay_ms", settings::deepwoken::roll_cancel_delay_ms);
		write_int(ss, "roll_key", settings::deepwoken::roll_key);
		write_bool(ss, "anim_debug", settings::deepwoken::anim_debug);
		write_bool(ss, "parry_debug", settings::deepwoken::parry_debug);
		ss << "    },\n";
		ss << "    \"farm\": {\n";
		write_bool(ss, "auto_farm", settings::deepwoken::auto_farm);
		write_bool(ss, "farm_teleport", settings::deepwoken::farm_teleport);
		write_float(ss, "farm_range", settings::deepwoken::farm_range);
		write_float(ss, "farm_offset", settings::deepwoken::farm_offset);
		write_int(ss, "farm_interval_ms", settings::deepwoken::farm_interval_ms);
		write_bool(ss, "auto_loot", settings::deepwoken::auto_loot);
		write_float(ss, "loot_range", settings::deepwoken::loot_range);
		write_int(ss, "loot_presses", settings::deepwoken::loot_presses);
		write_bool(ss, "auto_campfire", settings::deepwoken::auto_campfire);
		write_bool(ss, "bring_mobs", settings::deepwoken::bring_mobs);
		write_float(ss, "bring_range", settings::deepwoken::bring_range);
		write_float(ss, "bring_distance", settings::deepwoken::bring_distance);
		ss << "    },\n";
		ss << "    \"visuals\": {\n";
		write_bool(ss, "esp_mobs", settings::deepwoken::esp_mobs);
		write_bool(ss, "esp_chests", settings::deepwoken::esp_chests);
		write_bool(ss, "esp_campfires", settings::deepwoken::esp_campfires);
		write_bool(ss, "esp_names", settings::deepwoken::esp_names);
		write_bool(ss, "esp_distance", settings::deepwoken::esp_distance);
		write_bool(ss, "esp_health", settings::deepwoken::esp_health);
		write_bool(ss, "esp_skeleton", settings::deepwoken::esp_skeleton);
		write_bool(ss, "esp_tracers", settings::deepwoken::esp_tracers);
		write_float(ss, "esp_max_distance", settings::deepwoken::esp_max_distance);
		write_color(ss, "mob_color", settings::deepwoken::mob_color);
		write_color(ss, "chest_color", settings::deepwoken::chest_color);
		write_color(ss, "campfire_color", settings::deepwoken::campfire_color);
		write_color(ss, "tracer_color", settings::deepwoken::tracer_color);
		write_bool(ss, "fullbright", settings::deepwoken::fullbright);
		write_float(ss, "fullbright_brightness", settings::deepwoken::fullbright_brightness);
		write_float(ss, "fullbright_ambient", settings::deepwoken::fullbright_ambient);
		write_bool(ss, "fov_override", settings::deepwoken::fov_override);
		write_float(ss, "fov_value", settings::deepwoken::fov_value);
		ss << "    },\n";
		ss << "    \"stealth\": {\n";
		write_bool(ss, "safe_mode", settings::deepwoken::safe_mode);
		write_bool(ss, "input_only", settings::deepwoken::input_only);
		write_bool(ss, "legit_mode", settings::deepwoken::legit_mode);
		write_int(ss, "reaction_miss_percent", settings::deepwoken::reaction_miss_percent);
		write_bool(ss, "panic_low_health", settings::deepwoken::panic_low_health);
		write_float(ss, "panic_health", settings::deepwoken::panic_health);
		ss << "    }\n";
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
		settings::menu::menu_keybind = VK_INSERT;
		settings::menu::watermark = false;
		settings::menu::streamproof = false;
		settings::menu::vsync = false;
		settings::menu::performance_mode = false;
		settings::menu::randomize_window_identity = true;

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
		settings::visuals::debug_wallcheck = false;
		settings::visuals::fade_in_speed = 5.0f;
		settings::visuals::fade_out_speed = 5.0f;
		settings::visuals::client_headless = false;
		settings::visuals::client_korblox = false;

		settings::movement::speedhack::enabled = false;
		settings::movement::speedhack::mode = 0;
		settings::movement::speedhack::speed = 50.0f;
		settings::movement::speedhack::keybind = 0;
		settings::movement::speedhack::activation_mode = 1;

		settings::movement::jumphack::enabled = false;
		settings::movement::jumphack::value = 50.0f;
		settings::movement::jumphack::keybind = 0;
		settings::movement::jumphack::activation_mode = 1;

		settings::movement::flyhack::enabled = false;
		settings::movement::flyhack::mode = 0;
		settings::movement::flyhack::speed = 50.0f;
		settings::movement::flyhack::keybind = 0;
		settings::movement::flyhack::activation_mode = 1;

		settings::movement::tickrate::enabled = false;
		settings::movement::tickrate::value = 240.0f;
		settings::movement::nojumpcooldown::enabled = false;
		settings::movement::noclip::enabled = false;
		settings::movement::no_fall::enabled = false;
		settings::movement::infinite_jump::enabled = false;

		settings::lighting::fog::enabled = false;
		settings::lighting::fog::fog_start = 0.0f;
		settings::lighting::fog::fog_end = 500.0f;
		settings::lighting::fog::fog_r = 0.75f;
		settings::lighting::fog::fog_g = 0.75f;
		settings::lighting::fog::fog_b = 0.75f;

		settings::lighting::exposure::enabled = false;
		settings::lighting::exposure::exposure = 0.0f;
		settings::lighting::shadows::disable = false;

		settings::lighting::clocktime::enabled = false;
		settings::lighting::clocktime::clock_time = 12.0f;

		settings::deepwoken::auto_parry = false;
		settings::deepwoken::auto_dodge = false;
		settings::deepwoken::auto_attack = false;
		settings::deepwoken::m1_hold = false;
		settings::deepwoken::cue_reactions = true;
		settings::deepwoken::anim_cues = false;
		settings::deepwoken::anim_cue_delay_ms = 90;
		settings::deepwoken::anim_cue_range = 14.0f;
		settings::deepwoken::anim_cue_facing_dot = 0.35f;
		settings::deepwoken::anim_cue_cooldown_ms = 120;
		settings::deepwoken::anim_cue_baseline_ms = 1400;
	settings::deepwoken::anim_cue_bias_ms = 0;
	settings::deepwoken::anim_known_only = true;
		settings::deepwoken::spam_parry = false;
		settings::deepwoken::parry_delay_ms = 90;
		settings::deepwoken::parry_jitter_ms = 45;
		settings::deepwoken::spam_interval_ms = 340;
		settings::deepwoken::dodge_delay_ms = 70;
		settings::deepwoken::combat_range = 40.f;
		settings::deepwoken::attack_range = 14.f;
		settings::deepwoken::attack_interval_ms = 180;
		settings::deepwoken::require_foreground = true;
		settings::deepwoken::aim_assist = false;
		settings::deepwoken::aim_fov = 140.f;
		settings::deepwoken::aim_smooth = 5.f;
		settings::deepwoken::aim_target_players = true;
		settings::deepwoken::aim_target_mobs = true;
		settings::deepwoken::aim_ignore_whitelist = true;
		settings::deepwoken::aim_require_attack = true;
		settings::deepwoken::aim_show_fov = true;
		settings::deepwoken::aim_color[0] = 0.70f; settings::deepwoken::aim_color[1] = 0.45f; settings::deepwoken::aim_color[2] = 1.00f; settings::deepwoken::aim_color[3] = 1.00f;
		settings::deepwoken::break_guard = true;
		settings::deepwoken::break_guard_percent = 60;
		settings::deepwoken::auto_vent = false;
		settings::deepwoken::vent_key = 'G';
		settings::deepwoken::vent_cooldown_ms = 8000;
		settings::deepwoken::roll_behind = false;
		settings::deepwoken::auto_feint = false;
		settings::deepwoken::feint_chance_percent = 30;
		settings::deepwoken::feint_delay_ms = 95;
		settings::deepwoken::feint_cooldown_ms = 1600;
		settings::deepwoken::auto_assassinate = false;
		settings::deepwoken::assassinate_key = 'B';
		settings::deepwoken::assassinate_range = 9.f;
		settings::deepwoken::assassinate_require_behind = true;
		settings::deepwoken::assassinate_cooldown_ms = 4000;
		settings::deepwoken::auto_uppercut = false;
		settings::deepwoken::uppercut_on_crouch = true;
		settings::deepwoken::uppercut_key = VK_CONTROL;
		settings::deepwoken::uppercut_range = 14.f;
		settings::deepwoken::uppercut_delay_ms = 120;
		settings::deepwoken::uppercut_cooldown_ms = 2500;
		settings::deepwoken::auto_air_counter = false;
		settings::deepwoken::air_counter_on_ground = false;
		settings::deepwoken::air_counter_range = 25.f;
		settings::deepwoken::air_counter_delay_ms = 80;
		settings::deepwoken::air_counter_cooldown_ms = 600;
		settings::deepwoken::roll_cancel = false;
		settings::deepwoken::roll_cancel_delay_ms = 180;
		settings::deepwoken::roll_key = 'Q';
		settings::deepwoken::anim_debug = false;
		settings::deepwoken::parry_debug = false;
		settings::deepwoken::auto_farm = false;
		settings::deepwoken::farm_teleport = false;
		settings::deepwoken::farm_range = 140.f;
		settings::deepwoken::farm_offset = 5.f;
		settings::deepwoken::farm_interval_ms = 160;
		settings::deepwoken::auto_loot = false;
		settings::deepwoken::loot_range = 160.f;
		settings::deepwoken::loot_presses = 2;
		settings::deepwoken::auto_campfire = false;
		settings::deepwoken::bring_mobs = false;
		settings::deepwoken::bring_range = 90.f;
		settings::deepwoken::bring_distance = 6.f;
		settings::deepwoken::esp_mobs = true;
		settings::deepwoken::esp_chests = true;
		settings::deepwoken::esp_campfires = true;
		settings::deepwoken::esp_names = true;
		settings::deepwoken::esp_distance = true;
		settings::deepwoken::esp_health = true;
		settings::deepwoken::esp_skeleton = false;
		settings::deepwoken::esp_tracers = false;
		settings::deepwoken::esp_max_distance = 600.f;
		settings::deepwoken::mob_color[0] = 1.00f; settings::deepwoken::mob_color[1] = 0.32f; settings::deepwoken::mob_color[2] = 0.36f; settings::deepwoken::mob_color[3] = 1.00f;
		settings::deepwoken::chest_color[0] = 1.00f; settings::deepwoken::chest_color[1] = 0.82f; settings::deepwoken::chest_color[2] = 0.25f; settings::deepwoken::chest_color[3] = 1.00f;
		settings::deepwoken::campfire_color[0] = 1.00f; settings::deepwoken::campfire_color[1] = 0.55f; settings::deepwoken::campfire_color[2] = 0.18f; settings::deepwoken::campfire_color[3] = 1.00f;
		settings::deepwoken::tracer_color[0] = 0.70f; settings::deepwoken::tracer_color[1] = 0.45f; settings::deepwoken::tracer_color[2] = 1.00f; settings::deepwoken::tracer_color[3] = 1.00f;
		settings::deepwoken::fullbright = false;
		settings::deepwoken::fullbright_brightness = 3.f;
		settings::deepwoken::fullbright_ambient = 0.55f;
		settings::deepwoken::fov_override = false;
		settings::deepwoken::fov_value = 70.f;
		settings::deepwoken::safe_mode = true;
		settings::deepwoken::input_only = true;
		settings::deepwoken::legit_mode = true;
		settings::deepwoken::reaction_miss_percent = 12;
		settings::deepwoken::panic_low_health = false;
		settings::deepwoken::panic_health = 25.f;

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
		std::string movement_section = extract_section(json, "movement");
		std::string exploits_section = extract_section(json, "exploits");
		std::string lighting_section = extract_section(json, "lighting");
		std::string deepwoken_section = extract_section(json, "deepwoken");

		std::string speedhack_section = extract_section(movement_section, "speedhack");
		std::string flyhack_section = extract_section(movement_section, "flyhack");
		std::string tickrate_section = extract_section(movement_section, "tickrate");
		std::string jumphack_section = extract_section(movement_section, "jumphack");
		std::string fog_section = extract_section(lighting_section, "fog");
		std::string exposure_section = extract_section(lighting_section, "exposure");
		std::string shadows_section = extract_section(lighting_section, "shadows");
		std::string clocktime_section = extract_section(lighting_section, "clocktime");
		std::string dw_combat_section = extract_section(deepwoken_section, "combat");
		std::string dw_farm_section = extract_section(deepwoken_section, "farm");
		std::string dw_visuals_section = extract_section(deepwoken_section, "visuals");
		std::string dw_stealth_section = extract_section(deepwoken_section, "stealth");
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
			settings::menu::watermark = read_bool(menu_section, "watermark", settings::menu::watermark);
			settings::menu::streamproof = read_bool(menu_section, "streamproof", settings::menu::streamproof);
			settings::menu::vsync = read_bool(menu_section, "vsync", settings::menu::vsync);
			settings::menu::performance_mode = read_bool(menu_section, "performance_mode", settings::menu::performance_mode);
			settings::menu::randomize_window_identity = read_bool(menu_section, "randomize_window_identity", settings::menu::randomize_window_identity);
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
			settings::visuals::debug_wallcheck = read_bool(visuals_section, "debug_wallcheck", settings::visuals::debug_wallcheck);
			settings::visuals::fade_in_speed = read_float(visuals_section, "fade_in_speed", settings::visuals::fade_in_speed);
			settings::visuals::fade_out_speed = read_float(visuals_section, "fade_out_speed", settings::visuals::fade_out_speed);
		}

		if (!speedhack_section.empty())
		{
			settings::movement::speedhack::enabled = read_bool(speedhack_section, "enabled", settings::movement::speedhack::enabled);
			settings::movement::speedhack::mode = read_int(speedhack_section, "mode", settings::movement::speedhack::mode);
			settings::movement::speedhack::speed = read_float(speedhack_section, "speed", settings::movement::speedhack::speed);
			settings::movement::speedhack::keybind = read_int(speedhack_section, "keybind", settings::movement::speedhack::keybind);
			settings::movement::speedhack::activation_mode = read_int(speedhack_section, "activation_mode", settings::movement::speedhack::activation_mode);
		}

		if (!jumphack_section.empty())
		{
			settings::movement::jumphack::enabled = read_bool(jumphack_section, "enabled", settings::movement::jumphack::enabled);
			settings::movement::jumphack::value = read_float(jumphack_section, "value", settings::movement::jumphack::value);
			settings::movement::jumphack::keybind = read_int(jumphack_section, "keybind", settings::movement::jumphack::keybind);
			settings::movement::jumphack::activation_mode = read_int(jumphack_section, "activation_mode", settings::movement::jumphack::activation_mode);
		}

		if (!flyhack_section.empty())
		{
			settings::movement::flyhack::enabled = read_bool(flyhack_section, "enabled", settings::movement::flyhack::enabled);
			settings::movement::flyhack::mode = read_int(flyhack_section, "mode", settings::movement::flyhack::mode);
			settings::movement::flyhack::speed = read_float(flyhack_section, "speed", settings::movement::flyhack::speed);
			settings::movement::flyhack::keybind = read_int(flyhack_section, "keybind", settings::movement::flyhack::keybind);
			settings::movement::flyhack::activation_mode = read_int(flyhack_section, "activation_mode", settings::movement::flyhack::activation_mode);
		}

		if (!tickrate_section.empty())
		{
			settings::movement::tickrate::enabled = read_bool(tickrate_section, "enabled", settings::movement::tickrate::enabled);
			settings::movement::tickrate::value = read_float(tickrate_section, "value", settings::movement::tickrate::value);
		}

		std::string nojumpcooldown_section = extract_section(movement_section, "nojumpcooldown");
		if (!nojumpcooldown_section.empty())
		{
			settings::movement::nojumpcooldown::enabled = read_bool(nojumpcooldown_section, "enabled", settings::movement::nojumpcooldown::enabled);
		}

		std::string noclip_section = extract_section(movement_section, "noclip");
		if (!noclip_section.empty())
		{
			settings::movement::noclip::enabled = read_bool(noclip_section, "enabled", settings::movement::noclip::enabled);
		}

		std::string no_fall_section = extract_section(movement_section, "no_fall");
		if (!no_fall_section.empty())
		{
			settings::movement::no_fall::enabled = read_bool(no_fall_section, "enabled", settings::movement::no_fall::enabled);
		}

		std::string infinite_jump_section = extract_section(movement_section, "infinite_jump");
		if (!infinite_jump_section.empty())
		{
			settings::movement::infinite_jump::enabled = read_bool(infinite_jump_section, "enabled", settings::movement::infinite_jump::enabled);
		}

		std::string antiafk_section = extract_section(exploits_section, "antiafk");
		if (!antiafk_section.empty())
		{
			settings::exploits::antiafk::enabled = read_bool(antiafk_section, "enabled", settings::exploits::antiafk::enabled);
		}

		std::string freezeplayer_section = extract_section(exploits_section, "freezeplayer");
		if (!freezeplayer_section.empty())
		{
			settings::exploits::freezeplayer::enabled = read_bool(freezeplayer_section, "enabled", settings::exploits::freezeplayer::enabled);
			settings::exploits::freezeplayer::keybind = read_int(freezeplayer_section, "keybind", settings::exploits::freezeplayer::keybind);
			settings::exploits::freezeplayer::activation_mode = read_int(freezeplayer_section, "activation_mode", settings::exploits::freezeplayer::activation_mode);
		}


		if (!fog_section.empty())
		{
			settings::lighting::fog::enabled = read_bool(fog_section, "enabled", settings::lighting::fog::enabled);
			settings::lighting::fog::fog_start = read_float(fog_section, "fog_start", settings::lighting::fog::fog_start);
			settings::lighting::fog::fog_end = read_float(fog_section, "fog_end", settings::lighting::fog::fog_end);
			settings::lighting::fog::fog_r = read_float(fog_section, "fog_r", settings::lighting::fog::fog_r);
			settings::lighting::fog::fog_g = read_float(fog_section, "fog_g", settings::lighting::fog::fog_g);
			settings::lighting::fog::fog_b = read_float(fog_section, "fog_b", settings::lighting::fog::fog_b);
		}

		if (!exposure_section.empty())
		{
			settings::lighting::exposure::enabled = read_bool(exposure_section, "enabled", settings::lighting::exposure::enabled);
			settings::lighting::exposure::exposure = read_float(exposure_section, "value", settings::lighting::exposure::exposure);
		}
		if (!shadows_section.empty())
		{
			settings::lighting::shadows::disable = read_bool(shadows_section, "disable", settings::lighting::shadows::disable);
		}

		if (!clocktime_section.empty())
		{
			settings::lighting::clocktime::enabled = read_bool(clocktime_section, "enabled", settings::lighting::clocktime::enabled);
			settings::lighting::clocktime::clock_time = read_float(clocktime_section, "clock_time", settings::lighting::clocktime::clock_time);
		}

		if (!dw_combat_section.empty())
		{
			settings::deepwoken::auto_parry = read_bool(dw_combat_section, "auto_parry", settings::deepwoken::auto_parry);
			settings::deepwoken::auto_dodge = read_bool(dw_combat_section, "auto_dodge", settings::deepwoken::auto_dodge);
			settings::deepwoken::auto_attack = read_bool(dw_combat_section, "auto_attack", settings::deepwoken::auto_attack);
			settings::deepwoken::m1_hold = read_bool(dw_combat_section, "m1_hold", settings::deepwoken::m1_hold);
			settings::deepwoken::cue_reactions = read_bool(dw_combat_section, "cue_reactions", settings::deepwoken::cue_reactions);
			settings::deepwoken::anim_cues = read_bool(dw_combat_section, "anim_cues", settings::deepwoken::anim_cues);
			settings::deepwoken::anim_cue_delay_ms = read_int(dw_combat_section, "anim_cue_delay_ms", settings::deepwoken::anim_cue_delay_ms);
			settings::deepwoken::anim_cue_range = read_float(dw_combat_section, "anim_cue_range", settings::deepwoken::anim_cue_range);
			settings::deepwoken::anim_cue_facing_dot = read_float(dw_combat_section, "anim_cue_facing_dot", settings::deepwoken::anim_cue_facing_dot);
			settings::deepwoken::anim_cue_cooldown_ms = read_int(dw_combat_section, "anim_cue_cooldown_ms", settings::deepwoken::anim_cue_cooldown_ms);
			settings::deepwoken::anim_cue_baseline_ms = read_int(dw_combat_section, "anim_cue_baseline_ms", settings::deepwoken::anim_cue_baseline_ms);
	settings::deepwoken::anim_cue_bias_ms = read_int(dw_combat_section, "anim_cue_bias_ms", settings::deepwoken::anim_cue_bias_ms);
	settings::deepwoken::anim_known_only = read_bool(dw_combat_section, "anim_known_only", settings::deepwoken::anim_known_only);
			settings::deepwoken::spam_parry = read_bool(dw_combat_section, "spam_parry", settings::deepwoken::spam_parry);
			settings::deepwoken::parry_delay_ms = read_int(dw_combat_section, "parry_delay_ms", settings::deepwoken::parry_delay_ms);
			settings::deepwoken::parry_jitter_ms = read_int(dw_combat_section, "parry_jitter_ms", settings::deepwoken::parry_jitter_ms);
			settings::deepwoken::spam_interval_ms = read_int(dw_combat_section, "spam_interval_ms", settings::deepwoken::spam_interval_ms);
			settings::deepwoken::dodge_delay_ms = read_int(dw_combat_section, "dodge_delay_ms", settings::deepwoken::dodge_delay_ms);
			settings::deepwoken::combat_range = read_float(dw_combat_section, "combat_range", settings::deepwoken::combat_range);
			settings::deepwoken::attack_range = read_float(dw_combat_section, "attack_range", settings::deepwoken::attack_range);
			settings::deepwoken::attack_interval_ms = read_int(dw_combat_section, "attack_interval_ms", settings::deepwoken::attack_interval_ms);
			settings::deepwoken::require_foreground = read_bool(dw_combat_section, "require_foreground", settings::deepwoken::require_foreground);
			settings::deepwoken::aim_assist = read_bool(dw_combat_section, "aim_assist", settings::deepwoken::aim_assist);
			settings::deepwoken::aim_fov = read_float(dw_combat_section, "aim_fov", settings::deepwoken::aim_fov);
			settings::deepwoken::aim_smooth = read_float(dw_combat_section, "aim_smooth", settings::deepwoken::aim_smooth);
			settings::deepwoken::aim_target_players = read_bool(dw_combat_section, "aim_target_players", settings::deepwoken::aim_target_players);
			settings::deepwoken::aim_target_mobs = read_bool(dw_combat_section, "aim_target_mobs", settings::deepwoken::aim_target_mobs);
			settings::deepwoken::aim_ignore_whitelist = read_bool(dw_combat_section, "aim_ignore_whitelist", settings::deepwoken::aim_ignore_whitelist);
			settings::deepwoken::aim_require_attack = read_bool(dw_combat_section, "aim_require_attack", settings::deepwoken::aim_require_attack);
			settings::deepwoken::aim_show_fov = read_bool(dw_combat_section, "aim_show_fov", settings::deepwoken::aim_show_fov);
			read_color(dw_combat_section, "aim_color", settings::deepwoken::aim_color);
			settings::deepwoken::break_guard = read_bool(dw_combat_section, "break_guard", settings::deepwoken::break_guard);
			settings::deepwoken::break_guard_percent = read_int(dw_combat_section, "break_guard_percent", settings::deepwoken::break_guard_percent);
			settings::deepwoken::auto_vent = read_bool(dw_combat_section, "auto_vent", settings::deepwoken::auto_vent);
			settings::deepwoken::vent_key = read_int(dw_combat_section, "vent_key", settings::deepwoken::vent_key);
			settings::deepwoken::vent_cooldown_ms = read_int(dw_combat_section, "vent_cooldown_ms", settings::deepwoken::vent_cooldown_ms);
			settings::deepwoken::roll_behind = read_bool(dw_combat_section, "roll_behind", settings::deepwoken::roll_behind);
			settings::deepwoken::auto_feint = read_bool(dw_combat_section, "auto_feint", settings::deepwoken::auto_feint);
			settings::deepwoken::feint_chance_percent = read_int(dw_combat_section, "feint_chance_percent", settings::deepwoken::feint_chance_percent);
			settings::deepwoken::feint_delay_ms = read_int(dw_combat_section, "feint_delay_ms", settings::deepwoken::feint_delay_ms);
			settings::deepwoken::feint_cooldown_ms = read_int(dw_combat_section, "feint_cooldown_ms", settings::deepwoken::feint_cooldown_ms);
			settings::deepwoken::auto_assassinate = read_bool(dw_combat_section, "auto_assassinate", settings::deepwoken::auto_assassinate);
			settings::deepwoken::assassinate_key = read_int(dw_combat_section, "assassinate_key", settings::deepwoken::assassinate_key);
			settings::deepwoken::assassinate_range = read_float(dw_combat_section, "assassinate_range", settings::deepwoken::assassinate_range);
			settings::deepwoken::assassinate_require_behind = read_bool(dw_combat_section, "assassinate_require_behind", settings::deepwoken::assassinate_require_behind);
			settings::deepwoken::assassinate_cooldown_ms = read_int(dw_combat_section, "assassinate_cooldown_ms", settings::deepwoken::assassinate_cooldown_ms);
			settings::deepwoken::auto_uppercut = read_bool(dw_combat_section, "auto_uppercut", settings::deepwoken::auto_uppercut);
			settings::deepwoken::uppercut_on_crouch = read_bool(dw_combat_section, "uppercut_on_crouch", settings::deepwoken::uppercut_on_crouch);
			settings::deepwoken::uppercut_key = read_int(dw_combat_section, "uppercut_key", settings::deepwoken::uppercut_key);
			settings::deepwoken::uppercut_range = read_float(dw_combat_section, "uppercut_range", settings::deepwoken::uppercut_range);
			settings::deepwoken::uppercut_delay_ms = read_int(dw_combat_section, "uppercut_delay_ms", settings::deepwoken::uppercut_delay_ms);
			settings::deepwoken::uppercut_cooldown_ms = read_int(dw_combat_section, "uppercut_cooldown_ms", settings::deepwoken::uppercut_cooldown_ms);
			settings::deepwoken::auto_air_counter = read_bool(dw_combat_section, "auto_air_counter", settings::deepwoken::auto_air_counter);
			settings::deepwoken::air_counter_on_ground = read_bool(dw_combat_section, "air_counter_on_ground", settings::deepwoken::air_counter_on_ground);
			settings::deepwoken::air_counter_range = read_float(dw_combat_section, "air_counter_range", settings::deepwoken::air_counter_range);
			settings::deepwoken::air_counter_delay_ms = read_int(dw_combat_section, "air_counter_delay_ms", settings::deepwoken::air_counter_delay_ms);
			settings::deepwoken::air_counter_cooldown_ms = read_int(dw_combat_section, "air_counter_cooldown_ms", settings::deepwoken::air_counter_cooldown_ms);
			settings::deepwoken::roll_cancel = read_bool(dw_combat_section, "roll_cancel", settings::deepwoken::roll_cancel);
			settings::deepwoken::roll_cancel_delay_ms = read_int(dw_combat_section, "roll_cancel_delay_ms", settings::deepwoken::roll_cancel_delay_ms);
			settings::deepwoken::roll_key = read_int(dw_combat_section, "roll_key", settings::deepwoken::roll_key);
			settings::deepwoken::anim_debug = read_bool(dw_combat_section, "anim_debug", settings::deepwoken::anim_debug);
			settings::deepwoken::parry_debug = read_bool(dw_combat_section, "parry_debug", settings::deepwoken::parry_debug);
		}

		if (!dw_farm_section.empty())
		{
			settings::deepwoken::auto_farm = read_bool(dw_farm_section, "auto_farm", settings::deepwoken::auto_farm);
			settings::deepwoken::farm_teleport = read_bool(dw_farm_section, "farm_teleport", settings::deepwoken::farm_teleport);
			settings::deepwoken::farm_range = read_float(dw_farm_section, "farm_range", settings::deepwoken::farm_range);
			settings::deepwoken::farm_offset = read_float(dw_farm_section, "farm_offset", settings::deepwoken::farm_offset);
			settings::deepwoken::farm_interval_ms = read_int(dw_farm_section, "farm_interval_ms", settings::deepwoken::farm_interval_ms);
			settings::deepwoken::auto_loot = read_bool(dw_farm_section, "auto_loot", settings::deepwoken::auto_loot);
			settings::deepwoken::loot_range = read_float(dw_farm_section, "loot_range", settings::deepwoken::loot_range);
			settings::deepwoken::loot_presses = read_int(dw_farm_section, "loot_presses", settings::deepwoken::loot_presses);
			settings::deepwoken::auto_campfire = read_bool(dw_farm_section, "auto_campfire", settings::deepwoken::auto_campfire);
			settings::deepwoken::bring_mobs = read_bool(dw_farm_section, "bring_mobs", settings::deepwoken::bring_mobs);
			settings::deepwoken::bring_range = read_float(dw_farm_section, "bring_range", settings::deepwoken::bring_range);
			settings::deepwoken::bring_distance = read_float(dw_farm_section, "bring_distance", settings::deepwoken::bring_distance);
		}

		if (!dw_visuals_section.empty())
		{
			settings::deepwoken::esp_mobs = read_bool(dw_visuals_section, "esp_mobs", settings::deepwoken::esp_mobs);
			settings::deepwoken::esp_chests = read_bool(dw_visuals_section, "esp_chests", settings::deepwoken::esp_chests);
			settings::deepwoken::esp_campfires = read_bool(dw_visuals_section, "esp_campfires", settings::deepwoken::esp_campfires);
			settings::deepwoken::esp_names = read_bool(dw_visuals_section, "esp_names", settings::deepwoken::esp_names);
			settings::deepwoken::esp_distance = read_bool(dw_visuals_section, "esp_distance", settings::deepwoken::esp_distance);
			settings::deepwoken::esp_health = read_bool(dw_visuals_section, "esp_health", settings::deepwoken::esp_health);
			settings::deepwoken::esp_skeleton = read_bool(dw_visuals_section, "esp_skeleton", settings::deepwoken::esp_skeleton);
			settings::deepwoken::esp_tracers = read_bool(dw_visuals_section, "esp_tracers", settings::deepwoken::esp_tracers);
			settings::deepwoken::esp_max_distance = read_float(dw_visuals_section, "esp_max_distance", settings::deepwoken::esp_max_distance);
			read_color(dw_visuals_section, "mob_color", settings::deepwoken::mob_color);
			read_color(dw_visuals_section, "chest_color", settings::deepwoken::chest_color);
			read_color(dw_visuals_section, "campfire_color", settings::deepwoken::campfire_color);
			read_color(dw_visuals_section, "tracer_color", settings::deepwoken::tracer_color);
			settings::deepwoken::fullbright = read_bool(dw_visuals_section, "fullbright", settings::deepwoken::fullbright);
			settings::deepwoken::fullbright_brightness = read_float(dw_visuals_section, "fullbright_brightness", settings::deepwoken::fullbright_brightness);
			settings::deepwoken::fullbright_ambient = read_float(dw_visuals_section, "fullbright_ambient", settings::deepwoken::fullbright_ambient);
			settings::deepwoken::fov_override = read_bool(dw_visuals_section, "fov_override", settings::deepwoken::fov_override);
			settings::deepwoken::fov_value = read_float(dw_visuals_section, "fov_value", settings::deepwoken::fov_value);
		}

		if (!dw_stealth_section.empty())
		{
			settings::deepwoken::safe_mode = read_bool(dw_stealth_section, "safe_mode", settings::deepwoken::safe_mode);
			settings::deepwoken::input_only = read_bool(dw_stealth_section, "input_only", settings::deepwoken::input_only);
			settings::deepwoken::legit_mode = read_bool(dw_stealth_section, "legit_mode", settings::deepwoken::legit_mode);
			settings::deepwoken::reaction_miss_percent = read_int(dw_stealth_section, "reaction_miss_percent", settings::deepwoken::reaction_miss_percent);
			settings::deepwoken::panic_low_health = read_bool(dw_stealth_section, "panic_low_health", settings::deepwoken::panic_low_health);
			settings::deepwoken::panic_health = read_float(dw_stealth_section, "panic_health", settings::deepwoken::panic_health);
		}

		// One-time safety migration for configs written before Server-Safe Mode
		// existed. Without this, an old `farm_teleport: true` would come back the
		// moment a user disabled Safe Mode later in the session.
		if (dw_stealth_section.find("\"safe_mode\"") == std::string::npos)
		{
			settings::deepwoken::safe_mode = true;
			settings::deepwoken::input_only = true;
			settings::deepwoken::legit_mode = true;
			settings::deepwoken::farm_teleport = false;
			settings::deepwoken::bring_mobs = false;
			settings::deepwoken::spam_parry = false;
			if (settings::deepwoken::attack_interval_ms < 160)
				settings::deepwoken::attack_interval_ms = 160;
			if (settings::deepwoken::reaction_miss_percent < 8)
				settings::deepwoken::reaction_miss_percent = 8;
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

	fs::create_directories("configs\\game");
	fs::create_directories("configs\\external");

	std::string path = "configs\\external\\config.json";
	if (!fs::exists(path))
	{
		nlohmann::json j;
		j["config_version"] = 3;
		j["cheat_name"] = "NIGHTFALL";
		j["autoload_config"] = "";
		j["hide_console"] = true;
		j["offsets_auto_update"] = true;
		j["offsets_provider_url"] = "";
		j["splash_enabled"] = true;
		j["splash_folder"] = "splash";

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

	std::string path = "configs\\external\\config.json";
	std::ifstream f(path);
	if (!f.is_open()) return;

	try
	{
		nlohmann::json j = nlohmann::json::parse(f);
		f.close();

		// v2: the terminal window is hidden automatically after a successful
		// startup. Migrate existing configs that still carry the old default.
		const int config_version = j.value("config_version", 1);
		const bool migrate_console = config_version < 2;
		const bool missing_splash = !j.contains("splash_enabled") || !j.contains("splash_folder");

		if (j.contains("cheat_name") && j["cheat_name"].is_string())
			external_config::cheat_name = j["cheat_name"].get<std::string>();

		if (j.contains("autoload_config") && j["autoload_config"].is_string())
			external_config::autoload_config = j["autoload_config"].get<std::string>();

		if (migrate_console)
			external_config::hide_console = true;
		else if (j.contains("hide_console") && j["hide_console"].is_boolean())
			external_config::hide_console = j["hide_console"].get<bool>();

		if (j.contains("offsets_auto_update") && j["offsets_auto_update"].is_boolean())
			external_config::offsets_auto_update = j["offsets_auto_update"].get<bool>();

		if (j.contains("offsets_provider_url") && j["offsets_provider_url"].is_string())
			external_config::offsets_provider_url = j["offsets_provider_url"].get<std::string>();

		if (j.contains("splash_enabled") && j["splash_enabled"].is_boolean())
			external_config::splash_enabled = j["splash_enabled"].get<bool>();

		if (j.contains("splash_folder") && j["splash_folder"].is_string())
			external_config::splash_folder = j["splash_folder"].get<std::string>();

		if (migrate_console || missing_splash)
			external_config::save();
	}
	catch (...) {}
}

void external_config::save()
{
	ensure();

	std::string path = "configs\\external\\config.json";
	nlohmann::json j;
	j["config_version"] = 3;
	j["cheat_name"] = external_config::cheat_name;
	j["autoload_config"] = external_config::autoload_config;
	j["hide_console"] = external_config::hide_console;
	j["offsets_auto_update"] = external_config::offsets_auto_update;
	j["offsets_provider_url"] = external_config::offsets_provider_url;
	j["splash_enabled"] = external_config::splash_enabled;
	j["splash_folder"] = external_config::splash_folder;

	std::ofstream f(path);
	if (f.is_open())
	{
		f << j.dump(4);
		f.close();
	}
}