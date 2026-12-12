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

	// Shared per-user base: %LOCALAPPDATA%\NIGHTFALL (SHGetKnownFolderPath,
	// LOCALAPPDATA env fallback, exe dir as last resort). All config paths
	// below derive from it so every exe copy on this PC shares profiles.
	std::string base_dir();
	std::string external_config_path();
	std::string get_config_directory();
	std::string get_config_path(const std::string& name);
	bool ensure_config_directory();
	// One-time silent copy of legacy exe-local configs\ into the shared
	// base (never overwrites). Called from ensure/load paths.
	void migrate_legacy_configs_once();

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
	inline bool offsets_auto_update = true;
	inline std::string offsets_provider_url = "";

	void load();
	void save();
	void ensure();
}
