#include "leaderboard.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <deque>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

#include <windows.h>
#include <settings.h>
#include <cache/cache.h>
#include <game/game.h>
#include <memory/memory.h>
#include <Offsets/Offsets.hpp>
#include <sdk/sdk.h>
#include <sdk/math/math.h>

namespace leaderboard
{
	namespace
	{
		struct hitbox_t
		{
			std::string username; // cache entity.name (spectate state key)
			float abs_x = 0.0f;   // GuiBase2D.AbsolutePosition (GUI space)
			float y_top = 0.0f;   // row band in GUI space (midpoints)
			float y_bottom = 0.0f;
		};

		std::vector<hitbox_t> g_hitboxes;
		float g_client_width = 0.0f;
		bool g_logged_first_build = false;
		bool g_prev_lmb = false;

		std::string exe_dir()
		{
			char buffer[MAX_PATH]{};
			const DWORD n = GetModuleFileNameA(nullptr, buffer, static_cast<DWORD>(sizeof(buffer)));
			if (n == 0 || n >= sizeof(buffer))
				return ".";
			std::string path(buffer, n);
			const std::size_t slash = path.find_last_of("\\/");
			return slash == std::string::npos ? "." : path.substr(0, slash);
		}

		// Main-thread only (called from tick), so no locking needed. apb_logf
		// lives in an anonymous namespace in deepwoken.cpp and is gated on the
		// AP-breaker debug flag, so it cannot be reused here.
		void log_line(const std::string& line)
		{
			static const std::string path = exe_dir() + "\\leaderboard-spectate.log";
			std::ofstream f(path, std::ios::app);
			if (f.is_open())
			{
				f << line << "\n";
				f.flush();
			}
		}

