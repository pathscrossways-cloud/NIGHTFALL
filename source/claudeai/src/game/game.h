#pragma once
#include <windows.h>
#include <sdk/sdk.h>

namespace game
{
	inline rbx::instance_t datamodel{};
	inline rbx::visualengine_t visengine{};
	inline rbx::instance_t workspace{};
	inline rbx::instance_t players{};
	inline rbx::instance_t local_player{};
	inline rbx::instance_t local_character{};
	inline std::uint64_t camera{};
	inline HWND roblox_window = nullptr;
	inline float window_offset_x = 0.0f;
	inline float window_offset_y = 0.0f;
	inline bool is_phantom_forces = false;
	inline bool is_murder_mystery_2 = false;
	inline bool is_lumber_tycoon_2 = false;
	inline bool is_deepwoken = false;

	HWND get_roblox_window();
	void update_window_offset();

	// Shared leaderboard/Players-window spectate state machine (single
	// implementation used by menu.cpp Players window and the in-game
	// leaderboard click feature; main thread only):
	// - spectate_toggle(username): clicking the current target again
	//   unspectates + restores the original CameraSubject; otherwise
	//   spectates that player, saving the original subject only on the
	//   off->on transition (switching players keeps the original).
	// - spectate_maintain(): per-frame re-apply of CameraSubject to the
	//   target's Head/HumanoidRootPart; auto-unspectates when the target
	//   leaves the cache (or camera is invalid), restoring the original.
	void spectate_toggle(const std::string& username);
	void spectate_maintain();
}