#pragma once
#include <string>
#include <vector>

namespace config
{
	struct config_info_t
	{
		std::string name;
		std::string path;
	};

	std::string get_config_directory();
	std::string get_config_path(const std::string& name);
	bool ensure_config_directory();

	std::vector<config_info_t> get_config_list();
	bool save_config(const std::string& name);
	bool load_config(const std::string& name);
	bool delete_config(const std::string& name);
	bool config_exists(const std::string& name);
	void open_file_location();
	void reset_to_defaults();
}

namespace external_config
{
	inline std::string cheat_name = "NIGHTFALL";
	inline std::string autoload_config = "";
	inline bool hide_console = true;
	inline bool offsets_auto_update = true;
	inline std::string offsets_provider_url = "https://offsets.imtheo.lol/offsets.json";
	inline bool splash_enabled = true;
	inline std::string splash_folder = "splash";

	void load();
	void save();
	void ensure();
}
