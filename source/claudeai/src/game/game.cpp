#include "game.h"
#include <memory/memory.h>
#include <Offsets/Offsets.hpp>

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