#include "modnotifier.h"
#include "staff_db.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include <windows.h>
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")

#include <imgui/imgui.h>
#include "../../ext/json/json.hpp"

#include <settings.h>
#include <cache/cache.h>

namespace modnotifier
{
	namespace
	{
		struct toast_t
		{
			std::string name;
			std::string rank;
			std::uint64_t userid = 0;
			std::chrono::steady_clock::time_point expires{};
		};

		std::mutex g_toast_mutex;
		std::deque<toast_t> g_toasts;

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

		// Append one line to mod-notifier.log next to the exe; capped at
		// ~1 MiB (truncated on the next write once exceeded), flushed per line.
		void log_line(const std::string& line)
		{
			static const std::string path = exe_dir() + "\\mod-notifier.log";
			static std::mutex mutex;
			std::lock_guard<std::mutex> lock(mutex);
			std::error_code ec;
			const auto size = std::filesystem::file_size(path, ec);
			std::ofstream f;
			if (!ec && size > 1024 * 1024)
				f.open(path, std::ios::trunc);
			else
				f.open(path, std::ios::app);
			if (f.is_open())
			{
				f << line << "\n";
				f.flush();
			}
		}

		void queue_toast(const std::string& name, const std::string& rank, std::uint64_t userid)
		{
			std::lock_guard<std::mutex> lock(g_toast_mutex);
			g_toasts.push_back(toast_t{ name, rank, userid,
				std::chrono::steady_clock::now() + std::chrono::seconds(8) });
			while (g_toasts.size() > 5)
				g_toasts.pop_front();
		}

		struct http_handle_t
		{
			HINTERNET v = nullptr;
			http_handle_t() = default;
			explicit http_handle_t(HINTERNET h) : v(h) {}
			~http_handle_t() { if (v) WinHttpCloseHandle(v); }
			http_handle_t(const http_handle_t&) = delete;
			http_handle_t& operator=(const http_handle_t&) = delete;
		};

