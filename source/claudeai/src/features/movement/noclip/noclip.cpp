#include "noclip.h"

#include <game/game.h>
#include <sdk/sdk.h>
#include <memory/memory.h>
#include <Offsets/Offsets.hpp>
#include <settings.h>
#include <menu/keybind/keybind.h>

#include <cstdint>
#include <string>
#include <vector>
#include <thread>
#include <chrono>

namespace
{
	// Deepwoken's client walks the character every Heartbeat and clears
	// CanCollide on every BasePart descendant (including nested parts the
	// generic cache never sees), and restores collisions while K.O when the
	// script's "Collisions While Knocked" toggle is on. Mirror that here:
	// recursive part walk, per-frame flag clearing, saved original flags so
	// turning noclip off or getting knocked puts collision back.

	struct tracked_part_t
	{
		std::uint64_t primitive{ 0 };
		std::uint8_t original_flags{ 0 };
	};

	struct noclip_state_t
	{
		std::uint64_t character{ 0 };
		std::vector<tracked_part_t> parts;
	};

	inline std::uint8_t collide_bit()
	{
		return static_cast<std::uint8_t>(Offsets::PrimitiveFlags::CanCollide);
	}

	void collect_parts(std::uint64_t instance_address, std::vector<std::uint64_t>& out, int depth)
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
				if (cls.find("Part") != std::string::npos)
				{
					const std::uint64_t prim = memory->read<std::uint64_t>(
						child.address + Offsets::BasePart::Primitive);
					if (prim)
						out.push_back(prim);
				}
				// Parts can hold nested parts (accessories/tools); keep walking.
				collect_parts(child.address, out, depth + 1);
			}
			catch (...) {}
		}
	}

	// Adds parts not seen yet; keeps already-tracked primitives and their
	// saved original flags untouched so a mid-session rescan never loses them.
	void scan_parts(noclip_state_t& st, std::uint64_t character)
	{
		if (!character)
			return;

		std::vector<std::uint64_t> primitives;
		try
		{
			collect_parts(character, primitives, 0);
		}
		catch (...)
		{
			return;
		}

		for (std::uint64_t prim : primitives)
		{
			bool known = false;
			for (const tracked_part_t& tp : st.parts)
			{
				if (tp.primitive == prim)
				{
					known = true;
					break;
				}
			}
			if (known)
				continue;

			try
			{
				const std::uint8_t flags = memory->read<std::uint8_t>(prim + Offsets::Primitive::Flags);
				st.parts.push_back({ prim, flags });
			}
			catch (...) {}
		}
	}

	void restore_all(const std::vector<tracked_part_t>& parts)
	{
		for (const tracked_part_t& tp : parts)
		{
			if (!tp.primitive)
				continue;
			try
			{
				memory->write<std::uint8_t>(tp.primitive + Offsets::Primitive::Flags, tp.original_flags);
			}
			catch (...) {}
		}
	}

	void clear_collision_flags(const std::vector<tracked_part_t>& parts)
	{
		for (const tracked_part_t& tp : parts)
		{
			if (!tp.primitive)
				continue;
			try
			{
				std::uint8_t flags = memory->read<std::uint8_t>(tp.primitive + Offsets::Primitive::Flags);
				const std::uint8_t bit = collide_bit();
				if (flags & bit)
				{
					flags &= static_cast<std::uint8_t>(~bit);
					memory->write<std::uint8_t>(tp.primitive + Offsets::Primitive::Flags, flags);
				}
			}
			catch (...) {}
		}
	}

	bool local_is_knocked(std::uint64_t character)
	{
		if (!character)
			return false;
		try
		{
			rbx::instance_t body_effects = rbx::instance_t(character).find_first_child("BodyEffects");
			if (!body_effects.address)
				return false;
			rbx::instance_t ko = body_effects.find_first_child("K.O");
			if (!ko.address || ko.get_class_name() != "BoolValue")
				return false;
			return memory->read<bool>(ko.address + Offsets::Misc::Value);
		}
		catch (...)
		{
			return false;
		}
	}
}

void movement::noclip::run()
{
	keybind::keybind_t noclip_kb{};
	noclip_state_t st{};
	bool active = false;
	auto next_scan = std::chrono::steady_clock::now();

	while (true)
	{
		noclip_kb.key = settings::movement::noclip::keybind;
		if (keybind::consumed_press(noclip_kb))
			settings::movement::noclip::enabled = !settings::movement::noclip::enabled;

		try
		{
			if (!game::datamodel.address)
			{
				if (active)
				{
					restore_all(st.parts);
					active = false;
				}
				if (st.character)
				{
					st.character = 0;
					st.parts.clear();
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(100));
				continue;
			}

			const std::uint64_t character = game::local_character.address;
			const auto now = std::chrono::steady_clock::now();

			if (character != st.character)
			{
				if (active)
					restore_all(st.parts);
				active = false;
				st.character = character;
				st.parts.clear();
				scan_parts(st, character);
				next_scan = now + std::chrono::milliseconds(250);
			}
			else if (now >= next_scan)
			{
				// Pick up parts added after character spawn (accessories, tools).
				scan_parts(st, character);
				next_scan = now + std::chrono::milliseconds(250);
			}

			const bool want = settings::movement::noclip::enabled && character != 0;
			const bool knocked = want
				&& settings::movement::noclip::collisions_while_knocked
				&& local_is_knocked(character);

			if (want && !knocked)
			{
				if (st.parts.empty())
					scan_parts(st, character);
				clear_collision_flags(st.parts);
				active = true;
				std::this_thread::sleep_for(std::chrono::milliseconds(4));
			}
			else
			{
				if (active)
				{
					restore_all(st.parts);
					active = false;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(15));
			}
		}
		catch (...)
		{
			active = false;
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
		}
	}
}
