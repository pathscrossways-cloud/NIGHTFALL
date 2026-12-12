#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <sdk/sdk.h>

// Deepwoken module (external).
//
// Everything in here works from outside the Roblox process:
//   * workspace instances are read through the existing external SDK,
//   * automation is performed with simulated keyboard/mouse input,
//   * teleports are repeated writes to the local HumanoidRootPart primitive.
//
// No code is injected, no Lua is executed and no RemoteEvent/RemoteFunction
// is called.  That is the actual "bypass" posture for Hyperion/Byfron; the
// Deepwoken layer keeps its high-risk actions behind explicit opt-ins.
namespace deepwoken
{
	struct box_t final
	{
		math::vector3 min{};
		math::vector3 max{};
		bool valid{ false };
	};

	struct entity_t final
	{
		static constexpr int k_bone_count = 12;

		rbx::instance_t instance{};
		std::string name{};
		math::vector3 position{};
		math::vector3 facing{};
		box_t bounds{};
		bool facing_valid{ false };
		float distance{ 0.f };
		float health{ 0.f };
		float max_health{ 0.f };
		bool has_humanoid{ false };
		bool knocked{ false };

		// Joint positions for skeleton ESP, filled only while esp_skeleton is on.
		std::array<math::vector3, k_bone_count> bones{};
		std::array<bool, k_bone_count> bone_valid{};
	};

	struct snapshot_t final
	{
		std::vector<entity_t> mobs{};
		std::vector<entity_t> chests{};
		std::vector<entity_t> campfires{};
		math::vector3 local_position{};
		float local_health{ 0.f };
		float local_max_health{ 0.f };
		bool local_valid{ false };
		uint64_t sequence{ 0 };
	};

	// True only while the detected place/game id is Deepwoken.
	bool active();

	// Worker thread: scans Workspace.Live / Workspace.Thrown / Destructibles
	// and runs the enabled automation.
	void run();

	// Foreground overlay pass, called from render_t::render_visuals().
	void render_visuals();

	// Deepwoken Combat-page content (AP breaker + auto assassination),
	// called from Menu::DrawMenu() when the game is Deepwoken.
	void draw_combat_menu();

	// Deepwoken ESP section content, called from Menu::DrawMenu()
	// on the Visuals page when the game is Deepwoken.
	void draw_dw_visuals_menu();

	// Copy of the latest scan (thread-safe).
	snapshot_t snapshot();

	// Name of the currently detected place, for the UI.
	const char* game_label();
}
