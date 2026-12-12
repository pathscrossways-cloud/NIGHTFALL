#include "game.h"
#include <memory/memory.h>
#include <Offsets/Offsets.hpp>
#include <settings.h>
#include <cache/cache.h>
#include <mutex>
#include <vector>

void game::spectate_toggle(const std::string& username)
{
	if (username.empty())
		return;

	try
	{
		if (settings::playerlist::is_spectating
			&& settings::playerlist::spectate_target_name == username)
		{
			// Clicking the current target again: unspectate + restore.
			if (game::camera != 0 && settings::playerlist::original_camera_subject != 0)
				memory->write<std::uint64_t>(game::camera + Offsets::Camera::CameraSubject,
					settings::playerlist::original_camera_subject);
			settings::playerlist::is_spectating = false;
			settings::playerlist::spectate_target_name.clear();
			settings::playerlist::original_camera_subject = 0;
			return;
		}

		if (game::camera == 0)
			return;

		// Save the original subject only on off->on; switching players
		// keeps the pre-spectate original (Players-window row semantics).
		if (!settings::playerlist::is_spectating)
			settings::playerlist::original_camera_subject =
				memory->read<std::uint64_t>(game::camera + Offsets::Camera::CameraSubject);
		settings::playerlist::spectate_target_name = username;
		settings::playerlist::is_spectating = true;
	}
	catch (...) {}
}

void game::spectate_maintain()
{
	if (!settings::playerlist::is_spectating
		|| settings::playerlist::spectate_target_name.empty())
		return;

	std::vector<cache::entity_t> players;
	{
		std::lock_guard<std::mutex> lock(cache::mtx);
		players = cache::cached_players;
	}

	// Semantics identical to the former inline Players-window block:
	// spec_found is only set while camera is valid, so an invalid
	// camera also auto-unspectates (and clears state).
	bool spec_found = false;
	if (game::camera != 0)
	{
		for (const auto& e : players)
		{
			if (e.name != settings::playerlist::spectate_target_name)
				continue;

			spec_found = true;
			auto hi = e.parts.find("Head");
			if (hi == e.parts.end() || !hi->second.address)
				hi = e.parts.find("HumanoidRootPart");
			if (hi != e.parts.end() && hi->second.address)
			{
				try { memory->write<std::uint64_t>(game::camera + Offsets::Camera::CameraSubject, hi->second.address); } catch (...) {}
			}
			break;
		}
	}

	if (!spec_found)
	{
		if (game::camera != 0 && settings::playerlist::original_camera_subject != 0)
		{
			try { memory->write<std::uint64_t>(game::camera + Offsets::Camera::CameraSubject, settings::playerlist::original_camera_subject); } catch (...) {}
		}
		settings::playerlist::is_spectating = false;
		settings::playerlist::spectate_target_name.clear();
		settings::playerlist::original_camera_subject = 0;
	}
}

HWND game::get_roblox_window()
{
	if (game::roblox_window && IsWindow(game::roblox_window)
		&& (IsWindowVisible(game::roblox_window) || IsIconic(game::roblox_window)))
	{
		return game::roblox_window;
	}
	game::roblox_window = nullptr;

	// The Roblox game window uses the "WINDOWSCLIENT" class. Fall back to
	// the title and finally to a process scan, but always prefer a visible
	// top-level window so we never target a hidden helper window.
	HWND hwnd = FindWindowA("WINDOWSCLIENT", nullptr);
	if (hwnd && !IsWindowVisible(hwnd) && !IsIconic(hwnd))
		hwnd = nullptr;
	if (hwnd == nullptr)
	{
		hwnd = FindWindowA(nullptr, "Roblox");
		if (hwnd && !IsWindowVisible(hwnd) && !IsIconic(hwnd))
			hwnd = nullptr;
	}
	if (hwnd == nullptr)
	{
		EnumWindows([](HWND candidate, LPARAM lParam) -> BOOL
			{
				if (!IsWindowVisible(candidate) || GetWindow(candidate, GW_OWNER) != nullptr)
					return TRUE;

				DWORD process_id = 0;
				GetWindowThreadProcessId(candidate, &process_id);
				if (process_id == memory->get_process_id())
				{
					*reinterpret_cast<HWND*>(lParam) = candidate;
					return FALSE;
				}
				return TRUE;
			}, reinterpret_cast<LPARAM>(&hwnd));
	}

	if (hwnd)
	{
		game::roblox_window = hwnd;
	}

	return hwnd;
}

void game::update_window_offset()
{
	HWND roblox_window = game::get_roblox_window();
	if (roblox_window)
	{
		RECT client_rect{};
		POINT client_pos{};
		if (GetClientRect(roblox_window, &client_rect))
		{
			client_pos.x = client_rect.left;
			client_pos.y = client_rect.top;
			ClientToScreen(roblox_window, &client_pos);
			game::window_offset_x = (float)client_pos.x;
			game::window_offset_y = (float)client_pos.y;
		}
	}
	else
	{
		game::window_offset_x = 0.0f;
		game::window_offset_y = 0.0f;
	}
}