		std::string trimmed(const std::string& s)
		{
			std::size_t b = 0, e = s.size();
			while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) ++b;
			while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) --e;
			return s.substr(b, e - b);
		}

		bool text_matches_player(const std::string& raw_text, const cache::entity_t& e)
		{
			const std::string text = trimmed(raw_text);
			if (text.empty())
				return false;
			if (text == e.name || text == e.display_name)
				return true;
			if (!e.name.empty() && text == "@" + e.name)
				return true;
			return false;
		}

		// Bounded subtree walk collecting label instances whose text matches a
		// cached player. Returns matches as (instance, matched username).
		void collect_labels(const rbx::instance_t& root, int max_depth,
			const std::vector<cache::entity_t>& players,
			std::vector<std::pair<rbx::instance_t, std::string>>& out)
		{
			std::deque<std::pair<rbx::instance_t, int>> queue;
			queue.emplace_back(root, 0);
			std::size_t budget = 3000;
			while (!queue.empty() && budget-- > 0)
			{
				auto [inst, depth] = queue.front();
				queue.pop_front();
				if (inst.address == 0)
					continue;

				try
				{
					const std::string cls = inst.get_class_name();
					if (cls == "TextLabel" || cls == "TextButton")
					{
						bool visible = true;
						try { visible = memory->read<std::uint8_t>(inst.address + Offsets::GuiObject::Visible) != 0; } catch (...) {}
						if (visible)
						{
							const std::string text = trimmed(memory->read_string(inst.address + Offsets::GuiObject::Text));
							for (const auto& e : players)
							{
								if (text_matches_player(text, e))
								{
									out.emplace_back(inst, e.name);
									break;
								}
							}
						}
					}
					if (depth < max_depth)
					{
						for (const auto& child : inst.get_children())
							queue.emplace_back(child, depth + 1);
					}
				}
				catch (...) {}
			}
		}

		// BFS (bounded) for a descendant named PlayerList under root.
		rbx::instance_t find_playerlist_container(const rbx::instance_t& root)
		{
			if (root.address == 0)
				return {};
			std::deque<std::pair<rbx::instance_t, int>> queue;
			queue.emplace_back(root, 0);
			std::size_t budget = 1500;
			while (!queue.empty() && budget-- > 0)
			{
				auto [inst, depth] = queue.front();
				queue.pop_front();
				try
				{
					if (depth > 0 && inst.get_name() == "PlayerList")
						return inst;
					if (depth < 4)
					{
						for (const auto& child : inst.get_children())
							queue.emplace_back(child, depth + 1);
					}
				}
				catch (...) {}
			}
			return {};
		}

		// PR script path: local PlayerGui > LeaderboardGui > MainFrame >
		// ScrollingFrame > PlayerFrame (row) > PlayerFrame > Player (label).
		// PR matches players by the first whitespace token of the label text.
		// Live-probe finding: label texts are DISPLAY names, which do not
		// exist in Player instance memory on this client (only usernames
		// do), so text matching only hits players whose display == username.
		// Fallback: when row count == player count, unmatched rows map by
		// creation/join order (rows are appended in join order by the
		// leaderboard script; the cache snapshot preserves the same order).
		bool collect_pr_rows(const std::vector<cache::entity_t>& players,
			std::vector<std::pair<rbx::instance_t, std::string>>& out)
		{
			if (game::local_player.address == 0)
				return false;
			try
			{
				rbx::instance_t gui = game::local_player.find_first_child("PlayerGui");
				if (gui.address == 0)
					gui = game::local_player.find_first_child_by_class("PlayerGui");
				if (gui.address == 0)
					return false;
				rbx::instance_t scroll = gui.find_first_child("LeaderboardGui");
				if (scroll.address == 0)
					return false;
				scroll = scroll.find_first_child("MainFrame");
				if (scroll.address == 0)
					return false;
				scroll = scroll.find_first_child("ScrollingFrame");
				if (scroll.address == 0)
					return false;

				std::vector<rbx::instance_t> all_rows;
				std::vector<char> row_matched;
				for (const rbx::instance_t& row : scroll.get_children())
				{
					if (row.get_name() != "PlayerFrame")
						continue;
					const std::size_t row_idx = all_rows.size();
					all_rows.push_back(row);
					row_matched.push_back(0);

					rbx::instance_t inner = row.find_first_child("PlayerFrame");
					if (inner.address == 0)
						inner = row;
					rbx::instance_t label = inner.find_first_child("Player");
					if (label.address == 0)
						label = inner;
					bool visible = true;
					try { visible = memory->read<std::uint8_t>(label.address + Offsets::GuiObject::Visible) != 0; } catch (...) {}
					if (!visible)
						continue;
					const std::string text = trimmed(memory->read_string(label.address + Offsets::GuiObject::Text));
					if (text.empty())
						continue;
					const std::string first = text.substr(0, text.find(' '));
					for (const auto& e : players)
					{
						if (first == e.name || first == e.display_name || text_matches_player(text, e))
						{
							// Hitbox position comes from the row TextButton (PR semantics:
							// the row itself is the clickable), label only identifies the player.
							out.emplace_back(row, e.name);
							row_matched[row_idx] = 1;
							break;
						}
					}
				}

				if (all_rows.size() == players.size())
				{
					for (std::size_t i = 0; i < all_rows.size(); ++i)
					{
						if (row_matched[i])
							continue;
						const std::string& cand = players[i].name;
						bool used = false;
						for (const auto& m : out)
							if (m.second == cand) { used = true; break; }
						if (!used)
							out.emplace_back(all_rows[i], cand);
					}
				}
			}
			catch (...) { return false; }
			return !out.empty();
		}

		bool client_origin(POINT& origin, float& width, float& height)
		{
			HWND roblox = game::get_roblox_window();
			if (!roblox || !IsWindow(roblox) || !IsWindowVisible(roblox) || IsIconic(roblox))
				return false;
			RECT client{};
			if (!GetClientRect(roblox, &client))
				return false;
			origin = { client.left, client.top };
			if (!ClientToScreen(roblox, &origin))
				return false;
			width = static_cast<float>(client.right - client.left);
			height = static_cast<float>(client.bottom - client.top);
			return width > 0.0f && height > 0.0f;
		}

		void rebuild_hitboxes()
		{
			g_hitboxes.clear();

			std::vector<cache::entity_t> players;
			{
				std::lock_guard<std::mutex> lock(cache::mtx);
				players = cache::cached_players;
			}
			if (players.empty())
				return;

			// Roots: CoreGui (DataModel service; the PlayerList widget lives
			// there) first, then the local player's PlayerGui as a fallback.
			std::vector<rbx::instance_t> roots;
			const char* root_source = "none";
			if (game::datamodel.address != 0)
			{
				rbx::instance_t core_gui = game::datamodel.find_first_child_by_class("CoreGui");
				if (core_gui.address != 0)
				{
					roots.push_back(core_gui);
					root_source = "CoreGui";
				}
			}
			if (game::local_player.address != 0)
			{
				rbx::instance_t player_gui = game::local_player.find_first_child("PlayerGui");
				if (player_gui.address == 0)
					player_gui = game::local_player.find_first_child_by_class("PlayerGui");
				if (player_gui.address != 0)
				{
					roots.push_back(player_gui);
					if (std::string(root_source) == "none")
						root_source = "PlayerGui";
				}
			}

			std::vector<std::pair<rbx::instance_t, std::string>> matches;
			// PR-script path first (exact LeaderboardGui rows); generic
			// whole-tree label walk only as fallback.
			if (!collect_pr_rows(players, matches))
			{
				for (const auto& root : roots)
				{
					rbx::instance_t container = find_playerlist_container(root);
					collect_labels(container.address != 0 ? container : root,
						container.address != 0 ? 8 : 6, players, matches);
					if (!matches.empty())
						break;
				}
			}
			else if (std::string(root_source) == "none")
			{
				root_source = "PlayerGui/LeaderboardGui";
			}
			if (matches.empty())
				return;

			POINT origin{};
			float cw = 0.0f, ch = 0.0f;
			if (!client_origin(origin, cw, ch))
				return;
			g_client_width = cw;

			struct placed_t { std::string username; math::vector2 pos; };
			std::vector<placed_t> placed;
			for (const auto& [inst, username] : matches)
			{
				try
				{
					const math::vector2 pos = memory->read<math::vector2>(inst.address + Offsets::GuiBase2D::AbsolutePosition);
					if (!std::isfinite(pos.x) || !std::isfinite(pos.y))
						continue;
					if (pos.x < -64.0f || pos.y < -64.0f || pos.x > cw + 64.0f || pos.y > ch + 64.0f)
						continue;
					bool dup = false;
					for (const auto& p : placed)
						if (p.username == username) { dup = true; break; }
					if (!dup)
						placed.push_back({ username, pos });
				}
				catch (...) {}
			}
			if (placed.empty())
				return;

			std::sort(placed.begin(), placed.end(),
				[](const placed_t& a, const placed_t& b) { return a.pos.y < b.pos.y; });

			// Row bands from neighbour midpoints (AbsoluteSize offset is 0 /
			// invalid in this build, so height comes from label spacing).
			float gap = 32.0f;
			if (placed.size() > 1)
			{
				std::vector<float> gaps;
				for (std::size_t i = 1; i < placed.size(); ++i)
					gaps.push_back(placed[i].pos.y - placed[i - 1].pos.y);
				std::sort(gaps.begin(), gaps.end());
				gap = gaps[gaps.size() / 2];
				if (gap < 8.0f || gap > 200.0f)
					gap = 32.0f;
			}

			for (std::size_t i = 0; i < placed.size(); ++i)
			{
				hitbox_t hb;
				hb.username = placed[i].username;
				hb.abs_x = placed[i].pos.x;
				hb.y_top = placed[i].pos.y - gap * 0.5f;
				hb.y_bottom = placed[i].pos.y + gap * 0.5f;
				if (i > 0)
					hb.y_top = (placed[i - 1].pos.y + placed[i].pos.y) * 0.5f;
				if (i + 1 < placed.size())
					hb.y_bottom = (placed[i].pos.y + placed[i + 1].pos.y) * 0.5f;
				g_hitboxes.push_back(hb);
			}

			if (!g_logged_first_build)
			{
				g_logged_first_build = true;
				log_line("[leaderboard] hitboxes built source=gui-read root=" + std::string(root_source) +
					" rows=" + std::to_string(g_hitboxes.size()));
			}
		}
	}

	void tick(bool menu_open)
	{
		// Only while the menu is closed (Players window owns spectate when
		// open) and Roblox is the foreground window.
		const bool roblox_focused = GetForegroundWindow() == game::get_roblox_window()
			&& game::get_roblox_window() != nullptr;
		const bool active = !menu_open && roblox_focused;

		static auto next_rebuild = std::chrono::steady_clock::now();
		const auto now = std::chrono::steady_clock::now();
		if (active && now >= next_rebuild)
		{
			next_rebuild = now + std::chrono::milliseconds(250);
			try { rebuild_hitboxes(); } catch (...) { g_hitboxes.clear(); }
		}

		const bool lmb_down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
		const bool lmb_edge = lmb_down && !g_prev_lmb;
		g_prev_lmb = lmb_down;

		if (!active || !lmb_edge || g_hitboxes.empty())
			return;

		POINT origin{};
		float cw = 0.0f, ch = 0.0f;
		if (!client_origin(origin, cw, ch))
			return;

		POINT cursor{};
		if (!GetCursorPos(&cursor))
			return;
		// GUI space == client space for AbsolutePosition (origin at client
		// top-left); convert the screen cursor into GUI space.
		const float gx = static_cast<float>(cursor.x - origin.x);
		const float gy = static_cast<float>(cursor.y - origin.y);

		for (const auto& hb : g_hitboxes)
		{
			// Rows extend from the label to the panel's right edge
			// (AbsoluteSize is unavailable: offset 0x0 in this build).
			if (gx >= hb.abs_x - 6.0f && gx <= cw && gy >= hb.y_top && gy < hb.y_bottom)
			{
				const bool was_spectating = settings::playerlist::is_spectating
					&& settings::playerlist::spectate_target_name == hb.username;
				game::spectate_toggle(hb.username);
				log_line("[leaderboard] click gui=(" + std::to_string(static_cast<int>(gx)) + "," +
					std::to_string(static_cast<int>(gy)) + ") player=" + hb.username +
					(was_spectating ? " action=unspectate" : " action=spectate"));
				break;
			}
		}
		(void)g_client_width;
	}
}