		// ApCentral PlayerScanning.getStaffRank equivalent (group 5212858,
		// role.rank > 0 -> role.name), via WinHTTP like OffsetUpdater.
		// Returns true when a staff role was found (rank_out set). Sets
		// rate_limited on HTTP 429 so the caller can back off (ApCentral
		// uses a 30 s cooldown; we use 60 s).
		bool query_staff_group(std::uint64_t userid, std::string& rank_out, bool& rate_limited)
		{
			rate_limited = false;
			const std::wstring path = L"/v2/users/" + std::to_wstring(userid) +
				L"/groups/roles?includeLocked=true";

			http_handle_t session(WinHttpOpen(L"NIGHTFALL/1.1 modnotifier",
				WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
			if (!session.v) return false;
			WinHttpSetTimeouts(session.v, 5000, 5000, 10000, 10000);

			http_handle_t connect(WinHttpConnect(session.v, L"groups.roblox.com",
				INTERNET_DEFAULT_HTTPS_PORT, 0));
			if (!connect.v) return false;

			http_handle_t request(WinHttpOpenRequest(connect.v, L"GET", path.c_str(), nullptr,
				WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
			if (!request.v) return false;

			DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
			WinHttpSetOption(request.v, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));

			if (!WinHttpSendRequest(request.v, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
				WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
				!WinHttpReceiveResponse(request.v, nullptr))
				return false;

			DWORD status = 0;
			DWORD status_size = sizeof(status);
			WinHttpQueryHeaders(request.v, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
				WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size, WINHTTP_NO_HEADER_INDEX);
			if (status == 429) { rate_limited = true; return false; }
			if (status != 200) return false;

			std::string body;
			char buf[4096];
			DWORD read = 0;
			while (WinHttpReadData(request.v, buf, sizeof(buf), &read) && read > 0)
				body.append(buf, read);
			if (body.empty() || body.size() > 1024 * 1024)
				return false;

			try
			{
				const auto j = nlohmann::json::parse(body);
				if (!j.contains("data") || !j["data"].is_array())
					return false;
				for (const auto& entry : j["data"])
				{
					if (!entry.contains("group") || !entry["group"].contains("id"))
						continue;
					if (entry["group"]["id"].get<std::uint64_t>() != 5212858ULL)
						continue;
					if (!entry.contains("role") || !entry["role"].contains("rank") ||
						!entry["role"].contains("name"))
						continue;
					if (entry["role"]["rank"].get<int>() <= 0)
						continue;
					rank_out = entry["role"]["name"].get<std::string>();
					return true;
				}
			}
			catch (...) {}
			return false;
		}

		std::string key_for(const cache::entity_t& e)
		{
			if (e.userid != 0)
				return "u" + std::to_string(e.userid);
			return "n" + e.name; // PF path has no Player object / userid
		}
	}

	const char* lookup_rank(std::uint64_t userid)
	{
		if (userid == 0)
			return nullptr;
		std::size_t lo = 0, hi = k_staff_db_size;
		while (lo < hi)
		{
			const std::size_t mid = lo + (hi - lo) / 2;
			if (k_staff_db[mid].userid < userid)
				lo = mid + 1;
			else
				hi = mid;
		}
		if (lo < k_staff_db_size && k_staff_db[lo].userid == userid)
			return k_staff_db[lo].rank;
		return nullptr;
	}

	void run()
	{
		std::unordered_set<std::string> seen;
		bool seeded = false;
		auto api_cooldown_until = std::chrono::steady_clock::time_point{};

		for (;;)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(500));

			std::vector<cache::entity_t> players;
			cache::entity_t local{};
			{
				std::lock_guard<std::mutex> lock(cache::mtx);
				players = cache::cached_players;
				local = cache::cached_local_player;
			}
			if (players.empty() && local.instance.address == 0)
				continue;

			if (!seeded)
			{
				// First snapshot after startup: populate seen WITHOUT
				// notifying (players already in server are not "joins").
				for (const auto& e : players)
					seen.insert(key_for(e));
				seeded = true;
				const char* local_rank = lookup_rank(local.userid);
				log_line("[modnotifier] watcher seeded seen=" + std::to_string(seen.size()) +
					" local=" + local.name +
					" userid=" + std::to_string(local.userid) +
					" db_rank=" + (local_rank ? local_rank : "notfound"));
				continue;
			}

			for (const auto& e : players)
			{
				if (!seen.insert(key_for(e)).second)
					continue; // already seen

				if (!settings::modnotifier::enabled)
					continue; // track only; enabling later must not spam-spew current lobby

				const char* db_rank = lookup_rank(e.userid);
				if (db_rank && std::string(db_rank) != "Player")
				{
					log_line("[modnotifier] STAFF join name=" + e.name +
						" userid=" + std::to_string(e.userid) +
						" rank=" + db_rank + " source=db");
					queue_toast(e.name, db_rank, e.userid);
					MessageBeep(MB_ICONEXCLAMATION);
					continue;
				}

				if (db_rank)
				{
					log_line("[modnotifier] join name=" + e.name +
						" userid=" + std::to_string(e.userid) + " rank=Player source=db");
					continue;
				}

				// Unknown userid: one groups-API query per new player
				// (watcher thread only; cache thread never blocks on HTTP).
				std::string api_rank;
				bool rate_limited = false;
				bool is_staff = false;
				if (e.userid != 0 && std::chrono::steady_clock::now() >= api_cooldown_until)
				{
					is_staff = query_staff_group(e.userid, api_rank, rate_limited);
					if (rate_limited)
						api_cooldown_until = std::chrono::steady_clock::now() + std::chrono::seconds(60);
				}

				if (is_staff)
				{
					log_line("[modnotifier] STAFF join name=" + e.name +
						" userid=" + std::to_string(e.userid) +
						" rank=" + api_rank + " source=groups-api");
					queue_toast(e.name, api_rank, e.userid);
					MessageBeep(MB_ICONEXCLAMATION);
				}
				else
				{
					log_line("[modnotifier] join name=" + e.name +
						" userid=" + std::to_string(e.userid) +
						" rank=notfound source=none" +
						(rate_limited ? " (http-429-cooldown)" : ""));
				}
			}
		}
	}

	void draw_toasts()
	{
		std::vector<toast_t> live;
		{
			std::lock_guard<std::mutex> lock(g_toast_mutex);
			const auto now = std::chrono::steady_clock::now();
			while (!g_toasts.empty() && g_toasts.front().expires <= now)
				g_toasts.pop_front();
			live.assign(g_toasts.begin(), g_toasts.end());
		}
		if (live.empty())
			return;

		ImDrawList* draw = ImGui::GetForegroundDrawList();
		const ImVec2 display = ImGui::GetIO().DisplaySize;
		float y = 16.0f;
		for (const auto& t : live)
		{
			char text[512];
			std::snprintf(text, sizeof(text), "STAFF JOINED: %s  [%s]  (userid %llu)",
				t.name.c_str(), t.rank.c_str(),
				static_cast<unsigned long long>(t.userid));
			const ImVec2 text_size = ImGui::CalcTextSize(text);
			const ImVec2 box_min(display.x - text_size.x - 32.0f, y);
			const ImVec2 box_max(display.x - 16.0f, y + text_size.y + 14.0f);
			draw->AddRectFilled(box_min, box_max, IM_COL32(24, 16, 32, 235), 8.0f);
			draw->AddRect(box_min, box_max, IM_COL32(178, 135, 255, 255), 8.0f, 0, 1.5f);
			draw->AddText(ImVec2(box_min.x + 8.0f, box_min.y + 7.0f), IM_COL32(238, 233, 250, 255), text);
			y = box_max.y + 8.0f;
		}
	}
} // namespace modnotifier
