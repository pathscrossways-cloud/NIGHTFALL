#pragma once

namespace leaderboard
{
	// In-game Roblox leaderboard (PlayerList) spectate. Called every frame
	// from render_t::start_render (main thread). When the menu is closed and
	// Roblox is foreground, builds a row hitbox map from the real GUI tree
	// (CoreGui/PlayerGui PlayerList text labels matched to cached players)
	// refreshed at 4 Hz, and on a left-click rising edge inside a row calls
	// game::spectate_toggle(username) — the same shared state machine the
	// Players window uses. The click is never consumed/blocked.
	void tick(bool menu_open);
}
