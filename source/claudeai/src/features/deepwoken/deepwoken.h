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
		math::vector3 velocity{};
		math::vector3 facing{};
		math::matrix3 rotation{};
		box_t bounds{};
		bool facing_valid{ false };
		bool rotation_valid{ false };
		bool velocity_valid{ false };
		float distance{ 0.f };
		float health{ 0.f };
		float max_health{ 0.f };
		bool has_humanoid{ false };
		bool knocked{ false };

	};

	struct snapshot_t final
	{
		std::vector<entity_t> mobs{};
		std::vector<entity_t> chests{};
		std::vector<entity_t> campfires{};
		math::vector3 local_position{};
		math::vector3 local_velocity{};
		box_t local_bounds{};
		float local_health{ 0.f };
		float local_max_health{ 0.f };
		bool local_valid{ false };
		bool local_velocity_valid{ false };
		uint64_t sequence{ 0 };
	};

	// True only while the detected place/game id is Deepwoken.
	bool active();

	// Worker thread: scans Workspace.Live / Workspace.Thrown / Destructibles
	// and runs the enabled automation.
	void run();

	// Deepwoken Combat-page content (AP breaker + auto assassination),
	// called from Menu::DrawMenu() when the game is Deepwoken.
	void draw_combat_menu();

	// Render-thread overlay: attack hitboxes from swings caught by the
	// auto-parry observer, plus the local body box. No-op unless
	// settings::deepwoken::ap_debug_hitbox is on.
	void draw_hitbox_overlay();

	// Copy of the latest scan (thread-safe).
	snapshot_t snapshot();

	// Name of the currently detected place, for the UI.
	const char* game_label();
}
