#include "noclip.h"

#include <game/game.h>
#include <sdk/sdk.h>
#include <sdk/math/math.h>
#include <memory/memory.h>
#include <Offsets/Offsets.hpp>
#include <settings.h>
#include <menu/keybind/keybind.h>

#include <windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// Deepwoken-style noclip plus a diagnostics lab:
//   * Noclip proper mirrors the client scripts: walk the character's BasePart
//     descendants, clear PrimitiveFlags::CanCollide every ~4 ms (Heartbeat),
//     restore saved originals on disable and optionally restore while K.O.
//   * The debug lab observes what Deepwoken does to that state (flag resets,
//     snap-backs, speed above the ~300 studs/s ClientPhysics threshold,
//     controller/sensor layout) and exposes opt-in experiments (stealth
//     CanQuery/CanTouch flags, nearby world-part collision clearing, direct
//     ControllerManager.ActiveController swap) so a working bypass can be
//     found in-game without guessing.

namespace
{
	// ---------- logging ----------------------------------------------------

	std::string build_log_path()
	{
		char path[MAX_PATH]{};
		const DWORD len = GetModuleFileNameA(nullptr, path, MAX_PATH);
		std::string full = "nightfall-noclip-debug.log";
		if (len > 0 && len < MAX_PATH)
		{
			std::string exe(path, len);
			const std::size_t slash = exe.find_last_of("\\/");
			if (slash != std::string::npos)
				full = exe.substr(0, slash + 1) + full;
		}
		return full;
	}

	std::string g_log_path = build_log_path();

