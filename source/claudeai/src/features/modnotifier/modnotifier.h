#pragma once
#include <cstdint>

namespace modnotifier
{
	// Watcher thread (spawned from main next to cache::run): polls a locked
	// copy of cache::cached_players, diffs userids against a seen-set, looks
	// up the embedded staff DB (staff_db.h) and, for unknown ids, falls back
	// to one groups-API query per new player. Staff joins are logged to
	// mod-notifier.log next to the exe, beeped, and queued as toasts.
	void run();

	// DB lookup: rank string for a userid, or nullptr when not in the DB.
	// Binary search over the sorted k_staff_db array. Note many entries are
	// rank "Player" (in DB but NOT staff; callers must special-case it).
	const char* lookup_rank(std::uint64_t userid);

	// Draws queued staff-join toasts. Render thread only (render_visuals).
	void draw_toasts();
}
