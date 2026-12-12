#include <features/stealers/stealers.h>

#include <algorithm>
#include <cctype>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <memory/memory.h>
#include <sdk/sdk.h>

namespace
{
	struct node_info_t
	{
		std::string name;
		std::string cls;
		std::uint64_t address{ 0 };
	};

	// Bounded descendant walk (button-triggered only): depth<=4, <=1500 nodes.
	void walk_descendants(const rbx::instance_t& inst, int depth, std::vector<node_info_t>& out)
	{
		if (depth > 4 || out.size() >= 1500 || inst.address == 0)
			return;
		std::vector<rbx::instance_t> children;
		try { children = inst.get_children(); } catch (...) { return; }
		for (const rbx::instance_t& child : children)
		{
			if (out.size() >= 1500)
				return;
			node_info_t info;
			info.address = child.address;
			try { info.name = child.get_name(); } catch (...) {}
			try { info.cls = child.get_class_name(); } catch (...) {}
			out.push_back(info);
			walk_descendants(child, depth + 1, out);
		}
	}

	// Roblox string properties (MeshId/Texture/Template): try the inline
	// std::string at addr+off first, then the pointed-to heap string
	// (same direct+indirect pattern as meshparser's mesh-id reads).
	std::string read_prop_string(std::uint64_t addr, std::uintptr_t off)
	{
		if (addr == 0)
			return {};
		try
		{
			std::string direct = memory->read_string(addr + off);
			if (!direct.empty())
				return direct;
		}
		catch (...) {}
		try
		{
			const std::uint64_t ptr = memory->read<std::uint64_t>(addr + off);
			if (ptr >= 0x10000)
				return memory->read_string(ptr);
		}
		catch (...) {}
		return {};
	}

	bool contains_ci(const std::string& haystack, const char* needle)
	{
		if (haystack.size() < std::strlen(needle))
			return false;
		std::string h = haystack, n = needle;
		std::transform(h.begin(), h.end(), h.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return h.find(n) != std::string::npos;
	}

	std::string sanitize_filename(const std::string& in)
	{
		std::string out;
		for (const unsigned char c : in)
		{
			out += (std::isalnum(c) || c == '_' || c == '.' || c == '-') ? static_cast<char>(c) : '_';
		}
		return out.empty() ? std::string("unknown") : out;
	}

	// Mesh/texture ids of one MeshPart-like instance (Handle of an Accessory,
	// or any Part descendant). Empty strings when unreadable — never invented.
	void append_part_ids(const rbx::instance_t& part, std::string& out, const char* label)
	{
		const std::string mesh = read_prop_string(part.address, Offsets::MeshPart::MeshId);
		const std::string tex = read_prop_string(part.address, Offsets::MeshPart::Texture);
		out += label;
		out += " MeshId=" + (mesh.empty() ? std::string("(unread)") : mesh);
		out += " Texture=" + (tex.empty() ? std::string("(unread)") : tex);
		out += "\n";
	}
}

namespace stealers
{
	std::string steal_build_report(const cache::entity_t& player)
	{
		std::string out = "NIGHTFALL Build Steal\n";
		out += "Player: " + player.display_name + " (@" + player.name + ")\n";
		out += "Health: " + std::to_string(static_cast<int>(player.health)) + "/" + std::to_string(static_cast<int>(player.max_health))
			+ "  Knocked: " + (player.knocked ? "yes" : "no") + "\n";
		if (!player.tool_name.empty())
			out += "Equipped tool (cache): " + player.tool_name + "\n";
		if (player.armor_value >= 0)
			out += "Armor: " + std::to_string(player.armor_value) + "\n";
		out += "Note: numeric stats/passives/attributes are NOT included — no attribute read path exists in the current offsets spectrum.\n";

		rbx::player_t roblox_player(player.instance.address);
		const rbx::model_instance_t character = roblox_player.get_model_instance();

		// Backpack contents (tools/mantras/resonance items by instance name).
		try
		{
			const rbx::instance_t backpack = roblox_player.find_first_child("Backpack");
			out += "\n[Backpack]\n";
			if (backpack.address == 0)
			{
				out += "(no Backpack found)\n";
			}
			else
			{
				for (const rbx::instance_t& item : backpack.get_children())
				{
					std::string nm, cls;
					try { nm = item.get_name(); } catch (...) {}
					try { cls = item.get_class_name(); } catch (...) {}
					if (nm.rfind("Resonance:", 0) == 0)
						out += "Bell/Resonance: " + nm.substr(10) + "\n";
					out += "- " + nm + " (" + cls + ")";
					if (cls == "Tool")
					{
						const std::string tex = read_prop_string(item.address, Offsets::Tool::TextureId);
						if (!tex.empty())
							out += " TextureId=" + tex;
					}
					out += "\n";
				}
			}
		}
		catch (...) { out += "\n[Backpack]\n(read failed)\n"; }

		// Character items: accessories (mesh/texture ids), clothing templates, equipped tools.
		out += "\n[Character items]\n";
		if (character.address == 0)
		{
			out += "(no character model)\n";
			return out;
		}
		std::vector<node_info_t> nodes;
		walk_descendants(character, 0, nodes);
		for (const node_info_t& n : nodes)
		{
			if (n.cls == "Accessory")
			{
				const rbx::instance_t acc(n.address);
				const rbx::instance_t handle = acc.find_first_child("Handle");
				out += "- Accessory " + n.name;
				if (handle.address != 0)
					append_part_ids(handle, out, "");
				else
					out += " (no Handle)\n";
			}
			else if (n.cls == "Shirt" || n.cls == "Pants")
			{
				out += "- " + n.cls + " " + n.name + " Template=" + read_prop_string(n.address, Offsets::Clothing::Template) + "\n";
			}
			else if (n.cls == "Tool")
			{
				out += "- Tool " + n.name;
				const std::string tex = read_prop_string(n.address, Offsets::Tool::TextureId);
				out += tex.empty() ? std::string("\n") : " TextureId=" + tex + "\n";
			}
		}
		return out;
	}