	std::uint64_t now_ms()
	{
		using namespace std::chrono;
		return static_cast<std::uint64_t>(
			duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
	}

	std::FILE* log_file()
	{
		static std::FILE* file = []() -> std::FILE* {
			return _fsopen(g_log_path.c_str(), "a", _SH_DENYNO);
		}();
		return file;
	}

	void dbg_log(const char* fmt, ...)
	{
		if (!settings::movement::noclip::debug)
			return;
		std::FILE* file = log_file();
		if (!file)
			return;
		std::fprintf(file, "%llu NOCLIP ",
			static_cast<unsigned long long>(GetTickCount64()));
		va_list args;
		va_start(args, fmt);
		std::vfprintf(file, fmt, args);
		va_end(args);
		std::fprintf(file, "\n");
		std::fflush(file);
	}

	void dbg_log_throttled(const std::string& key, std::uint64_t interval_ms, const char* fmt, ...)
	{
		if (!settings::movement::noclip::debug)
			return;
		static std::unordered_map<std::string, std::uint64_t> last;
		const std::uint64_t now = now_ms();
		const auto it = last.find(key);
		if (it != last.end() && now - it->second < interval_ms)
			return;
		last[key] = now;

		std::FILE* file = log_file();
		if (!file)
			return;
		std::fprintf(file, "%llu NOCLIP ",
			static_cast<unsigned long long>(GetTickCount64()));
		va_list args;
		va_start(args, fmt);
		std::vfprintf(file, fmt, args);
		va_end(args);
		std::fprintf(file, "\n");
		std::fflush(file);
	}

	// ---------- shared debug snapshot ---------------------------------------

	std::mutex g_dbg_mtx;
	movement::noclip::debug_state_t g_dbg{};
	std::atomic<bool> g_reset_requested{ false };
	std::atomic<bool> g_dump_requested{ false };

	// ---------- part tracking -----------------------------------------------

	inline std::uint8_t collide_bit()
	{
		return static_cast<std::uint8_t>(Offsets::PrimitiveFlags::CanCollide);
	}

	inline std::uint8_t query_touch_mask()
	{
		return static_cast<std::uint8_t>(
			static_cast<std::uint8_t>(Offsets::PrimitiveFlags::CanQuery) |
			static_cast<std::uint8_t>(Offsets::PrimitiveFlags::CanTouch));
	}

	bool is_base_part_class(const std::string& cls)
	{
		if (cls.find("Part") != std::string::npos)
			return true;
		return cls == "Seat" || cls == "VehicleSeat" || cls == "SpawnLocation" ||
			cls == "UnionOperation" || cls == "IntersectOperation" || cls == "NegateOperation";
	}

	struct part_ref_t
	{
		std::uint64_t primitive{ 0 };
		std::string name{};
	};

	struct tracked_part_t
	{
		std::uint64_t primitive{ 0 };
		std::uint8_t original_flags{ 0 };
		std::uint8_t active_mask{ 0 }; // original bits we are allowed to clear
		bool cleared{ false };
		std::string name{};
	};

	struct tracked_world_t
	{
		std::uint64_t primitive{ 0 };
		std::uint8_t original_flags{ 0 };
		bool cleared{ false };
	};

	struct ctrl_state_t
	{
		std::uint64_t character{ 0 };
		std::uint64_t manager{ 0 };
		std::uint64_t air{ 0 };
		std::uint64_t ground{ 0 };
		std::uint64_t sensor{ 0 };
		std::uint32_t matches{ 0 };
		std::uint32_t offset{ 0 };
		std::uint64_t current{ 0 };
		bool forced{ false };
		std::uint64_t saved_original{ 0 };
		std::uint64_t scanned_ms{ 0 };
		std::uint64_t last_log_signature{ 0 };
	};

	struct counters_t
	{
		std::uint64_t clears{ 0 };
		std::uint64_t resets{ 0 };
		std::uint64_t verify_fails{ 0 };
		std::uint64_t world_clears{ 0 };
		std::uint32_t world_resets{ 0 };
		std::uint64_t world_visits{ 0 };
		std::uint64_t snapbacks{ 0 };
		std::uint64_t fast_ticks{ 0 };
		std::uint32_t controller_writes{ 0 };
		std::uint32_t controller_write_fails{ 0 };
		float max_speed{ 0.f };
		// rate sampling
		std::uint64_t rate_ms{ 0 };
		std::uint64_t rate_clears_start{ 0 };
		std::uint64_t rate_resets_start{ 0 };
		std::uint32_t clears_per_sec{ 0 };
		std::uint32_t resets_per_sec{ 0 };
	};

	void collect_parts_recursive(std::uint64_t instance_address, std::vector<part_ref_t>& out, int depth)
	{
		if (!instance_address || depth > 4 || out.size() >= 512)
			return;

		std::vector<rbx::instance_t> children;
		try
		{
			children = rbx::instance_t(instance_address).get_children();
		}
		catch (...)
		{
			return;
		}

		for (const rbx::instance_t& child : children)
		{
			if (!child.address)
				continue;
			try
			{
				const std::string cls = child.get_class_name();
				if (is_base_part_class(cls))
				{
					const std::uint64_t prim = memory->read<std::uint64_t>(
						child.address + Offsets::BasePart::Primitive);
					if (prim)
					{
						std::string name;
						try { name = child.get_name(); } catch (...) {}
						out.push_back({ prim, std::move(name) });
					}
				}
				// Parts can hold nested parts (accessories/tools); keep walking.
				collect_parts_recursive(child.address, out, depth + 1);
			}
			catch (...) {}
		}
	}

	// Adds parts not seen yet; keeps already-tracked primitives and their
	// saved original flags untouched so a mid-session rescan never loses them.
	void scan_character_parts(std::vector<tracked_part_t>& parts, std::uint64_t character, int& added)
	{
		added = 0;
		if (!character)
			return;

		std::vector<part_ref_t> refs;
		try
		{
			collect_parts_recursive(character, refs, 0);
		}
		catch (...)
		{
			return;
		}

		const std::uint8_t cbit = collide_bit();
		const std::uint8_t base_mask = static_cast<std::uint8_t>(
			cbit | (settings::movement::noclip::debug_stealth_flags ? query_touch_mask() : 0));
		for (const part_ref_t& ref : refs)
		{
			bool known = false;
			for (tracked_part_t& tp : parts)
			{
				if (tp.primitive == ref.primitive)
				{
					// Stealth toggle may have changed since this part was first seen.
					tp.active_mask = static_cast<std::uint8_t>(tp.original_flags & base_mask);
					known = true;
					break;
				}
			}
			if (known)
				continue;

			try
			{
				const std::uint8_t flags = memory->read<std::uint8_t>(ref.primitive + Offsets::Primitive::Flags);
				tracked_part_t tp{};
				tp.primitive = ref.primitive;
				tp.original_flags = flags;
				tp.active_mask = static_cast<std::uint8_t>(flags & base_mask);
				tp.cleared = false;
				tp.name = ref.name;
				parts.push_back(std::move(tp));
				++added;
			}
			catch (...) {}
		}
	}

	void restore_parts(std::vector<tracked_part_t>& parts)
	{
		for (tracked_part_t& tp : parts)
		{
			if (!tp.primitive || !tp.cleared)
				continue;
			try
			{
				memory->write<std::uint8_t>(tp.primitive + Offsets::Primitive::Flags, tp.original_flags);
			}
			catch (...) {}
			tp.cleared = false;
		}
	}

	// Clears the active mask on every tracked part, detects when the game put a
	// cleared bit back, verifies the write, and accumulates diagnostics.
	void clear_parts(std::vector<tracked_part_t>& parts, std::uint8_t clear_mask, counters_t& c,
		std::uint32_t& parts_collide_set, std::uint32_t& parts_orig_collide)
	{
		parts_collide_set = 0;
		parts_orig_collide = 0;
		const std::uint8_t cbit = collide_bit();

		for (tracked_part_t& tp : parts)
		{
			if (!tp.primitive)
				continue;
			try
			{
				const std::uint8_t flags = memory->read<std::uint8_t>(tp.primitive + Offsets::Primitive::Flags);
				if (flags & cbit)
					++parts_collide_set;
				if (tp.original_flags & cbit)
					++parts_orig_collide;

				const std::uint8_t wanted = static_cast<std::uint8_t>(tp.active_mask & clear_mask);
				if (wanted == 0)
					continue;

				if (tp.cleared && (flags & wanted) != 0)
				{
					++c.resets;
					dbg_log_throttled("flagreset", 250,
						"FLAGRESET part=%s prim=0x%llx flags=0x%02x orig=0x%02x active=0x%02x resets_total=%llu",
						tp.name.c_str(),
						static_cast<unsigned long long>(tp.primitive),
						static_cast<unsigned>(flags),
						static_cast<unsigned>(tp.original_flags),
						static_cast<unsigned>(wanted),
						static_cast<unsigned long long>(c.resets));
				}

				if ((flags & wanted) != 0)
				{
					const std::uint8_t next = static_cast<std::uint8_t>(flags & static_cast<std::uint8_t>(~wanted));
					memory->write<std::uint8_t>(tp.primitive + Offsets::Primitive::Flags, next);
					++c.clears;
					const std::uint8_t readback = memory->read<std::uint8_t>(tp.primitive + Offsets::Primitive::Flags);
					if ((readback & wanted) != 0)
					{
						++c.verify_fails;
						dbg_log_throttled("verifyfail", 500,
							"WRITEFAIL part=%s prim=0x%llx wrote=0x%02x read=0x%02x fails=%llu",
							tp.name.c_str(),
							static_cast<unsigned long long>(tp.primitive),
							static_cast<unsigned>(next),
							static_cast<unsigned>(readback),
							static_cast<unsigned long long>(c.verify_fails));
					}
				}
				tp.cleared = true;
			}
			catch (...) {}
		}
	}

	// Bounded workspace walk: finds BaseParts whose primitive origin is within
	// radius of center. Skips the local character subtree and excluded prims.
	void collect_world_parts(std::uint64_t root, std::uint64_t skip_root,
		const math::vector3& center, float radius,
		const std::unordered_set<std::uint64_t>& excluded,
		std::vector<std::uint64_t>& out, std::uint64_t& visits)
	{
		out.clear();
		visits = 0;
		if (!root)
			return;

		struct node_t { std::uint64_t address; int depth; };
		std::vector<node_t> stack;
		stack.push_back({ root, 0 });

		const float radius_sq = radius * radius;
		while (!stack.empty() && visits < 4000 && out.size() < 512)
		{
			const node_t node = stack.back();
			stack.pop_back();
			++visits;

			std::vector<rbx::instance_t> children;
			try
			{
				children = rbx::instance_t(node.address).get_children();
			}
			catch (...)
			{
				continue;
			}

			for (const rbx::instance_t& child : children)
			{
				if (!child.address || child.address == skip_root)
					continue;
				try
				{
					const std::string cls = child.get_class_name();
					if (is_base_part_class(cls))
					{
						const std::uint64_t prim = memory->read<std::uint64_t>(
							child.address + Offsets::BasePart::Primitive);
						if (prim && excluded.find(prim) == excluded.end())
						{
							const math::vector3 pos = memory->read<math::vector3>(
								prim + Offsets::Primitive::Position);
							const float dx = pos.x - center.x;
							const float dy = pos.y - center.y;
							const float dz = pos.z - center.z;
							if (dx * dx + dy * dy + dz * dz <= radius_sq)
								out.push_back(prim);
						}
					}
					if (node.depth < 4)
						stack.push_back({ child.address, node.depth + 1 });
				}
				catch (...) {}
			}
		}
	}

	void rescan_world_parts(std::vector<tracked_world_t>& world, std::uint64_t workspace,
		std::uint64_t local_character, const math::vector3& center, float radius,
		const std::vector<tracked_part_t>& character_parts, std::uint32_t& tracked_count,
		std::uint64_t& visits)
	{
		std::unordered_set<std::uint64_t> excluded;
		excluded.reserve(character_parts.size() * 2 + 8);
		for (const tracked_part_t& tp : character_parts)
			excluded.insert(tp.primitive);

		std::vector<std::uint64_t> candidates;
		collect_world_parts(workspace, local_character, center, radius, excluded, candidates, visits);

		std::unordered_set<std::uint64_t> candidate_set(candidates.begin(), candidates.end());
		std::unordered_set<std::uint64_t> known;
		known.reserve(world.size() * 2 + 8);
		for (const tracked_world_t& w : world)
			known.insert(w.primitive);

		for (std::uint64_t prim : candidates)
		{
			if (known.find(prim) != known.end())
				continue;
			try
			{
				const std::uint8_t flags = memory->read<std::uint8_t>(prim + Offsets::Primitive::Flags);
				world.push_back({ prim, flags, false });
			}
			catch (...) {}
		}

		// Drop parts that left the radius or despawned: restore their originals.
		for (auto it = world.begin(); it != world.end();)
		{
			if (candidate_set.find(it->primitive) == candidate_set.end())
			{
				if (it->cleared)
				{
					try { memory->write<std::uint8_t>(it->primitive + Offsets::Primitive::Flags, it->original_flags); }
					catch (...) {}
				}
				it = world.erase(it);
			}
			else
			{
				++it;
			}
		}
		tracked_count = static_cast<std::uint32_t>(world.size());
	}

	void restore_world_parts(std::vector<tracked_world_t>& world)
	{
		for (tracked_world_t& w : world)
		{
			if (!w.primitive || !w.cleared)
				continue;
			try
			{
				memory->write<std::uint8_t>(w.primitive + Offsets::Primitive::Flags, w.original_flags);
			}
			catch (...) {}
			w.cleared = false;
		}
	}

	void clear_world_parts(std::vector<tracked_world_t>& world, counters_t& c)
	{
		const std::uint8_t cbit = collide_bit();
		for (tracked_world_t& w : world)
		{
			if (!w.primitive || (w.original_flags & cbit) == 0)
				continue;
			try
			{
				const std::uint8_t flags = memory->read<std::uint8_t>(w.primitive + Offsets::Primitive::Flags);
				if (w.cleared && (flags & cbit))
				{
					++c.world_resets;
					dbg_log_throttled("worldreset", 500, "WORLDRESET prim=0x%llx flags=0x%02x resets=%u",
						static_cast<unsigned long long>(w.primitive), static_cast<unsigned>(flags), c.world_resets);
				}
				if (flags & cbit)
				{
					memory->write<std::uint8_t>(w.primitive + Offsets::Primitive::Flags,
						static_cast<std::uint8_t>(flags & static_cast<std::uint8_t>(~cbit)));
					++c.world_clears;
				}
				w.cleared = true;
			}
			catch (...) {}
		}
	}

	// ---------- Deepwoken controller / sensor diagnostics -------------------

	std::uint64_t find_child_by_name(std::uint64_t parent, const char* name)
	{
		if (!parent)
			return 0;
		try
		{
			return rbx::instance_t(parent).find_first_child(name).address;
		}
		catch (...)
		{
			return 0;
		}
	}

	void scan_controller(ctrl_state_t& ctrl, std::uint64_t character, bool force_rescan)
	{
		if (!character)
		{
			ctrl = ctrl_state_t{};
			return;
		}

		const std::uint64_t now = now_ms();
		if (!force_rescan && ctrl.character == character && ctrl.scanned_ms != 0 && now - ctrl.scanned_ms < 1000)
			return;

		const std::uint64_t old_manager = ctrl.manager;
		const std::uint32_t old_offset = ctrl.offset;

		ctrl.character = character;
		ctrl.manager = find_child_by_name(character, "ControllerManager");
		ctrl.air = 0;
		ctrl.ground = 0;
		ctrl.sensor = 0;
		ctrl.matches = 0;
		ctrl.offset = 0;
		ctrl.current = 0;

		if (!ctrl.manager)
		{
			if (old_manager != 0)
				dbg_log("CONTROLLER missing character=0x%llx", static_cast<unsigned long long>(character));
			ctrl.scanned_ms = now;
			return;
		}

		try
		{
			for (const rbx::instance_t& child : rbx::instance_t(ctrl.manager).get_children())
			{
				if (!child.address)
					continue;
				const std::string name = child.get_name();
				if (name == "AirController")
					ctrl.air = child.address;
				else if (name == "GroundController")
					ctrl.ground = child.address;
			}
			ctrl.sensor = find_child_by_name(ctrl.manager, "GroundSensor");
			if (!ctrl.sensor)
			{
				const std::uint64_t root = find_child_by_name(character, "HumanoidRootPart");
				ctrl.sensor = find_child_by_name(root, "GroundSensor");
			}
			if (!ctrl.sensor)
				ctrl.sensor = find_child_by_name(character, "GroundSensor");
		}
		catch (...) {}

		// Discover ActiveController: the slot in ControllerManager that holds
		// the current GroundController (or AirController while airborne).
		std::uint32_t ground_match = 0;
		std::uint32_t air_match = 0;
		std::uint32_t any_match = 0;
		for (std::uint32_t off = 0x40; off <= 0x300; off += 8)
		{
			try
			{
				const std::uint64_t value = memory->read<std::uint64_t>(ctrl.manager + off);
				if (!value || (value != ctrl.ground && value != ctrl.air))
					continue;
				++ctrl.matches;
				if (value == ctrl.ground && (ground_match == 0 || (ground_match < 0x80 && off >= 0x80)))
					ground_match = off;
				if (value == ctrl.air && (air_match == 0 || (air_match < 0x80 && off >= 0x80)))
					air_match = off;
				if (any_match == 0 || (any_match < 0x80 && off >= 0x80))
					any_match = off;
			}
			catch (...) {}
		}
		if (ground_match)
			ctrl.offset = ground_match;
		else if (air_match)
			ctrl.offset = air_match;
		else
			ctrl.offset = any_match;

		if (ctrl.offset)
		{
			try { ctrl.current = memory->read<std::uint64_t>(ctrl.manager + ctrl.offset); }
			catch (...) { ctrl.current = 0; }
		}

		const std::uint64_t signature = ctrl.manager ^ (static_cast<std::uint64_t>(ctrl.offset) << 32) ^ ctrl.matches;
		if (signature != ctrl.last_log_signature || old_manager != ctrl.manager || old_offset != ctrl.offset)
		{
			ctrl.last_log_signature = signature;
			dbg_log("CONTROLLER manager=0x%llx air=0x%llx ground=0x%llx sensor=0x%llx matches=%u offset=0x%x current=0x%llx",
				static_cast<unsigned long long>(ctrl.manager),
				static_cast<unsigned long long>(ctrl.air),
				static_cast<unsigned long long>(ctrl.ground),
				static_cast<unsigned long long>(ctrl.sensor),
				ctrl.matches, ctrl.offset,
				static_cast<unsigned long long>(ctrl.current));
		}
		ctrl.scanned_ms = now;
	}

	bool apply_controller_experiment(ctrl_state_t& ctrl, bool allow, counters_t& c)
	{
		if (!ctrl.manager || !ctrl.offset)
			return false;

		const int mode = settings::movement::noclip::controller_mode; // 0 off, 1 air, 2 ground
		if (!allow || mode == 0)
		{
			if (ctrl.forced && ctrl.saved_original)
			{
				try
				{
					memory->write<std::uint64_t>(ctrl.manager + ctrl.offset, ctrl.saved_original);
					const std::uint64_t readback = memory->read<std::uint64_t>(ctrl.manager + ctrl.offset);
					dbg_log("CTRLRESTORE offset=0x%x to=0x%llx readback=0x%llx",
						ctrl.offset, static_cast<unsigned long long>(ctrl.saved_original),
						static_cast<unsigned long long>(readback));
				}
				catch (...) {}
				ctrl.forced = false;
				ctrl.saved_original = 0;
			}
			return ctrl.forced;
		}

		const std::uint64_t desired = (mode == 1) ? ctrl.air : ctrl.ground;
		if (!desired)
			return ctrl.forced;

		if (!ctrl.forced)
		{
			try { ctrl.saved_original = memory->read<std::uint64_t>(ctrl.manager + ctrl.offset); }
			catch (...) { ctrl.saved_original = 0; }
			ctrl.forced = true;
		}

		try
		{
			const std::uint64_t current = memory->read<std::uint64_t>(ctrl.manager + ctrl.offset);
			ctrl.current = current;
			if (current != desired)
			{
				memory->write<std::uint64_t>(ctrl.manager + ctrl.offset, desired);
				++c.controller_writes;
				const std::uint64_t readback = memory->read<std::uint64_t>(ctrl.manager + ctrl.offset);
				ctrl.current = readback;
				dbg_log_throttled("ctrlwrite", 120,
					"CTRLWRITE offset=0x%x was=0x%llx to=0x%llx readback=0x%llx writes=%u",
					ctrl.offset, static_cast<unsigned long long>(current),
					static_cast<unsigned long long>(desired),
					static_cast<unsigned long long>(readback), c.controller_writes);
				if (readback != desired)
				{
					++c.controller_write_fails;
					dbg_log_throttled("ctrlwritefail", 500,
						"CTRLWRITEFAIL offset=0x%x readback=0x%llx desired=0x%llx fails=%u",
						ctrl.offset, static_cast<unsigned long long>(readback),
						static_cast<unsigned long long>(desired), c.controller_write_fails);
				}
			}
		}
		catch (...) {}
		return ctrl.forced;
	}

	// ---------- misc --------------------------------------------------------

	bool local_is_knocked(std::uint64_t character)
	{
		if (!character)
			return false;
		try
		{
			const rbx::instance_t body_effects = rbx::instance_t(character).find_first_child("BodyEffects");
			if (!body_effects.address)
				return false;
			const rbx::instance_t ko = body_effects.find_first_child("K.O");
			if (!ko.address || ko.get_class_name() != "BoolValue")
				return false;
			return memory->read<bool>(ko.address + Offsets::Misc::Value);
		}
		catch (...)
		{
			return false;
		}
	}

	// Camera-relative WASD/Space/Ctrl position bypass. The physics controller
	// blocks walking into walls even with PrimitiveFlags::CanCollide cleared
	// (live log: velocity 9.9 studs/s into a wall, position delta 0.03), so
	// this moves the root primitive directly: zero gravity, zero linear
	// velocity, position advanced by the camera-rotated input vector.
	struct bypass_keys_t
	{
		bool any{ false };
		math::vector3 dir{};
	};

	bypass_keys_t read_bypass_keys()
	{
		bypass_keys_t keys{};
		if (GetAsyncKeyState('W') & 0x8000) { keys.dir.z -= 1.0f; keys.any = true; }
		if (GetAsyncKeyState('S') & 0x8000) { keys.dir.z += 1.0f; keys.any = true; }
		if (GetAsyncKeyState('A') & 0x8000) { keys.dir.x -= 1.0f; keys.any = true; }
		if (GetAsyncKeyState('D') & 0x8000) { keys.dir.x += 1.0f; keys.any = true; }
		if (GetAsyncKeyState(VK_SPACE) & 0x8000) { keys.dir.y += 1.0f; keys.any = true; }
		if (GetAsyncKeyState(VK_LCONTROL) & 0x8000) { keys.dir.y -= 1.0f; keys.any = true; }
		return keys;
	}

	struct bypass_diag_t
	{
		math::vector3 dir{};
		math::vector3 wrote{};
		math::vector3 readback{};
		bool cam{ false };
	};

	// Anchors the root primitive while the bypass is active: an anchored
	// physics body is not integrated by Bullet, so raw Primitive::Position
	// writes survive the step instead of being overwritten from the solver
	// state (live log: forced AirController + position writes, root stayed
	// pinned). Original flags are restored when the bypass turns off.
	std::uint8_t anchor_bit()
	{
		return static_cast<std::uint8_t>(Offsets::PrimitiveFlags::Anchored);
	}

	bypass_diag_t apply_position_bypass(std::uint64_t root_prim, float dt,
		float speed, const math::vector3& current_pos)
	{
		bypass_diag_t diag{};
		if (!root_prim)
			return diag;
		bypass_keys_t keys = read_bypass_keys();
		math::vector3 next = current_pos;
		if (keys.any && game::camera != 0)
		{
			diag.cam = true;
			math::vector3 dir = keys.dir.normalized();
			try
			{
				const math::matrix3 rotation = memory->read<math::matrix3>(game::camera + Offsets::Camera::Rotation);
				dir = rotation * dir;
			}
			catch (...) {}
			diag.dir = dir;
			const float clamped_speed = (std::clamp)(speed, 4.f, 400.f);
			const float step = clamped_speed * dt;
			next.x += dir.x * step;
			next.y += dir.y * step;
			next.z += dir.z * step;
		}
		diag.wrote = next;
		try
		{
			memory->write<math::vector3>(root_prim + Offsets::Primitive::Position, next);
			memory->write<math::vector3>(root_prim + Offsets::Primitive::AssemblyLinearVelocity, math::vector3{ 0.f, 0.f, 0.f });
			diag.readback = memory->read<math::vector3>(root_prim + Offsets::Primitive::Position);
		}
		catch (...) {}
		return diag;
	}

	void publish_snapshot(const movement::noclip::debug_state_t& snapshot)
	{
		std::lock_guard<std::mutex> lock(g_dbg_mtx);
		g_dbg = snapshot;
	}

	void write_heartbeat(const movement::noclip::debug_state_t& s, const char* tag)
	{
		dbg_log("%s active=%d knocked=%d character=0x%llx parts=%u collide_set=%u orig_collide=%u clears=%llu resets=%llu clears_s=%u resets_s=%u verify_fails=%llu "
			"pos=(%.2f,%.2f,%.2f) vel=(%.2f,%.2f,%.2f) speed=%.1f max_speed=%.1f fast_ticks=%llu snapbacks=%llu "
			"humanoid_state=%u state_id=%u platformstand=%d hip=%.2f walkspeed=%.1f health=%.1f "
			"world_parts=%u world_clears=%llu world_resets=%u world_visits=%llu "
			"ctrl_mgr=0x%llx air=0x%llx ground=0x%llx sensor=0x%llx ctrl_matches=%u ctrl_off=0x%x ctrl_val=0x%llx ctrl_forced=%d ctrl_writes=%u ctrl_fails=%u",
			tag,
			s.active ? 1 : 0, s.knocked ? 1 : 0,
			static_cast<unsigned long long>(s.character),
			s.tracked_parts, s.parts_collide_set, s.parts_original_collide,
			static_cast<unsigned long long>(s.clears_total),
			static_cast<unsigned long long>(s.resets_total),
			s.clears_per_sec, s.resets_per_sec,
			static_cast<unsigned long long>(s.verify_fails),
			s.pos_x, s.pos_y, s.pos_z, s.vel_x, s.vel_y, s.vel_z, s.speed, s.max_speed,
			static_cast<unsigned long long>(s.fast_ticks),
			static_cast<unsigned long long>(s.snapbacks),
			static_cast<unsigned>(s.humanoid_state), static_cast<unsigned>(s.humanoid_state_id),
			s.platform_stand ? 1 : 0, s.hip_height, s.walkspeed, s.health,
			s.world_tracked, static_cast<unsigned long long>(s.world_clears), s.world_resets,
			static_cast<unsigned long long>(s.world_scan_visits),
			static_cast<unsigned long long>(s.controller_manager),
			static_cast<unsigned long long>(s.air_controller),
			static_cast<unsigned long long>(s.ground_controller),
			static_cast<unsigned long long>(s.ground_sensor),
			s.controller_matches, s.controller_offset,
			static_cast<unsigned long long>(s.controller_value),
			s.controller_forced ? 1 : 0, s.controller_writes, s.controller_write_fails);
	}
}

movement::noclip::debug_state_t movement::noclip::debug_state()
{
	std::lock_guard<std::mutex> lock(g_dbg_mtx);
	return g_dbg;
}

void movement::noclip::debug_reset_counters()
{
	g_reset_requested.store(true);
}

void movement::noclip::debug_dump_now()
{
	g_dump_requested.store(true);
}

std::string movement::noclip::debug_log_path()
{
	return g_log_path;
}

void movement::noclip::run()
{
	keybind::keybind_t noclip_kb{};
	std::vector<tracked_part_t> parts;
	std::vector<tracked_world_t> world_parts;
	counters_t counters{};
	ctrl_state_t ctrl{};

	std::uint64_t character_id = 0;
	bool active = false;
	bool world_active = false;
	bool knocked = false;
	std::uint64_t next_scan_ms = 0;
	std::uint64_t next_world_scan_ms = 0;
	std::uint64_t next_trace_ms = 0;
	std::uint64_t last_bypass_ms = 0;
	bool bypass_gravity_zeroed = false;
	bool bypass_was_moving = false;
	std::uint64_t bypass_anchored_prim = 0;
	std::uint8_t bypass_anchored_orig_flags = 0;
	bool bypass_anchored = false;
	auto restore_bypass_anchor = [&]() {
		if (!bypass_anchored_prim)
			return;
		try
		{
			memory->write<std::uint8_t>(
				bypass_anchored_prim + Offsets::Primitive::Flags,
				bypass_anchored_orig_flags);
			dbg_log("BYPASS anchor=0 prim=0x%llx flags=0x%02x",
				static_cast<unsigned long long>(bypass_anchored_prim),
				static_cast<unsigned>(bypass_anchored_orig_flags));
		}
		catch (...) {}
		bypass_anchored_prim = 0;
		bypass_anchored_orig_flags = 0;
		bypass_anchored = false;
	};

	// Root motion tracking for snap-back detection.
	bool have_prev_motion = false;
	math::vector3 prev_pos{};
	math::vector3 prev_vel{};
	std::uint64_t prev_motion_ms = 0;

	debug_state_t snap{};

	while (true)
	{
		noclip_kb.key = settings::movement::noclip::keybind;
		if (keybind::consumed_press(noclip_kb))
			settings::movement::noclip::enabled = !settings::movement::noclip::enabled;

		if (g_reset_requested.exchange(false))
		{
			counters = counters_t{};
			have_prev_motion = false;
			dbg_log("MARKER counters_reset");
		}
		const bool dump_now = g_dump_requested.exchange(false);

		try
		{
			const std::uint64_t datamodel = game::datamodel.address;
			if (!datamodel || !game::local_character.address)
			{
				if (active)
				{
					restore_parts(parts);
					active = false;
				}
				if (world_active || !world_parts.empty())
				{
					restore_world_parts(world_parts);
					world_parts.clear();
					world_active = false;
				}
				if (ctrl.forced || ctrl.manager)
					apply_controller_experiment(ctrl, false, counters);
				if (character_id != 0)
				{
					dbg_log("CHARACTER gone old=0x%llx", static_cast<unsigned long long>(character_id));
					character_id = 0;
				}
				parts.clear();
				ctrl = ctrl_state_t{};
				have_prev_motion = false;

				snap = debug_state_t{};
				snap.noclip_enabled = settings::movement::noclip::enabled;
				snap.clears_total = counters.clears;
				snap.resets_total = counters.resets;
				snap.verify_fails = counters.verify_fails;
				snap.world_clears = counters.world_clears;
				snap.world_resets = counters.world_resets;
				snap.snapbacks = counters.snapbacks;
				snap.fast_ticks = counters.fast_ticks;
				snap.max_speed = counters.max_speed;
				snap.controller_writes = counters.controller_writes;
				snap.controller_write_fails = counters.controller_write_fails;
				snap.sample_ms = now_ms();
				publish_snapshot(snap);
				std::this_thread::sleep_for(std::chrono::milliseconds(100));
				continue;
			}

			const std::uint64_t character = game::local_character.address;
			const std::uint64_t now = now_ms();

			if (character != character_id)
			{
				if (active)
					restore_parts(parts);
				if (!world_parts.empty())
				{
					restore_world_parts(world_parts);
					world_parts.clear();
				}
				active = false;
				world_active = false;
				have_prev_motion = false;

				ctrl = ctrl_state_t{}; // old controller addresses belong to the previous character
				character_id = character;
				parts.clear();
				int added = 0;
				scan_character_parts(parts, character, added);
				next_scan_ms = now + 300;
				next_world_scan_ms = now;
				dbg_log("CHARACTER 0x%llx parts=%zu", static_cast<unsigned long long>(character), parts.size());
				if (settings::movement::noclip::debug)
				{
					for (const tracked_part_t& tp : parts)
					{
						dbg_log("PART name=%s prim=0x%llx flags=0x%02x orig_collide=%d",
							tp.name.c_str(), static_cast<unsigned long long>(tp.primitive),
							static_cast<unsigned>(tp.original_flags),
							(tp.original_flags & collide_bit()) ? 1 : 0);
					}
				}
			}
			else if (now >= next_scan_ms)
			{
				// Pick up parts added after character spawn (accessories, tools).
				int added = 0;
				scan_character_parts(parts, character, added);
				if (added > 0)
					dbg_log("PARTSCAN added=%d total=%zu", added, parts.size());
				next_scan_ms = now + 300;
			}

			// --- root / humanoid sampling ----------------------------------
			math::vector3 root_pos{};
			math::vector3 root_vel{};
			bool have_root = false;
			std::uint64_t root_part = 0;
			std::uint64_t root_prim = 0;
			try
			{
				root_part = find_child_by_name(character, "HumanoidRootPart");
				if (root_part)
				{
					root_prim = memory->read<std::uint64_t>(root_part + Offsets::BasePart::Primitive);
					if (root_prim)
					{
						root_pos = memory->read<math::vector3>(root_prim + Offsets::Primitive::Position);
						root_vel = memory->read<math::vector3>(root_prim + Offsets::Primitive::AssemblyLinearVelocity);
						have_root = true;
					}
				}
			}
			catch (...) {}

			const float speed = have_root ? root_vel.length() : 0.f;
			if (have_root && speed > counters.max_speed)
				counters.max_speed = speed;

			const bool want = settings::movement::noclip::enabled && character != 0;
			const bool is_knocked = want && settings::movement::noclip::collisions_while_knocked
				&& local_is_knocked(character);
			if (is_knocked != knocked)
			{
				knocked = is_knocked;
				dbg_log("KNOCK knocked=%d", knocked ? 1 : 0);
			}
			const bool effective = want && !is_knocked;

			// --- noclip core ------------------------------------------------
			std::uint32_t parts_collide_set = 0;
			std::uint32_t parts_orig_collide = 0;
			if (effective)
			{
				if (parts.empty())
				{
					int added = 0;
					scan_character_parts(parts, character, added);
				}
				std::uint8_t mask = collide_bit();
				if (settings::movement::noclip::debug_stealth_flags)
					mask = static_cast<std::uint8_t>(mask | query_touch_mask());
				clear_parts(parts, mask, counters, parts_collide_set, parts_orig_collide);
				if (!active)
				{
					active = true;
					dbg_log("MODE active=1 tracked=%zu stealth=%d world=%d ctrl_mode=%d move_mode=%d move_speed=%.1f",
						parts.size(), settings::movement::noclip::debug_stealth_flags ? 1 : 0,
						settings::movement::noclip::debug_world_parts ? 1 : 0,
						settings::movement::noclip::controller_mode,
						settings::movement::noclip::move_mode, settings::movement::noclip::move_speed);
				}
			}
			else
			{
				if (active)
				{
					restore_parts(parts);
					active = false;
					dbg_log("MODE active=0 knocked=%d", is_knocked ? 1 : 0);
				}
				// Refresh counts for the panel without writing anything.
				for (const tracked_part_t& tp : parts)
				{
					if (!tp.primitive)
						continue;
					try
					{
						const std::uint8_t flags = memory->read<std::uint8_t>(tp.primitive + Offsets::Primitive::Flags);
						if (flags & collide_bit())
							++parts_collide_set;
						if (tp.original_flags & collide_bit())
							++parts_orig_collide;
					}
					catch (...) {}
				}
			}

			// --- position bypass (works with or without flag parity) -------
			const bool bypass_wanted = effective && settings::movement::noclip::move_mode == 1 && have_root;
			if (bypass_wanted)
			{
				if (!bypass_gravity_zeroed)
				{
					try { rbx::humanoid_t::write_gravity(0.0f); } catch (...) {}
					bypass_gravity_zeroed = true;
					last_bypass_ms = now;
					bypass_was_moving = false;
					dbg_log("BYPASS mode=position speed=%.1f gravity=0", settings::movement::noclip::move_speed);
				}
				// Pin the root body so the physics solver cannot overwrite
				// the position we write this tick.
				try
				{
					const std::uint8_t rf = memory->read<std::uint8_t>(
						root_prim + Offsets::Primitive::Flags);
					if (bypass_anchored_prim != root_prim)
					{
						restore_bypass_anchor();
						bypass_anchored_prim = root_prim;
						bypass_anchored_orig_flags = rf;
					}
					if (!(rf & anchor_bit()))
					{
						const std::uint8_t next_rf =
							static_cast<std::uint8_t>(rf | anchor_bit());
						memory->write<std::uint8_t>(
							root_prim + Offsets::Primitive::Flags, next_rf);
						const std::uint8_t rb = memory->read<std::uint8_t>(
							root_prim + Offsets::Primitive::Flags);
						bypass_anchored = (rb & anchor_bit()) != 0;
						dbg_log("BYPASS anchor=1 prim=0x%llx flags=0x%02x->0x%02x readback=0x%02x",
							static_cast<unsigned long long>(root_prim),
							static_cast<unsigned>(rf), static_cast<unsigned>(next_rf),
							static_cast<unsigned>(rb));
					}
				}
				catch (...) {}
				const float dt = (last_bypass_ms != 0 && now > last_bypass_ms)
					? (std::min)(0.05f, static_cast<float>(now - last_bypass_ms) / 1000.f)
					: 0.004f;
				last_bypass_ms = now;
				const bypass_diag_t bd = apply_position_bypass(
					root_prim, dt, settings::movement::noclip::move_speed, root_pos);
				const bool moving_now = read_bypass_keys().any;
				if (moving_now != bypass_was_moving)
				{
					bypass_was_moving = moving_now;
					dbg_log_throttled("bypassmove", 100, "BYPASS moving=%d", moving_now ? 1 : 0);
				}
				dbg_log_throttled("bypassdiag", 150,
					"BYPASSDIAG cam=%d dir=(%.2f,%.2f,%.2f) wrote=(%.2f,%.2f,%.2f) readback=(%.2f,%.2f,%.2f) anchored=%d",
					bd.cam ? 1 : 0, bd.dir.x, bd.dir.y, bd.dir.z,
					bd.wrote.x, bd.wrote.y, bd.wrote.z,
					bd.readback.x, bd.readback.y, bd.readback.z,
					bypass_anchored ? 1 : 0);
			}
			else
			{
				if (bypass_gravity_zeroed || bypass_anchored_prim)
				{
					restore_bypass_anchor();
					try { rbx::humanoid_t::write_gravity(196.2f); } catch (...) {}
					bypass_gravity_zeroed = false;
					bypass_was_moving = false;
					dbg_log("BYPASS off gravity=196.2");
				}
			}

			// --- world-part experiment --------------------------------------
			if (settings::movement::noclip::debug_world_parts && effective && have_root)
			{
				const float radius = (std::clamp)(settings::movement::noclip::debug_world_radius, 4.f, 160.f);
				if (!world_active || now >= next_world_scan_ms)
				{
					std::uint32_t tracked = 0;
					rescan_world_parts(world_parts, game::workspace.address, character, root_pos, radius,
						parts, tracked, counters.world_visits);
					next_world_scan_ms = now + 250;
					if (!world_active)
					{
						world_active = true;
						dbg_log("WORLDMODE on tracked=%u radius=%.0f visits=%llu",
							tracked, radius, static_cast<unsigned long long>(counters.world_visits));
					}
				}
				clear_world_parts(world_parts, counters);
			}
			else if (world_active || !world_parts.empty())
			{
				restore_world_parts(world_parts);
				world_parts.clear();
				world_active = false;
				dbg_log("WORLDMODE off");
			}

			// --- controller experiment --------------------------------------
			scan_controller(ctrl, character, false);
			const int ctrl_mode = settings::movement::noclip::controller_mode;
			const bool ctrl_allow = ctrl_mode != 0
				&& (effective || (settings::movement::flyhack::enabled && ctrl_mode == 1));
			apply_controller_experiment(ctrl, ctrl_allow, counters);

			// --- motion diagnostics -----------------------------------------
			if (have_root)
			{
				if (have_prev_motion)
				{
					const std::uint64_t dt_ms = now - prev_motion_ms;
					if (dt_ms >= 1 && dt_ms <= 250)
					{
						const float dt = static_cast<float>(dt_ms) / 1000.f;
						const math::vector3 delta = root_pos - prev_pos;
						const float moved = delta.length();
						const float prev_speed = prev_vel.length();
						if (prev_speed > 300.f)
							++counters.fast_ticks;

						// Expected distance from the previous velocity sample.
						const float expected = prev_speed * dt;
						const bool reversed = (moved > 0.05f && prev_speed > 5.f) &&
							(delta.dot(prev_vel) < -0.05f * moved * prev_speed);
						const bool stalled_fast = active && prev_speed > 80.f && expected > 0.5f && moved < expected * 0.12f;
						if (effective && (reversed || stalled_fast))
						{
							++counters.snapbacks;
							dbg_log_throttled("snapback", 150,
								"SNAPBACK reversed=%d stalled=%d prev_speed=%.1f speed=%.1f dt_ms=%llu moved=%.2f expected=%.2f prev=(%.2f,%.2f,%.2f) now=(%.2f,%.2f,%.2f) count=%llu",
								reversed ? 1 : 0, stalled_fast ? 1 : 0, prev_speed, speed,
								static_cast<unsigned long long>(dt_ms), moved, expected,
								prev_pos.x, prev_pos.y, prev_pos.z, root_pos.x, root_pos.y, root_pos.z,
								static_cast<unsigned long long>(counters.snapbacks));
						}
					}
				}
				prev_pos = root_pos;
				prev_vel = root_vel;
				prev_motion_ms = now;
				have_prev_motion = true;
			}
			else
			{
				have_prev_motion = false;
			}

			// --- humanoid diagnostics ---------------------------------------
			std::uint8_t humanoid_state = 0;
			std::uint16_t humanoid_state_id = 0;
			bool platform_stand = false;
			float hip_height = 0.f;
			float walkspeed = 0.f;
			float health = 0.f;
			std::uint64_t humanoid = 0;
			try
			{
				humanoid = find_child_by_name(character, "Humanoid");
				if (humanoid)
				{
					humanoid_state = memory->read<std::uint8_t>(humanoid + Offsets::Humanoid::HumanoidState);
					humanoid_state_id = memory->read<std::uint16_t>(humanoid + Offsets::Humanoid::HumanoidStateID);
					platform_stand = memory->read<bool>(humanoid + Offsets::Humanoid::PlatformStand);
					hip_height = memory->read<float>(humanoid + Offsets::Humanoid::HipHeight);
					walkspeed = memory->read<float>(humanoid + Offsets::Humanoid::Walkspeed);
					health = memory->read<float>(humanoid + Offsets::Humanoid::Health);
				}
			}
			catch (...) {}

			// --- per-second rates -------------------------------------------
			if (counters.rate_ms == 0)
			{
				counters.rate_ms = now;
				counters.rate_clears_start = counters.clears;
				counters.rate_resets_start = counters.resets;
			}
			else if (now - counters.rate_ms >= 1000)
			{
				const std::uint64_t elapsed = now - counters.rate_ms;
				counters.clears_per_sec = static_cast<std::uint32_t>(
					(counters.clears - counters.rate_clears_start) * 1000 / elapsed);
				counters.resets_per_sec = static_cast<std::uint32_t>(
					(counters.resets - counters.rate_resets_start) * 1000 / elapsed);
				counters.rate_ms = now;
				counters.rate_clears_start = counters.clears;
				counters.rate_resets_start = counters.resets;
			}

			// --- snapshot ----------------------------------------------------
			snap = debug_state_t{};
			snap.character_valid = character != 0;
			snap.noclip_enabled = settings::movement::noclip::enabled;
			snap.active = active;
			snap.knocked = is_knocked;
			snap.character = character;
			snap.root_part = root_part;
			snap.root_primitive = root_prim;
			snap.humanoid = humanoid;
			snap.tracked_parts = static_cast<std::uint32_t>(parts.size());
			snap.parts_collide_set = parts_collide_set;
			snap.parts_original_collide = parts_orig_collide;
			snap.clears_per_sec = counters.clears_per_sec;
			snap.resets_per_sec = counters.resets_per_sec;
			snap.clears_total = counters.clears;
			snap.resets_total = counters.resets;
			snap.verify_fails = counters.verify_fails;
			if (have_root)
			{
				snap.pos_x = root_pos.x; snap.pos_y = root_pos.y; snap.pos_z = root_pos.z;
				snap.vel_x = root_vel.x; snap.vel_y = root_vel.y; snap.vel_z = root_vel.z;
				snap.speed = speed;
			}
			snap.max_speed = counters.max_speed;
			snap.snapbacks = counters.snapbacks;
			snap.fast_ticks = counters.fast_ticks;
			snap.world_tracked = static_cast<std::uint32_t>(world_parts.size());
			snap.world_clears = counters.world_clears;
			snap.world_resets = counters.world_resets;
			snap.world_scan_visits = counters.world_visits;
			snap.controller_manager = ctrl.manager;
			snap.air_controller = ctrl.air;
			snap.ground_controller = ctrl.ground;
			snap.ground_sensor = ctrl.sensor;
			snap.controller_matches = ctrl.matches;
			snap.controller_offset = ctrl.offset;
			snap.controller_value = ctrl.current;
			snap.controller_writes = counters.controller_writes;
			snap.controller_write_fails = counters.controller_write_fails;
			snap.controller_forced = ctrl.forced;
			snap.humanoid_state = humanoid_state;
			snap.humanoid_state_id = humanoid_state_id;
			snap.platform_stand = platform_stand;
			snap.hip_height = hip_height;
			snap.walkspeed = walkspeed;
			snap.health = health;
			snap.sample_ms = now;
			publish_snapshot(snap);

			// --- debug log heartbeat ----------------------------------------
			if (settings::movement::noclip::debug)
			{
				const std::uint64_t interval = static_cast<std::uint64_t>(
					(std::clamp)(settings::movement::noclip::debug_trace_ms, 50, 5000));
				if (dump_now || next_trace_ms == 0 || now >= next_trace_ms)
				{
					write_heartbeat(snap, dump_now ? "DUMP" : "STATE");
					next_trace_ms = now + interval;
				}
			}
			else if (dump_now)
			{
				write_heartbeat(snap, "DUMP");
			}
			if (effective)
				std::this_thread::sleep_for(std::chrono::milliseconds(4));
			else
				std::this_thread::sleep_for(std::chrono::milliseconds(15));
		}
		catch (...)
		{
			if (active)
			{
				restore_parts(parts);
				active = false;
			}
			if (!world_parts.empty())
			{
				restore_world_parts(world_parts);
				world_parts.clear();
				world_active = false;
			}
			restore_bypass_anchor();
			if (bypass_gravity_zeroed)
			{
				try { rbx::humanoid_t::write_gravity(196.2f); } catch (...) {}
				bypass_gravity_zeroed = false;
				bypass_was_moving = false;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
		}
	}
}
