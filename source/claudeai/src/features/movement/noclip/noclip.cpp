#include "noclip.h"

#include <game/game.h>
#include <cache/cache.h>
#include <sdk/sdk.h>
#include <memory/memory.h>
#include <Offsets/Offsets.hpp>
#include <settings.h>
#include <menu/keybind/keybind.h>

#include <thread>
#include <chrono>
#include <mutex>

void movement::noclip::run()
{
	keybind::keybind_t noclip_kb{}; // toggle bind (new; noclip previously had none)

	while (true)
	{
		// Toggle bind: one press flips the enabled flag itself (shared
		// with the menu checkbox; key==0 leaves checkbox-only control).
		noclip_kb.key = settings::movement::noclip::keybind;
		if (keybind::consumed_press(noclip_kb))
			settings::movement::noclip::enabled = !settings::movement::noclip::enabled;

		try
		{
			if (!game::datamodel.address)
			{
				std::this_thread::sleep_for(std::chrono::milliseconds(100));
				continue;
			}

			cache::entity_t local;
			{
				std::lock_guard<std::mutex> lock(cache::mtx);
				local = cache::cached_local_player;
			}

			if (!local.instance.address)
			{
				std::this_thread::sleep_for(std::chrono::milliseconds(10));
				continue;
			}

			if (settings::movement::noclip::enabled)
			{
				for (const auto& part_pair : local.parts)
				{
					if (!part_pair.second.address)
					{
						continue;
					}

					rbx::part_t part = part_pair.second;
					std::uint64_t primitive_address = memory->read<std::uint64_t>(part.address + Offsets::BasePart::Primitive);
					if (!primitive_address)
					{
						continue;
					}

					try
					{
						std::uint8_t primitive_flags = memory->read<std::uint8_t>(primitive_address + Offsets::Primitive::Flags);
						primitive_flags &= ~0x08;
						memory->write<std::uint8_t>(primitive_address + Offsets::Primitive::Flags, primitive_flags);
					}
					catch (const std::exception& e)
					{
						(void)e;
						continue;
					}
				}
			}

			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		catch (const std::exception& e)
		{
			(void)e;
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
		}
	}
}