	std::string steal_hair_report(const cache::entity_t& player)
	{
		std::string out = "NIGHTFALL Hair ID Steal\nPlayer: " + player.display_name + " (@" + player.name + ")\n";
		rbx::player_t roblox_player(player.instance.address);
		const rbx::model_instance_t character = roblox_player.get_model_instance();
		if (character.address == 0)
		{
			out += "(no character model found)\n";
			return out;
		}

		std::vector<node_info_t> nodes;
		walk_descendants(character, 0, nodes);

		std::string hair_section, all_section;
		bool any_hair = false;
		for (const node_info_t& n : nodes)
		{
			if (n.cls != "Accessory")
				continue;
			const rbx::instance_t acc(n.address);
			const rbx::instance_t handle = acc.find_first_child("Handle");
			std::string line = "- " + n.name;
			if (handle.address != 0)
				append_part_ids(handle, line, "");
			else
				line += " (no Handle)\n";
			all_section += line;
			if (contains_ci(n.name, "hair"))
			{
				hair_section += line;
				any_hair = true;
			}
		}

		out += "\n[Hair-like accessories]\n";
		out += any_hair ? hair_section : "(none matched by name — see all accessories below)\n";
		out += "\n[All accessories]\n";
		out += all_section.empty() ? "(none found)\n" : all_section;
		return out;
	}

	bool write_report_file(const std::string& username, const char* kind, const std::string& report)
	{
		try
		{
			std::error_code ec;
			std::filesystem::create_directories("Stealers", ec);
			std::string path;
			if (std::string(kind) == "build")
			{
				// Script-style: Stealers/<Month DD YYYY> <user> Stolen Build.txt
				char date_buf[32]{};
				const std::time_t now = std::time(nullptr);
				std::tm tm{};
				localtime_s(&tm, &now);
				std::strftime(date_buf, sizeof(date_buf), "%B %d %Y", &tm);
				path = "Stealers/" + std::string(date_buf) + " " + sanitize_filename(username) + " Stolen Build.txt";
			}
			else
			{
				path = "Stealers/" + sanitize_filename(username) + "-" + kind + ".txt";
			}
			std::ofstream file(path, std::ios::trunc);
			if (!file)
				return false;
			file << report;
			return static_cast<bool>(file);
		}
		catch (...)
		{
			return false;
		}
	}
}
