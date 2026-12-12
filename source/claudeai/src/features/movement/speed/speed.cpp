#include "speed.h"

#include <game/game.h>
#include <cache/cache.h>
#include <sdk/math/math.h>
#include <sdk/sdk.h>
#include <memory/memory.h>
#include <Offsets/Offsets.hpp>
#include <settings.h>
#include <menu/keybind/keybind.h>

#include <windows.h>
#include <thread>
#include <chrono>

static float g_orig_walkspeed = 16.0f;
static float g_orig_jump_power = 50.0f;
static float g_orig_jump_height = 7.2f;
static bool g_orig_captured = false;

static void speed_hack()
{
	// Snapshot under cache::mtx (cache thread copy-assigns the entity -
	// unordered_map + strings - under that mutex; unlocked find races it).
	rbx::part_t root_part{};
	std::uint64_t humanoid_addr = 0;
	{
		std::lock_guard<std::mutex> lock(cache::mtx);
		if (cache::cached_local_player.instance.address == 0)
			return;

		auto root_it = cache::cached_local_player.parts.find("HumanoidRootPart");
		if (root_it == cache::cached_local_player.parts.end() || root_it->second.address == 0)
			return;

		root_part = root_it->second;
		humanoid_addr = cache::cached_local_player.humanoid.address;
	}

	rbx::primitive_t prim = root_part.get_primitive();
	if (prim.address == 0)
		return;

	if (settings::movement::speedhack::mode == 1)
	{
		// WalkSpeed mode: one write per tick is enough (the old code wrote
		// 25,000x per tick, which starved the loop and felt like lag).
		// JumpPower/JumpHeight are re-asserted at their captured originals
		// every tick so raising the speed slider cannot drag jump height
		// along with it (the reported speed->jump coupling).
		if (humanoid_addr != 0)
		{
			try
			{
				memory->write<float>(humanoid_addr + Offsets::Humanoid::Walkspeed, settings::movement::speedhack::speed);
				memory->write<float>(humanoid_addr + Offsets::Humanoid::WalkspeedCheck, settings::movement::speedhack::speed);
				if (g_orig_captured)
				{
					memory->write<float>(humanoid_addr + Offsets::Humanoid::JumpPower, g_orig_jump_power);
					memory->write<float>(humanoid_addr + Offsets::Humanoid::JumpHeight, g_orig_jump_height);
				}
			}
			catch (...) {}
		}
		// Fall through to the velocity drive below: Deepwoken resets
		// WalkSpeed from server-side stats, so in this mode the property
		// writes alone don't move you — the velocity write is what does.
	}

	// Velocity drive (both modes): ONLY while a movement key is held.
	// No input = no writes, so releasing WASD stops normally instead of
	// sliding forever along the last heading. Direction is the explicit
	// camera basis (matrix3::right() in math.h is negated vs forward(),
	// so don't use it): forward = R*(0,0,-1), right = R*(1,0,0).
	// Vertical velocity is preserved untouched (jump height unaffected).
	const float fwd_in = ((GetAsyncKeyState('W') & 0x8000) ? 1.0f : 0.0f) - ((GetAsyncKeyState('S') & 0x8000) ? 1.0f : 0.0f);
	const float right_in = ((GetAsyncKeyState('D') & 0x8000) ? 1.0f : 0.0f) - ((GetAsyncKeyState('A') & 0x8000) ? 1.0f : 0.0f);
	if (fwd_in == 0.0f && right_in == 0.0f)
		return;
	if (game::camera == 0)
		return;
	math::matrix3 rotation = memory->read<math::matrix3>(game::camera + Offsets::Camera::Rotation);
	const math::vector3 forward = rotation * math::vector3(0.0f, 0.0f, -1.0f);
	const math::vector3 right = rotation * math::vector3(1.0f, 0.0f, 0.0f);
	math::vector3 dir = forward * fwd_in + right * right_in;
	dir.y = 0.0f;
	if (dir.length() <= 0.0f)
		return;
	dir = dir.normalized();

	math::vector3 current_velocity = memory->read<math::vector3>(prim.address + Offsets::Primitive::AssemblyLinearVelocity);

	math::vector3 new_velocity = dir * settings::movement::speedhack::speed;
	new_velocity.y = current_velocity.y;
	try
	{
		memory->write<math::vector3>(prim.address + Offsets::Primitive::AssemblyLinearVelocity, new_velocity);
	}
	catch (...) {}
}

void movement::speed::run()
{
	keybind::keybind_t speedhack_kb{};
	bool speedhack_was_active = false;

	for (;;)
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(1));

		speedhack_kb.key = settings::movement::speedhack::keybind;

		// Toggle bind: one press flips the enabled flag itself (shared
		// with the menu checkbox). Was `enabled && is_active(kb)` (hold
		// required; key==0 meant checkbox alone never worked). Legacy
		// activation_mode field no longer consulted here.
		if (keybind::consumed_press(speedhack_kb))
			settings::movement::speedhack::enabled = !settings::movement::speedhack::enabled;

		bool speedhack_is_active = settings::movement::speedhack::enabled;
		if (speedhack_is_active)
		{
			if (!speedhack_was_active)
			{
				// Capture originals once per activation so deactivation can
				// restore the character exactly (not a hardcoded 16).
				std::uint64_t humanoid_addr = 0;
				{
					std::lock_guard<std::mutex> lock(cache::mtx);
					humanoid_addr = cache::cached_local_player.humanoid.address;
				}
				if (humanoid_addr != 0)
				{
					try
					{
						const float w = memory->read<float>(humanoid_addr + Offsets::Humanoid::Walkspeed);
						const float jp = memory->read<float>(humanoid_addr + Offsets::Humanoid::JumpPower);
						const float jh = memory->read<float>(humanoid_addr + Offsets::Humanoid::JumpHeight);
						if (w > 0.0f && w < 1000.0f) g_orig_walkspeed = w;
						if (jp > 0.0f && jp < 1000.0f) g_orig_jump_power = jp;
						if (jh > 0.0f && jh < 1000.0f) g_orig_jump_height = jh;
						g_orig_captured = true;
					}
					catch (...) {}
				}
			}
			speed_hack();
			speedhack_was_active = true;
		}
		else if (speedhack_was_active)
		{
			// Restore originals (WalkSpeed mode only; Velocity mode never
			// touched these fields).
			if (settings::movement::speedhack::mode == 1)
			{
				std::uint64_t humanoid_addr = 0;
				{
					std::lock_guard<std::mutex> lock(cache::mtx);
					humanoid_addr = cache::cached_local_player.humanoid.address;
				}
				if (humanoid_addr != 0)
				{
					try
					{
						for (int i = 0; i < 20; i++)
						{
							memory->write<float>(humanoid_addr + Offsets::Humanoid::Walkspeed, g_orig_walkspeed);
							memory->write<float>(humanoid_addr + Offsets::Humanoid::WalkspeedCheck, g_orig_walkspeed);
							if (g_orig_captured)
							{
								memory->write<float>(humanoid_addr + Offsets::Humanoid::JumpPower, g_orig_jump_power);
								memory->write<float>(humanoid_addr + Offsets::Humanoid::JumpHeight, g_orig_jump_height);
							}
						}
					}
					catch (...) {}
				}
			}
			speedhack_was_active = false;
			g_orig_captured = false;
		}
	}
}
