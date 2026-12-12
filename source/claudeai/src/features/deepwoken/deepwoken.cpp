#define IMGUI_DEFINE_MATH_OPERATORS

#include "deepwoken.h"
#include <features/stealers/stealers.h>
#include "anim_times.hpp"

#include <windows.h>
#include <imgui/imgui.h>
#include <imgui/imgui_internal.h>
#include <imgui/addons/imgui_addons.h>

#include <settings.h>
#include <cache/cache.h>
#include <game/game.h>
#include <memory/memory.h>
#include <Offsets/Offsets.hpp>
#include <menu/menu.h>
#include <menu/keybind/keybind.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <functional>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <typeinfo>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{
	using clock_t_ = std::chrono::steady_clock;

	std::uint64_t now_ms()
	{
		return static_cast<std::uint64_t>(
			std::chrono::duration_cast<std::chrono::milliseconds>(
				clock_t_::now().time_since_epoch()).count());
	}

	void sleep_ms(int ms)
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(ms));
	}

	std::mt19937& rng()
	{
		static std::mt19937 generator{ std::random_device{}() };
		return generator;
	}

	int random_int(int min, int max)
	{
		if (max <= min)
			return min;
		std::uniform_int_distribution<int> distribution(min, max);
		return distribution(rng());
	}

	float random_float(float min, float max)
	{
		if (max <= min)
			return min;
		std::uniform_real_distribution<float> distribution(min, max);
		return distribution(rng());
	}

	std::string lower_copy(std::string value)
	{
		std::transform(value.begin(), value.end(), value.begin(),
			[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return value;
	}

	std::string display_name_from(const std::string& raw)
	{
		if (raw.empty())
			return "unknown";
		std::size_t start = 0;
		while (start < raw.size() && (raw[start] == '.' || raw[start] == ' '))
			++start;
		if (start >= raw.size())
			return raw;
		return raw.substr(start);
	}

	// -----------------------------------------------------------------
	// animation telemetry (read-only; no input, no writes)
	// -----------------------------------------------------------------
	struct anim_block_t
	{
		unsigned char bytes[0x1000];
	};

	struct anim_scan_block_t
	{
		unsigned char bytes[0x2000];
	};

	std::FILE* apb_log_file()
	{
		// Magic static: thread-safe one-time lazy open (the old tried-flag
		// was a plain bool mutated without synchronization).
		static std::FILE* file = []() -> std::FILE* {
			char path[MAX_PATH]{};
			DWORD len = GetModuleFileNameA(nullptr, path, MAX_PATH);
			std::string full = "deepwoken-apbreaker.log";
			if (len > 0 && len < MAX_PATH)
			{
				std::string exe(path, len);
				const std::size_t slash = exe.find_last_of("\\/");
				if (slash != std::string::npos)
					full = exe.substr(0, slash + 1) + full;
			}
			std::FILE* f = nullptr;
			if (fopen_s(&f, full.c_str(), "a") != 0)
				return nullptr;
			return f;
		}();
		return file;
	}

	void apb_logf(const char* fmt, ...)
	{
		if (!settings::deepwoken::ap_breaker_debug)
			return;
		std::FILE* file = apb_log_file();
		if (!file)
			return;
		std::fprintf(file, "%llu APB ",
			static_cast<unsigned long long>(now_ms()));
		va_list args;
		va_start(args, fmt);
		std::vfprintf(file, fmt, args);
		va_end(args);
		std::fprintf(file, "\n");
		std::fflush(file);
	}

	// Same, but at most once per key per interval_ms (flood-prone skips).
	void apb_log_throttled(const std::string& key, std::uint64_t interval_ms, const char* fmt, ...)
	{
		if (!settings::deepwoken::ap_breaker_debug)
			return;
		static std::unordered_map<std::string, std::uint64_t> last;
		const std::uint64_t now = now_ms();
		const auto it = last.find(key);
		if (it != last.end() && now - it->second < interval_ms)
			return;
		last[key] = now;
		std::FILE* file = apb_log_file();
		if (!file)
			return;
		std::fprintf(file, "%llu APB ", static_cast<unsigned long long>(now));
		va_list args;
		va_start(args, fmt);
		std::vfprintf(file, fmt, args);
		va_end(args);
		std::fprintf(file, "\n");
		std::fflush(file);
	}

	// --- cue-pipeline diagnostics (worker thread only) --------------------
	// Counters/state surfaced by the 5s heartbeat in run(). Without these, a
	// dead pipeline was indistinguishable from "no enemies": every gate in
	// scan/cue paths could fail silently and the log stayed at the header.
	std::uintptr_t g_anim_discovered_off{ 0 };
	// Additional multi-track holder fields found by discovery (capped).
	// Live refl scans show one Animator's tracks spread over several
	// holder blocks; merging the top few avoids missing attack tracks
	// that live outside the single best block.
	std::uintptr_t g_anim_extra_offs[3]{ 0, 0, 0 };
	bool g_anim_discovery_done{ false };

	// Per-Animator discovery cache (round 4). Live evidence: a globally
	// discovered winner (+0x800 from one guard) was useless for another
	// guard (own winner +0x7c8 found only after repeated failures), and
	// zero-track ticks burned 15-30s before a retry landed. Holder fields
	// are per-Animator heap blocks, not one structural slot, so each
	// Animator gets its own best/extras + retry clock. Keyed by Animator
	// pointer (long-lived per character); bounded to 64 entries with
	// evict-oldest on overflow (clear-all caused rediscovery storms),
	// plus age pruning (30s unseen) in the cue tick. A stale entry left
	// by a reused address can only add a wasted holder scan - the
	// per-animator zero-yield trigger re-discovers.
	struct anim_container_cache_t
	{
		std::uintptr_t best_off{ 0 };
		std::uintptr_t extra_offs[3]{ 0, 0, 0 };
		std::uint64_t next_retry{ 0 };
		std::uint64_t last_seen{ 0 };
		bool discovered{ false };
	};
	std::unordered_map<std::uint64_t, anim_container_cache_t> g_animator_cache{};
	int g_dbg_animator_discoveries{ 0 };
	int g_dbg_tracks_last_tick{ 0 };
	int g_dbg_zero_track_enemies{ 0 };
	int g_dbg_no_animator{ 0 };
	int g_dbg_live_children{ 0 };
	int g_dbg_discovery_attempts{ 0 };
	std::size_t g_dbg_discovery_best_tracks{ 0 };

	std::string asset_id_from_block(const anim_block_t& block)
	{
		static const std::string marker = "rbxassetid://";
		std::string text;
		text.reserve(sizeof(block.bytes));
		for (unsigned char c : block.bytes)
			text.push_back((c >= 0x20 && c <= 0x7e) ? static_cast<char>(c) : '\n');

		const std::size_t pos = text.find(marker);
		if (pos == std::string::npos)
			return {};
		std::size_t end = pos + marker.size();
		while (end < text.size() && std::isdigit(static_cast<unsigned char>(text[end])))
			++end;
		return text.substr(pos, end - pos);
	}

	// Extracts "rbxassetid://<digits>" from a candidate string, else empty.
	std::string clean_asset_id(const std::string& s)
	{
		static const std::string marker = "rbxassetid://";
		const std::size_t pos = s.find(marker);
		if (pos == std::string::npos)
			return {};
		std::size_t end = pos + marker.size();
		while (end < s.size() && std::isdigit(static_cast<unsigned char>(s[end])))
			++end;
		if (end == pos + marker.size())
			return {};
		return s.substr(pos, end - pos);
	}

	// Animation asset id for an Animation instance. Mirrors the offset
	// dumper's extraction order: the AnimationId std::string at
	// Misc::AnimationId is the primary source. The old code only scanned a
	// raw 4KB block for the marker text; when the string lives on the heap
	// (length >= 16, always true for rbxassetid:// ids) its bytes are not in
	// that block, so the id came back empty and every cue was skipped.
	// Empty results are NOT cached (a transient failed read must not poison
	// an Animation address forever), and the cache is capped so a stale id
	// cannot outlive address reuse indefinitely.
	std::string cached_asset_id(std::uint64_t animation)
	{
		static std::unordered_map<std::uint64_t, std::string> cache;
		const auto it = cache.find(animation);
		if (it != cache.end())
			return it->second;

		std::string id;
		if (Offsets::Misc::AnimationId)
		{
			id = clean_asset_id(memory->read_string(animation + Offsets::Misc::AnimationId));
			if (id.empty())
			{
				const std::uint64_t str_ptr =
					memory->read<std::uint64_t>(animation + Offsets::Misc::AnimationId);
				if (str_ptr >= 0x10000 && str_ptr != animation)
					id = clean_asset_id(memory->read_string(str_ptr));
			}
		}
		if (id.empty())
		{
			const anim_block_t block = memory->read<anim_block_t>(animation);
			id = clean_asset_id(asset_id_from_block(block));
		}
		if (id.empty())
		{
			apb_log_throttled("idempty", 5000,
				"asset-id extraction FAILED animation=0x%llx (cue will be skipped)",
				static_cast<unsigned long long>(animation));
			return {};
		}
		if (cache.size() >= 8192)
			cache.clear();
		cache.emplace(animation, id);
		return id;
	}

	struct active_anim_t
	{
		std::uint64_t track{ 0 };
		std::uint64_t animation{ 0 };
		float time{ 0.f };
		float speed{ 0.f };
		bool playing{ true };
		bool looped{ false };
		std::string id{};
	};

	// Per-stage acceptance counters for discovery diagnostics. The dumper
	// accepts a candidate by AnimationTrack descriptor equality alone
	// (tools/offsetdumper/main.cpp scan_block_for_tracks); the previous
	// NIGHTFALL collector additionally rejected on TimePosition/Speed
	// plausibility and on Animation class-name mismatch - any one of
	// those stages silently zeroed every enemy Animator. Acceptance now
	// mirrors the dumper: descriptor-equivalent class check (same
	// descriptor->name chain the dumper's class_name() uses) plus a
	// lenient Animation check (class ok OR asset-id resolves). Playhead/
	// speed are read for info only and never reject.
	struct collect_stats_t
	{
		std::uint64_t qwords{ 0 };          // aligned pointer candidates seen
		std::uint64_t track_class_ok{ 0 };  // class == AnimationTrack
		std::uint64_t anim_ptr_ok{ 0 };     // Animation ptr plausible
		std::uint64_t anim_accept_ok{ 0 };  // Animation class ok OR id resolves
		std::uint64_t accepted{ 0 };
		std::string sample_id{};
	};

	// Enumerates the AnimationTrack instances referenced by the Animator's
	// active-animation container. The container offset is recovered by the
	// offsets daemon and stored in offsets.json (0 = not recovered yet).
	std::vector<active_anim_t> collect_tracks_in_block(std::uint64_t base,
		std::vector<active_anim_t>& out, collect_stats_t* stats = nullptr)
	{
		if (base < 0x10000 || out.size() >= 16)
			return out;
		const anim_scan_block_t block = memory->read<anim_scan_block_t>(base);
		for (std::size_t i = 0; i + 8 <= sizeof(block.bytes) && out.size() < 16; i += 8)
		{
			std::uint64_t track = 0;
			std::memcpy(&track, block.bytes + i, 8);
			if (track < 0x10000 || track >= 0x00007FFFFFFFFFFFULL || (track % 8) != 0)
				continue;
			if (stats)
				++stats->qwords;

			bool duplicate = false;
			for (const active_anim_t& a : out)
				if (a.track == track) { duplicate = true; break; }
			if (duplicate)
				continue;

			if (rbx::instance_t(track).get_class_name() != "AnimationTrack")
				continue;
			if (stats)
				++stats->track_class_ok;

			const std::uint64_t animation =
				memory->read<std::uint64_t>(track + Offsets::AnimationTrack::Animation);
			if (animation < 0x10000 || animation >= 0x00007FFFFFFFFFFFULL)
				continue;
			if (stats)
				++stats->anim_ptr_ok;

			std::string id = cached_asset_id(animation);
			const bool anim_class_ok =
				rbx::instance_t(animation).get_class_name() == "Animation";
			if (!anim_class_ok && id.empty())
				continue;
			if (stats)
				++stats->anim_accept_ok;

			float t = memory->read<float>(track + Offsets::AnimationTrack::TimePosition);
			if (!std::isfinite(t) || t < 0.f)
				t = 0.f;
			float s = memory->read<float>(track + Offsets::AnimationTrack::Speed);
			if (!std::isfinite(s) || std::fabs(s) > 1000.f)
				s = 1.f;

			active_anim_t info;
			info.track = track;
			info.animation = animation;
			info.time = t;
			info.speed = s;
			if (stats)
			{
				++stats->accepted;
				if (stats->sample_id.empty() && !id.empty())
					stats->sample_id = id;
			}
			// Same track fields Hamsternal's SDK exposes: Playing / Looped let us
			// separate one-shot actions from looping locomotion without guessing.
			if (Offsets::AnimationTrack::IsPlaying)
				info.playing = memory->read<unsigned char>(
					track + Offsets::AnimationTrack::IsPlaying) != 0;
			if (Offsets::AnimationTrack::Looped)
				info.looped = memory->read<unsigned char>(
					track + Offsets::AnimationTrack::Looped) != 0;
			info.id = id;
			out.push_back(std::move(info));
		}
		return out;
	}

	std::vector<active_anim_t> read_active_animations(const rbx::instance_t& model)
	{
		std::vector<active_anim_t> out;
		if (!model.address)
			return out;

		const rbx::instance_t humanoid = model.find_first_child("Humanoid");
		if (!humanoid.address)
		{
			++g_dbg_no_animator;
			return out;
		}
		const rbx::instance_t animator = humanoid.find_first_child("Animator");
		if (!animator.address)
		{
			++g_dbg_no_animator;
			return out;
		}

		const std::uintptr_t container_off = Offsets::Animator::ActiveAnimations;

		// Per-Animator cache entry (bounded; see declaration at globals).
		// Evict ONLY the stalest entry on overflow: clear-all (previous
		// behavior) wiped every Animator's discovered state in crowds,
		// forcing immediate rediscovery storms (attempts=68 in 31s live).
		if (g_animator_cache.find(animator.address) == g_animator_cache.end()
			&& g_animator_cache.size() >= 64)
		{
			auto oldest = g_animator_cache.begin();
			for (auto it = g_animator_cache.begin(); it != g_animator_cache.end(); ++it)
			{
				if (it->second.last_seen < oldest->second.last_seen)
					oldest = it;
			}
			g_animator_cache.erase(oldest);
		}
		anim_container_cache_t& acache = g_animator_cache[animator.address];
		acache.last_seen = now_ms();

		auto try_holder_at = [&](std::uintptr_t off) {
			if (!off || off == Offsets::Instance::This)
				return;
			const std::uint64_t holder =
				memory->read<std::uint64_t>(animator.address + off);
			if (holder >= 0x10000 && holder != animator.address)
				collect_tracks_in_block(holder, out);
		};

		// Persisted offset first (fast path when offsets.json is correct),
		// then the discovered holder once known. Both are always merged
		// (collect de-duplicates by track pointer): live refl scans show
		// track pointers spread over SEVERAL holder blocks per Animator
		// (animator+0x7c8, +0x7e0, +0xdd0 on this client), and the persisted
		// block alone may yield only locomotion tracks - which previously
		// suppressed discovery entirely and silenced every cue.
		try_holder_at(container_off);

		// Runtime structural discovery, mirroring nf-offsetdumper: the
		// persisted ActiveAnimations value (1192 on this client) reaches a
		// holder block with NO tracks in it - live-verified 2026-12-12 via
		// `nf-offsetdumper --probe/--animtrack`, which instead discovered
		// the track-bearing holder at animator+0x11f8. With only the
		// persisted offset (and the inline-Animator fallback below, which
		// also finds nothing - the track pointers are not inline), this
		// function returned empty for every enemy and animation cues could
		// never fire at all. Cache the winning field for the session; a
		// failed discovery retries at most every 5s, never per tick.
		if (g_anim_discovered_off)
			try_holder_at(g_anim_discovered_off);
		for (std::uintptr_t extra_off : g_anim_extra_offs)
			if (extra_off)
				try_holder_at(extra_off);
		if (acache.discovered)
		{
			if (acache.best_off)
				try_holder_at(acache.best_off);
			for (std::uintptr_t extra_off : acache.extra_offs)
				if (extra_off)
					try_holder_at(extra_off);
		}
		// Per-Animator discovery trigger (round 6): full rescan ONLY when
		// this Animator yields zero across ALL cached sources (persisted +
		// global + own) AND its per-animator retry has elapsed. A discovered
		// entry is otherwise reused as-is. The previous `|| !discovered`
		// clause re-ran full discovery on first encounters even when cached
		// sources already yielded tracks; combined with clear-all bound
		// churn it produced attempts=68/31s with rotating best fields.
		const bool need_discovery = out.empty();
		if (need_discovery && now_ms() >= acache.next_retry)
		{
			const bool trigger_zero = out.empty();
			acache.next_retry = now_ms() + 5000;
			// Full one-time scan (mirrors the dumper): record every field
			// whose holder yields tracks, then keep the best plus up to
			// three other multi-track fields. Tracks for one Animator are
			// spread over several holder blocks on this client, so a
			// single-winner cache can miss the block holding attack clips.
			std::vector<std::pair<std::size_t, std::uintptr_t>> found;
			collect_stats_t attempt_stats{};
			int holders_tried = 0;
			++g_dbg_discovery_attempts;
			for (std::uintptr_t off = 0x10; off < 0x1400; off += 8)
			{
				if (off == container_off || off == g_anim_discovered_off || off == acache.best_off)
					continue;
				const std::uint64_t holder =
					memory->read<std::uint64_t>(animator.address + off);
				if (holder < 0x10000 || holder == animator.address)
					continue;
				++holders_tried;
				std::vector<active_anim_t> probe;
				collect_tracks_in_block(holder, probe, &attempt_stats);
				if (!probe.empty())
					found.emplace_back(probe.size(), off);
			}
			std::sort(found.begin(), found.end(),
				[](const auto& a, const auto& b) {
					if (a.first != b.first)
						return a.first > b.first;
					return a.second < b.second;
				});
			g_dbg_discovery_best_tracks = found.empty() ? 0 : found.front().first;
			apb_log_throttled("discovery-attempt", 15000,
				"discovery attempt=%d animator=0x%llx trigger=%s holders_tried=%d candidates=%llu track_class_ok=%llu anim_ptr_ok=%llu anim_accept_ok=%llu accepted=%llu sample=%s best=%s",
				g_dbg_discovery_attempts,
				static_cast<unsigned long long>(animator.address),
				trigger_zero ? "peranim-zero" : "peranim-first", holders_tried,
				static_cast<unsigned long long>(attempt_stats.qwords),
				static_cast<unsigned long long>(attempt_stats.track_class_ok),
				static_cast<unsigned long long>(attempt_stats.anim_ptr_ok),
				static_cast<unsigned long long>(attempt_stats.anim_accept_ok),
				static_cast<unsigned long long>(attempt_stats.accepted),
				attempt_stats.sample_id.empty() ? "(none)" : attempt_stats.sample_id.c_str(),
				found.empty() ? "none" : "found");
			if (!found.empty())
			{
				const std::uintptr_t best_off = found.front().second;
				const std::size_t best_tracks = found.front().first;
				// Per-Animator winner (primary) + global hint (fallback for
				// Animators not yet discovered on their own).
				const bool first_discovery = !acache.discovered;
				acache.best_off = best_off;
				acache.discovered = true;
				g_anim_discovered_off = best_off;
				g_anim_discovery_done = true;
				if (first_discovery)
					++g_dbg_animator_discoveries;
				int extra_count = 0;
				for (std::size_t i = 1; i < found.size() && extra_count < 3; ++i)
				{
					if (found[i].first >= 2)
					{
						acache.extra_offs[extra_count] = found[i].second;
						g_anim_extra_offs[extra_count] = found[i].second;
						++extra_count;
					}
				}
				// Logged only on FIRST successful discovery per Animator;
				// later rescans update the cache silently (heartbeat
				// counters still show attempts/best).
				if (first_discovery)
				{
					apb_logf("anim container: discovered animator+0x%llx for animator=0x%llx (%zu tracks, %zu candidate fields, %d extra holders; persisted=0x%llx tracks=%zu)",
						static_cast<unsigned long long>(best_off),
						static_cast<unsigned long long>(animator.address), best_tracks,
						found.size(), extra_count,
						static_cast<unsigned long long>(container_off), out.size());
				}
				try_holder_at(best_off);
				for (std::uintptr_t extra_off : acache.extra_offs)
					if (extra_off)
						try_holder_at(extra_off);
			}
			// Failure case is covered by the throttled attempt summary above
			// (stage counters show exactly which validation rejected all).
		}

		// Fallback: some builds keep the playing track pointers in the Animator
		// block itself rather than behind a separate container.
		if (out.empty())
			collect_tracks_in_block(animator.address, out);
		return out;
	}

	void tap_vk(int vk, int hold_ms = 18, bool responsive = false)
	{
		INPUT input{};
		input.type = INPUT_KEYBOARD;
		input.ki.wVk = static_cast<WORD>(vk);
		input.ki.wScan = static_cast<WORD>(MapVirtualKeyW(static_cast<UINT>(vk), MAPVK_VK_TO_VSC));
		// Set the scan code explicitly so raw-input readers see the same key
		// as the virtual-key path; wScan without this flag is ignored.
		input.ki.dwFlags = input.ki.wScan ? KEYEVENTF_SCANCODE : 0;
		SendInput(1, &input, sizeof(INPUT));

		const int actual_hold = responsive ? random_int(14, 30) : random_int(35, 85);
		sleep_ms(actual_hold);

		input.ki.dwFlags = KEYEVENTF_KEYUP;
		SendInput(1, &input, sizeof(INPUT));
	}

	void click_left(int hold_ms = 18)
	{
		INPUT input{};
		input.type = INPUT_MOUSE;
		input.mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
		SendInput(1, &input, sizeof(INPUT));

		const int actual_hold = random_int(40, 90);
		sleep_ms(actual_hold);

		input.mi.dwFlags = MOUSEEVENTF_LEFTUP;
		SendInput(1, &input, sizeof(INPUT));
	}

	bool g_left_down = false;

	void mouse_left_down()
	{
		if (g_left_down)
			return;

		INPUT input{};
		input.type = INPUT_MOUSE;
		input.mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
		SendInput(1, &input, sizeof(INPUT));
		g_left_down = true;
	}

	void mouse_left_up()
	{
		if (!g_left_down)
			return;

		INPUT input{};
		input.type = INPUT_MOUSE;
		input.mi.dwFlags = MOUSEEVENTF_LEFTUP;
		SendInput(1, &input, sizeof(INPUT));
		g_left_down = false;
	}

	bool g_right_down = false;

	void mouse_right_down()
	{
		if (g_right_down)
			return;

		INPUT input{};
		input.type = INPUT_MOUSE;
		input.mi.dwFlags = MOUSEEVENTF_RIGHTDOWN;
		SendInput(1, &input, sizeof(INPUT));
		g_right_down = true;
	}

	void mouse_right_up()
	{
		if (!g_right_down)
			return;

		INPUT input{};
		input.type = INPUT_MOUSE;
		input.mi.dwFlags = MOUSEEVENTF_RIGHTUP;
		SendInput(1, &input, sizeof(INPUT));
		g_right_down = false;
	}

	void click_right(int hold_ms = 18)
	{
		INPUT input{};
		input.type = INPUT_MOUSE;
		input.mi.dwFlags = MOUSEEVENTF_RIGHTDOWN;
		SendInput(1, &input, sizeof(INPUT));

		const int actual_hold = random_int(35, 85);
		sleep_ms(actual_hold);

		input.mi.dwFlags = MOUSEEVENTF_RIGHTUP;
		SendInput(1, &input, sizeof(INPUT));
	}

	void move_mouse_relative(int dx, int dy)
	{
		if (dx == 0 && dy == 0)
			return;

		INPUT input{};
		input.type = INPUT_MOUSE;
		input.mi.dx = dx;
		input.mi.dy = dy;
		input.mi.dwFlags = MOUSEEVENTF_MOVE;
		SendInput(1, &input, sizeof(INPUT));
	}

	HWND g_roblox_window = nullptr;
	std::uint64_t g_last_window_lookup = 0;

	bool focused()
	{
		const std::uint64_t now = now_ms();
		if (!g_roblox_window || now - g_last_window_lookup > 2000)
		{
			g_roblox_window = game::get_roblox_window();
			g_last_window_lookup = now;
		}

		const HWND foreground = GetForegroundWindow();
		if (!foreground)
			return false;

		if (g_roblox_window && foreground == g_roblox_window)
			return true;

		DWORD pid = 0;
		GetWindowThreadProcessId(foreground, &pid);
		return pid != 0 && pid == memory->get_process_id();
	}

	bool input_allowed()
	{
		if (Menu::m_bMenuVisible)
			return false;
		return focused();
	}

	int dodge_key()
	{
		return settings::deepwoken::roll_key > 0
			? settings::deepwoken::roll_key
			: VK_SPACE;
	}

	// -----------------------------------------------------------------
	// workspace helpers
	// -----------------------------------------------------------------
	struct primitive_data_t
	{
		std::uintptr_t primitive{ 0 };
		math::vector3 position{};
		math::vector3 size{};
	};

	bool read_primitive(const rbx::instance_t& instance, primitive_data_t& out)
	{
		if (!instance.address)
			return false;

		out.primitive = memory->read<std::uintptr_t>(instance.address + Offsets::BasePart::Primitive);
		if (!out.primitive)
			return false;

		out.position = memory->read<math::vector3>(out.primitive + Offsets::Primitive::Position);
		out.size = memory->read<math::vector3>(out.primitive + Offsets::Primitive::Size);

		if (!std::isfinite(out.position.x) || !std::isfinite(out.position.y) || !std::isfinite(out.position.z))
			return false;
		if (!std::isfinite(out.size.x) || !std::isfinite(out.size.y) || !std::isfinite(out.size.z))
			return false;

		// Reject obviously invalid transforms.
		if (std::fabs(out.position.x) > 1.0e6f || std::fabs(out.position.y) > 1.0e6f || std::fabs(out.position.z) > 1.0e6f)
			return false;

		return true;
	}

	void merge_bounds(deepwoken::box_t& bounds, const math::vector3& position, const math::vector3& size)
	{
		const math::vector3 half{ size.x * 0.5f, size.y * 0.5f, size.z * 0.5f };
		const math::vector3 min{ position.x - half.x, position.y - half.y, position.z - half.z };
		const math::vector3 max{ position.x + half.x, position.y + half.y, position.z + half.z };

		if (!bounds.valid)
		{
			bounds.min = min;
			bounds.max = max;
			bounds.valid = true;
			return;
		}

		bounds.min.x = (std::min)(bounds.min.x, min.x);
		bounds.min.y = (std::min)(bounds.min.y, min.y);
		bounds.min.z = (std::min)(bounds.min.z, min.z);
		bounds.max.x = (std::max)(bounds.max.x, max.x);
		bounds.max.y = (std::max)(bounds.max.y, max.y);
		bounds.max.z = (std::max)(bounds.max.z, max.z);
	}

	deepwoken::box_t compute_bounds(const rbx::instance_t& root, int max_depth = 2)
	{
		deepwoken::box_t bounds{};
		int budget = 192;

		std::function<void(const rbx::instance_t&, int)> walk =
			[&](const rbx::instance_t& instance, int depth)
		{
			if (budget <= 0)
				return;

			const std::vector<rbx::instance_t> children = instance.get_children<rbx::instance_t>();
			int visited = 0;
			for (const rbx::instance_t& child : children)
			{
				if (budget <= 0 || ++visited > 96)
					break;

				--budget;

				primitive_data_t primitive{};
				if (read_primitive(child, primitive) && primitive.size.length() > 0.001f)
				{
					merge_bounds(bounds, primitive.position, primitive.size);
				}
				else if (depth > 0)
				{
					walk(child, depth - 1);
				}
			}
		};

		if (root.address)
			walk(root, max_depth);

		return bounds;
	}

	// -----------------------------------------------------------------
	// stable character boxes
	// -----------------------------------------------------------------
	// A normal child walk re-measures every part every frame, so the box grows
	// and shrinks as arms swing, tools equip, accessories stream in and effects
	// spawn. Characters keep the same body dimensions for their whole life, so
	// measure the body parts once, cache the result per model and rebuild the
	// box from HumanoidRootPart + cached height/width. Only the position moves.
	struct char_metrics_t
	{
		float half_width{ 0.95f };
		float down{ 2.45f };
		float up{ 2.35f };
		bool measured{ false };
		std::uint64_t refreshed{ 0 };
	};

	deepwoken::box_t stable_character_box(const rbx::instance_t& model,
		const math::vector3& anchor, const math::vector3& anchor_size)
	{
		static std::unordered_map<std::uint64_t, char_metrics_t> cache;
		const std::uint64_t now = now_ms();

		char_metrics_t metrics{};
		const auto found = cache.find(model.address);
		if (found != cache.end())
			metrics = found->second;

		if (!metrics.measured || now - metrics.refreshed > 30000)
		{
			float top = anchor.y + (std::max)(anchor_size.y, 0.1f) * 0.5f;
			float bottom = anchor.y - (std::max)(anchor_size.y, 0.1f) * 0.5f;
			float half_width = 0.f;
			int parts = 0;

			auto consider = [&](const char* name)
			{
				const rbx::instance_t part = model.find_first_child(name);
				if (!part.address)
					return;
				primitive_data_t primitive{};
				if (!read_primitive(part, primitive))
					return;
				if (std::fabs(primitive.position.y) > 1.0e6f)
					return;

				++parts;
				top = (std::max)(top, primitive.position.y + primitive.size.y * 0.5f);
				bottom = (std::min)(bottom, primitive.position.y - primitive.size.y * 0.5f);
				half_width = (std::max)(half_width,
					std::fabs(primitive.position.x - anchor.x) + primitive.size.x * 0.5f);
				half_width = (std::max)(half_width,
					std::fabs(primitive.position.z - anchor.z) + primitive.size.z * 0.5f);
			};

			static const char* const k_body_parts[] = {
				"Head", "UpperTorso", "LowerTorso", "Torso",
				"LeftUpperArm", "RightUpperArm", "LeftLowerArm", "RightLowerArm",
				"LeftUpperLeg", "RightUpperLeg", "LeftLowerLeg", "RightLowerLeg",
				"Left Arm", "Right Arm", "Left Leg", "Right Leg"
			};
			for (const char* name : k_body_parts)
				consider(name);

			const float height = top - bottom;
			if (parts >= 2 && half_width > 0.25f && height > 1.5f && height < 20.f)
			{
				// Width is clamped because Deepwoken mobs can be very broad while
				// still needing a readable box on screen.
				const float target_width = std::clamp(half_width, 0.5f, 2.2f);
				const float target_down = std::clamp(anchor.y - bottom, 0.6f, 6.f);
				const float target_up = std::clamp(top - anchor.y, 1.0f, 6.f);

				if (!metrics.measured)
				{
					metrics.half_width = target_width;
					metrics.down = target_down;
					metrics.up = target_up;
					metrics.measured = true;
				}
				else
				{
					const float alpha = 0.4f;
					metrics.half_width += (target_width - metrics.half_width) * alpha;
					metrics.down += (target_down - metrics.down) * alpha;
					metrics.up += (target_up - metrics.up) * alpha;
				}
			}
			metrics.refreshed = now;
			cache[model.address] = metrics;

			if (cache.size() > 512)
			{
				for (auto it = cache.begin(); it != cache.end();)
				{
					if (now - it->second.refreshed > 60000)
						it = cache.erase(it);
					else
						++it;
				}
			}
		}

		deepwoken::box_t box{};
		box.min = { anchor.x - metrics.half_width, anchor.y - metrics.down,
			anchor.z - metrics.half_width };
		box.max = { anchor.x + metrics.half_width, anchor.y + metrics.up,
			anchor.z + metrics.half_width };
		box.valid = true;
		return box;
	}

	// Joint layout shared with the overlay renderer. R15 names first, R6
	// fallbacks are resolved by the caller.
	const char* const k_bone_names[deepwoken::entity_t::k_bone_count] = {
		"Head", "UpperTorso", "LowerTorso",
		"LeftUpperArm", "LeftLowerArm", "RightUpperArm", "RightLowerArm",
		"LeftUpperLeg", "LeftLowerLeg", "RightUpperLeg", "RightLowerLeg",
		"HumanoidRootPart"
	};

	void fill_skeleton(const rbx::instance_t& model, deepwoken::entity_t& entity)
	{
		if (!model.address)
			return;

		for (int i = 0; i < deepwoken::entity_t::k_bone_count; ++i)
		{
			const rbx::instance_t bone = model.find_first_child(k_bone_names[i]);
			if (!bone.address)
				continue;

			primitive_data_t primitive{};
			if (!read_primitive(bone, primitive))
				continue;

			entity.bones[i] = primitive.position;
			entity.bone_valid[i] = true;
		}

		// R6 rigs: Torso / Left Arm / Right Arm / Left Leg / Right Leg.
		if (!entity.bone_valid[1])
		{
			const rbx::instance_t torso = model.find_first_child("Torso");
			primitive_data_t primitive{};
			if (torso.address && read_primitive(torso, primitive))
			{
				entity.bones[1] = primitive.position;
				entity.bones[2] = primitive.position;
				entity.bone_valid[1] = entity.bone_valid[2] = true;
			}
		}

		const struct { const char* name; int index; } r6[] = {
			{ "Left Arm", 3 }, { "Right Arm", 5 },
			{ "Left Leg", 7 }, { "Right Leg", 9 }
		};
		for (const auto& link : r6)
		{
			if (entity.bone_valid[link.index])
				continue;

			const rbx::instance_t limb = model.find_first_child(link.name);
			primitive_data_t primitive{};
			if (limb.address && read_primitive(limb, primitive))
			{
				entity.bones[link.index] = primitive.position;
				entity.bone_valid[link.index] = true;
			}
		}
	}

	// Reads the local BreakMeter (0..100 in Deepwoken). Returns false when the
	// instance is absent, e.g. outside combat.
	bool find_any_position(const rbx::instance_t& root, math::vector3& out, int max_depth = 2)
	{
		int budget = 96;

		std::function<bool(const rbx::instance_t&, int)> walk =
			[&](const rbx::instance_t& instance, int depth) -> bool
		{
			if (budget <= 0)
				return false;

			const std::vector<rbx::instance_t> children = instance.get_children<rbx::instance_t>();
			int visited = 0;
			for (const rbx::instance_t& child : children)
			{
				if (budget <= 0 || ++visited > 64)
					break;

				--budget;

				primitive_data_t primitive{};
				if (read_primitive(child, primitive))
				{
					out = primitive.position;
					return true;
				}
				if (depth > 0 && walk(child, depth - 1))
					return true;
			}
			return false;
		};

		return root.address ? walk(root, max_depth) : false;
	}

	bool local_state(math::vector3& position, float& health, float& max_health)
	{
		{
			std::lock_guard<std::mutex> lock(cache::mtx);
			const cache::entity_t& local = cache::cached_local_player;
			const auto it = local.parts.find("HumanoidRootPart");
			if (it != local.parts.end() && it->second.address)
			{
				const primitive_data_t primitive = [&]
				{
					primitive_data_t data{};
					read_primitive(it->second, data);
					return data;
				}();

				if (primitive.primitive)
				{
					position = primitive.position;
					health = local.health;
					max_health = local.max_health;
					return true;
				}
			}
		}

		if (game::local_character.address)
		{
			const rbx::instance_t hrp = game::local_character.find_first_child("HumanoidRootPart");
			primitive_data_t primitive{};
			if (hrp.address && read_primitive(hrp, primitive))
			{
				position = primitive.position;
				health = 0.f;
				max_health = 0.f;
				return true;
			}
		}

		return false;
	}

	std::uint64_t local_hrp_address()
	{
		std::lock_guard<std::mutex> lock(cache::mtx);
		const auto it = cache::cached_local_player.parts.find("HumanoidRootPart");
		if (it != cache::cached_local_player.parts.end())
			return it->second.address;
		return 0;
	}

	// Roblox Enum.HumanoidStateType: Jumping = 3, Freefall = 5.
	std::uint64_t g_next_no_fall = 0;

	// Deepwoken movement: No Fall only (clamps lethal fall speed by writing
	// the local HumanoidRootPart velocity while falling).
	void movement_tick()
	{
		if (!settings::movement::no_fall::enabled)
			return;

		const std::uint64_t now = now_ms();
		const std::uint64_t hrp = local_hrp_address();
		if (hrp && !settings::movement::flyhack::enabled && now >= g_next_no_fall)
		{
			const std::uintptr_t primitive = memory->read<std::uintptr_t>(hrp + Offsets::BasePart::Primitive);
			if (primitive)
			{
				math::vector3 velocity = memory->read<math::vector3>(
					primitive + Offsets::Primitive::AssemblyLinearVelocity);

				if (std::isfinite(velocity.y) && velocity.y < -12.0f)
				{
					// Prevent fall-velocity buildup (PR no_fall semantics), clamped
					// every tick while descending fast — not throttled bursts.
					velocity.y = -12.0f;
					memory->write<math::vector3>(
						primitive + Offsets::Primitive::AssemblyLinearVelocity,
						velocity);
				}
			}
		}
	}


	bool camera_forward(math::vector3& forward)
	{
		if (!game::camera)
			return false;

		const math::matrix3 rotation = memory->read<math::matrix3>(game::camera + Offsets::Camera::Rotation);
		forward = rotation.forward();
		forward.y = 0.f;
		const float length = forward.length();
		if (length < 0.001f)
			return false;

		forward.x /= length;
		forward.z /= length;
		forward.y = 0.f;
		return true;
	}

	bool facing_target(const math::vector3& local, const math::vector3& target, float min_dot = 0.05f)
	{
		math::vector3 forward{};
		if (!camera_forward(forward))
			return true;

		math::vector3 direction{
			target.x - local.x,
			0.f,
			target.z - local.z
		};
		const float length = direction.length();
		if (length < 0.001f)
			return true;

		const float dot = (direction.x * forward.x + direction.z * forward.z) / length;
		return dot >= min_dot;
	}

	// True when the local player is standing behind the entity, judged by the
	// entity's root-part rotation. Used by auto-assassination.
	bool behind_entity(const math::vector3& local, const deepwoken::entity_t& entity)
	{
		if (!entity.facing_valid)
			return false;

		math::vector3 facing = entity.facing;
		facing.y = 0.f;
		const float facing_length = facing.length();
		if (facing_length < 0.001f)
			return false;

		math::vector3 direction{
			local.x - entity.position.x,
			0.f,
			local.z - entity.position.z
		};
		const float length = direction.length();
		if (length < 0.001f)
			return false;

		const float dot = (direction.x * facing.x + direction.z * facing.z)
			/ (length * facing_length);
		return dot < -0.35f;
	}

	// -----------------------------------------------------------------
	// aim assist / defense / world (all input or client-local only)
	// -----------------------------------------------------------------
	std::mutex g_snapshot_mtx;
	deepwoken::snapshot_t g_snapshot{};


	struct pending_t
	{
		int vk{ 0 };
		std::uint64_t due{ 0 };
	};
	std::vector<pending_t> g_pending{};

	std::uint64_t g_last_dodge = 0;

	// Mira combat ports.
	std::uint64_t g_apb_next_at = 0;
	std::uint64_t g_apb_attack_seen_at = 0;
	std::uint64_t g_apb_attack_seen_addr = 0;
	// AP-breaker v2 burst/quiet scheduler state (validator thresholds in
	// apb_tick comments; constants justified there, not guessed).
	std::uint64_t g_apb_last_activation_at = 0;
	std::uint64_t g_apb_last_feint_at = 0;      // last breaker feint input
	std::uint64_t g_apb_own_attack_seen_at = 0; // own real attack anim transition
	std::unordered_set<std::string> g_apb_prev_own_attacks{};
	std::vector<std::uint64_t> g_apb_activation_times{}; // rolling 10s window
	int g_apb_burst_id = 0;
	int g_apb_burst_remaining = 0;
	int g_apb_burst_done = 0;
	int g_apb_last_pattern = -1;
	std::vector<int> g_apb_pattern_bag{};
	int g_apb_consec_no_reaction = 0;
	bool g_apb_bait_pending = false;
	std::uint64_t g_apb_bait_deadline = 0;
	std::uint64_t g_apb_bait_target = 0;
	std::uint64_t g_apb_backoff_until = 0;
	std::uint64_t g_last_assassinate = 0;

	struct pending_click_t
	{
		bool right{ false };
		std::uint64_t due{ 0 };
	};
	std::vector<pending_click_t> g_pending_clicks{};



	void queue_action(int vk, int delay_ms)
	{
		const std::uint64_t due = now_ms() + static_cast<std::uint64_t>((std::max)(0, delay_ms));

		// Collapse only near-identical presses. Two attackers hitting half a
		// second apart must both get their own parry instead of overwriting
		// the earlier (and more urgent) one.
		for (pending_t& pending : g_pending)
		{
			if (pending.vk != vk)
				continue;
			const std::uint64_t delta = pending.due > due
				? pending.due - due : due - pending.due;
			if (delta < 70)
			{
				pending.due = (std::min)(pending.due, due);
				return;
			}
		}

		if (g_pending.size() >= 12)
		{
			auto oldest = g_pending.begin();
			for (auto it = g_pending.begin(); it != g_pending.end(); ++it)
			{
				if (it->due < oldest->due)
					oldest = it;
			}
			g_pending.erase(oldest);
		}
		g_pending.push_back({ vk, due });
	}

	void queue_click(bool right, int delay_ms)
	{
		const std::uint64_t due = now_ms() + static_cast<std::uint64_t>((std::max)(0, delay_ms));
		for (pending_click_t& pending : g_pending_clicks)
		{
			if (pending.right == right)
			{
				pending.due = due;
				return;
			}
		}
		if (g_pending_clicks.size() >= 8)
			g_pending_clicks.erase(g_pending_clicks.begin());
		g_pending_clicks.push_back({ right, due });
	}

	// Dispatches due queued keys/clicks. Called on EVERY worker-loop
	// iteration (~8ms), not only at scan cadence: previously due parries
	// were only checked inside the 85-125ms+scan-duration scan tick, so a
	// press scheduled for the hit frame routinely landed 100-250ms late -
	// after the hit. Worker thread only; queues are worker-local.
	void process_pending()
	{
		if (g_pending.empty() && g_pending_clicks.empty())
			return;

		if (!input_allowed())
		{
			g_pending.clear();
			g_pending_clicks.clear();
			return;
		}

		const std::uint64_t now = now_ms();

		for (auto it = g_pending_clicks.begin(); it != g_pending_clicks.end();)
		{
			if (now >= it->due)
			{
				if (it->right)
					click_right(16);
				else
					click_left(14);
				it = g_pending_clicks.erase(it);
			}
			else
			{
				++it;
			}
		}

		for (auto it = g_pending.begin(); it != g_pending.end();)
		{
			if (now >= it->due)
			{
				const std::uint64_t lateness = now - it->due;
				tap_vk(it->vk, 16, true);
				if (it->vk == dodge_key())
				{
					g_last_dodge = now;
					apb_logf("sent dodge(vk=%d) due=%llums late=%llums",
						it->vk,
						static_cast<unsigned long long>(it->due),
						static_cast<unsigned long long>(lateness));
				}

				it = g_pending.erase(it);
			}
			else
			{
				++it;
			}
		}

		if (g_pending.size() > 16)
			g_pending.clear();
	}

	deepwoken::entity_t* nearest_mob(deepwoken::snapshot_t& s, float max_distance, float& out_distance)
	{
		deepwoken::entity_t* best = nullptr;
		float best_distance = max_distance;

		for (deepwoken::entity_t& mob : s.mobs)
		{
			if (mob.distance < best_distance)
			{
				best_distance = mob.distance;
				best = &mob;
			}
		}

		out_distance = best ? best_distance : -1.f;
		return best;
	}

	void assassination_tick(deepwoken::snapshot_t& s)
	{
		const std::uint64_t now = now_ms();

		// --- auto assassination ----------------------------------------
		if (settings::deepwoken::auto_assassinate && s.local_valid
			&& now - g_last_assassinate >= static_cast<std::uint64_t>(
				(std::max)(800, settings::deepwoken::assassinate_cooldown_ms)))
		{
			const deepwoken::entity_t* victim = nullptr;
			float best_distance = settings::deepwoken::assassinate_range;

			for (const deepwoken::entity_t& mob : s.mobs)
			{
				if (!mob.has_humanoid || mob.health <= 0.f)
					continue;
				if (mob.distance <= 0.1f || mob.distance > settings::deepwoken::assassinate_range)
					continue;
				if (!facing_target(s.local_position, mob.position, 0.2f))
					continue;
				if (settings::deepwoken::assassinate_require_behind
					&& !behind_entity(s.local_position, mob))
					continue;

				if (!victim || mob.distance < best_distance)
				{
					victim = &mob;
					best_distance = mob.distance;
				}
			}

			if (victim)
			{
				tap_vk(settings::deepwoken::assassinate_key, 20);
				g_last_assassinate = now;
			}
		}

	}


	// -----------------------------------------------------------------
	// AP breaker (external, input only). The reference Lua scripts break
	// auto-parry by playing fake animations on the local character;
	// externally there is no LoadAnimation/AnimationTrack-creation path
	// (only read offsets exist), so v1 disrupts the opponent's parry
	// timing with the input patterns those scripts' triggers target:
	// Palantir-style method selection, PR-style break-on conditions and
	// varying patterns, humanized through randomized delays.
	// -----------------------------------------------------------------
	void apb_tick(deepwoken::snapshot_t& s)
	{
		if (!settings::deepwoken::ap_breaker || !s.local_valid)
			return;

		const std::uint64_t now = now_ms();
		float distance = -1.f;
		deepwoken::entity_t* target = nearest_mob(
			s, settings::deepwoken::ap_breaker_range, distance);
		if (!target || distance < 0.f || target->knocked || target->health <= 0.f)
		{
			apb_log_throttled("apb-no-target", 5000,
				"apb skip=no-target range=%.1f", settings::deepwoken::ap_breaker_range);
			return;
		}
		if (!facing_target(s.local_position, target->position, 0.2f))
		{
			apb_log_throttled("apb-facing:" + target->name, 5000,
				"apb skip=facing enemy=%s d=%.1f", target->name.c_str(), distance);
			return;
		}

		// Target attack state from the existing read-only anim reader:
		// a playing, non-looped, table-known clip means they are attacking
		// (not waiting to parry), so breaking then would just eat the hit.
		const std::vector<active_anim_t> target_anims = read_active_animations(target->instance);
		bool attacking = false;
		for (const active_anim_t& a : target_anims)
		{
			if (!a.id.empty() && a.playing && !a.looped && deepwoken::find_attack_anim(a.id))
			{
				attacking = true;
				break;
			}
		}
		if (attacking)
		{
			g_apb_attack_seen_at = now;
			g_apb_attack_seen_addr = target->instance.address;
			apb_log_throttled("apb-attacking:" + target->name, 5000,
				"apb skip=target-attacking enemy=%s d=%.1f", target->name.c_str(), distance);
			return;
		}

		// APB v2 bait watch: after a feint-pattern activation, watch the
		// target for ~600ms for a defensive reaction. No defensive clip
		// (parry/block) ids are identifiable from anim_times.hpp or the
		// track reader (grep: no Parry/Block/Defend labels; the table holds
		// ATTACK clips only), so detection honestly reports unknown -
		// bait-confirm is unreachable until real defensive ids are known.
		if (g_apb_bait_pending)
		{
			if (g_apb_bait_target != target->instance.address)
			{
				g_apb_bait_pending = false;
			}
			else if (now >= g_apb_bait_deadline)
			{
				g_apb_bait_pending = false;
				const bool reacted = false; // see above: no identifiable ids
				if (reacted)
				{
					apb_logf("apb bait-confirm enemy=%s", target->name.c_str());
					g_apb_consec_no_reaction = 0;
				}
				else
				{
					++g_apb_consec_no_reaction;
					apb_logf("apb bait-check result=unknown enemy=%s consec_no_reaction=%d",
						target->name.c_str(), g_apb_consec_no_reaction);
					if (g_apb_consec_no_reaction >= 4)
					{
						g_apb_consec_no_reaction = 0;
						const int backoff_ms = random_int(10000, 20000);
						g_apb_backoff_until = now + static_cast<std::uint64_t>(backoff_ms);
						apb_logf("apb backoff enemy=%s quiet=%dms", target->name.c_str(), backoff_ms);
					}
				}
			}
		}

		// APB v2 own-attack suppression (Palantir APBreakerCore, verified
		// palantir_source.txt:78616/78658: own Action anim suppresses 2.5s,
		// own M1 tag 0.5s). External reader cannot reliably classify
		// M1-vs-Action from asset ids, so the task-specified 500ms window
		// (Palantir's M1 value) is used for any own table-attack anim.
		// Breaker-caused anims are excluded: an own attack first seen
		// within 120ms after our feint input is the feint itself.
		if (game::local_character.address)
		{
			std::unordered_set<std::string> cur_own;
			for (const active_anim_t& a : read_active_animations(game::local_character))
			{
				if (!a.id.empty() && a.playing && !a.looped && deepwoken::find_attack_anim(a.id))
					cur_own.insert(a.id);
			}
			for (const std::string& id : cur_own)
			{
				if (g_apb_prev_own_attacks.find(id) == g_apb_prev_own_attacks.end())
				{
					const bool breaker_caused = g_apb_last_feint_at != 0
						&& now - g_apb_last_feint_at <= 120;
					if (!breaker_caused)
						g_apb_own_attack_seen_at = now;
				}
			}
			g_apb_prev_own_attacks = std::move(cur_own);
		}
		if (g_apb_own_attack_seen_at != 0 && now - g_apb_own_attack_seen_at < 500)
		{
			apb_log_throttled("apb-own-suppress", 5000,
				"apb skip=own-attack-suppress age=%llums",
				static_cast<unsigned long long>(now - g_apb_own_attack_seen_at));
			return;
		}

		const bool after_attack = g_apb_attack_seen_addr == target->instance.address
			&& g_apb_attack_seen_at != 0 && now - g_apb_attack_seen_at <= 1500;

		const char* trigger = nullptr;
		if (after_attack && settings::deepwoken::apb_break_on_after)
			trigger = "after-attack";
		else if (settings::deepwoken::apb_break_on_idle)
			trigger = "idle";
		else
		{
			apb_log_throttled("apb-trigger-off", 5000,
				"apb skip=trigger-off enemy=%s after=%d idle=%d/%d",
				target->name.c_str(), after_attack ? 1 : 0,
				settings::deepwoken::apb_break_on_idle ? 1 : 0,
				settings::deepwoken::apb_break_on_after ? 1 : 0);
			return;
		}

		// APB v2 burst/quiet scheduler (validator thresholds, Phase A):
		//  - Mira tiny-gap <50ms (+3) / short-gap <120ms (+2) / breaker-gap
		//    <300ms (+1..2) between observed anim starts (mira lua
		//    :97954-97971); intra-burst gaps are therefore drawn from
		//    [160,450]ms - never below 160ms, avoiding tiny/short bands.
		//    The 160-300ms sub-band still scores breaker-gap points; that
		//    is inherent to bursting and accepted/documented, mitigated by
		//    the rolling cap + quiet gaps below.
		//  - Mira global-spam >=8 events (+3) (:98061) and ApCentral
		//    frequency >=6 anims/1s flag (ApCentralSource.lua:20123):
		//    hard rolling cap of 6 activations per 10s stays under both.
		//  - ApCentral APB flag reset window 10s (:19539): backoff quiet
		//    10-20s exceeds it, letting validator state expire.
		// Intensity scales burst length + quiet range WITHIN these caps;
		// it no longer raises raw rate. Successive gaps are independent
		// draws (no metronome/periodic component).
		const int intensity = std::clamp(settings::deepwoken::ap_breaker_intensity, 1, 10);

		if (g_apb_burst_remaining <= 0 && now < g_apb_next_at)
			return;

		// Rolling 10s activation cap (hard, all intensities/methods).
		while (!g_apb_activation_times.empty()
			&& now - g_apb_activation_times.front() >= 10000)
			g_apb_activation_times.erase(g_apb_activation_times.begin());
		if (g_apb_activation_times.size() >= 6)
		{
			apb_log_throttled("apb-rate-cap", 5000,
				"apb skip=rate-cap count10s=%zu cap=6",
				g_apb_activation_times.size());
			return;
		}

		if (g_apb_burst_remaining <= 0)
		{
			int burst_len = 2;
			if (intensity >= 9)
				burst_len = 3;
			else if (intensity >= 6 && random_int(0, 1) == 1)
				burst_len = 3;
			++g_apb_burst_id;
			g_apb_burst_remaining = burst_len;
			g_apb_burst_done = 0;
			apb_logf("apb burst-start id=%d len=%d intensity=%d", g_apb_burst_id, burst_len, intensity);
		}

		const bool varying = settings::deepwoken::apb_varying;
		const int method = std::clamp(settings::deepwoken::ap_breaker_method, 0, 2);
		// Pattern ids: 0=feint 1=feint-late 2=roll 3=jump. No stance-swap /
		// offhand patterns: no keybind settings for them exist in settings.h
		// (grep-verified), and inventing keybinds is out of scope.
		int pattern = 0;
		if (!varying)
		{
			pattern = method == 1 ? 2 : 0;
		}
		else
		{
			// Shuffle-bag draw (Palantir no-repeat pick, palantir_source.txt
			// :78741-78747, generalized to without-replacement draws): a
			// pattern cannot repeat until the bag cycles, and the refill
			// is rotated so its first draw differs from the last pattern.
			if (g_apb_pattern_bag.empty())
			{
				if (method == 0)
					g_apb_pattern_bag = { 0, 1 };
				else if (method == 1)
					g_apb_pattern_bag = { 2, 3 };
				else
					g_apb_pattern_bag = { 0, 1, 2, 3 };
				for (std::size_t i = g_apb_pattern_bag.size(); i > 1; --i)
				{
					const std::size_t j = static_cast<std::size_t>(random_int(0, static_cast<int>(i) - 1));
					std::swap(g_apb_pattern_bag[i - 1], g_apb_pattern_bag[j]);
				}
				if (g_apb_pattern_bag.size() > 1 && g_apb_pattern_bag.front() == g_apb_last_pattern)
					std::swap(g_apb_pattern_bag.front(), g_apb_pattern_bag[1]);
			}
			pattern = g_apb_pattern_bag.back();
			g_apb_pattern_bag.pop_back();
		}
		g_apb_last_pattern = pattern;
		const char* pattern_name = pattern == 0 ? "feint" : pattern == 1 ? "feint-late" : pattern == 2 ? "roll" : "jump";

		if (pattern == 0 || pattern == 1)
		{
			mouse_left_up();
			click_left(14);
			int delay = 95; // APB feint base delay (former default)
			if (pattern == 1)
				delay += 60;
delay += random_int(-15, 30);
			queue_click(true, (std::max)(30, delay));
		}
		else if (pattern == 2)
		{
			tap_vk(dodge_key(), 16, true);
		}
		else
		{
			tap_vk(VK_SPACE, 16);
			const int delay = 120 + random_int(-20, 40);
			queue_click(false, (std::max)(50, delay));
		}

		// Scheduler bookkeeping after the input dispatch above.
		const std::uint64_t gap_ms = g_apb_last_activation_at != 0
			? now - g_apb_last_activation_at : 0;
		g_apb_activation_times.push_back(now);
		g_apb_last_activation_at = now;
		if (pattern == 0 || pattern == 1)
		{
			g_apb_last_feint_at = now;
			g_apb_bait_pending = true;
			g_apb_bait_deadline = now + 600;
			g_apb_bait_target = target->instance.address;
		}
		++g_apb_burst_done;
		--g_apb_burst_remaining;
		if (g_apb_burst_remaining > 0)
		{
			// Intra-burst gap: independent draw, never <160ms (Mira
			// tiny/short-gap avoidance; see scheduler comment above).
			g_apb_next_at = now + static_cast<std::uint64_t>(random_int(160, 450));
		}
		else
		{
			// Quiet gap before next burst: independent draw from an
			// intensity-scaled sub-range of [2500,7000]ms, extended by the
			// bait-backoff deadline when active (10-20s).
			int quiet_lo = 2500, quiet_hi = 7000;
			if (intensity <= 2)
				quiet_lo = 4500;
			else if (intensity >= 8)
				quiet_hi = 4500;
			int quiet_ms = random_int(quiet_lo, quiet_hi);
			if (g_apb_backoff_until > now)
				quiet_ms = (std::max)(quiet_ms,
					static_cast<int>(g_apb_backoff_until - now));
			apb_logf("apb burst-end id=%d activations=%d next_quiet=%dms",
				g_apb_burst_id, g_apb_burst_done, quiet_ms);
			g_apb_next_at = now + static_cast<std::uint64_t>(quiet_ms);
		}

		apb_logf("apb activate target=%s d=%.1f trigger=%s pattern=%s method=%d intensity=%d next_in=%dms burst_id=%d burst_idx=%d gap_ms=%d",
			target->name.c_str(), distance, trigger, pattern_name, method, intensity,
			static_cast<int>(g_apb_next_at - now),
			g_apb_burst_id, g_apb_burst_done, static_cast<int>(gap_ms));
	}

	bool scan_workspace(deepwoken::snapshot_t& s)
	{
		s = {};
		s.sequence = now_ms();

		if (!game::workspace.address)
			return false;

		s.local_valid = local_state(s.local_position, s.local_health, s.local_max_health);

		// --- mobs ---------------------------------------------------
		g_dbg_live_children = -1; // -1 = no Workspace.Live child found this scan
		const rbx::instance_t live = game::workspace.find_first_child("Live");
		if (live.address)
		{
			const std::vector<rbx::instance_t> children = live.get_children<rbx::instance_t>();
			g_dbg_live_children = static_cast<int>(children.size());

			for (const rbx::instance_t& child : children)
			{
				if (!child.address)
					continue;
				if (child.address == game::local_character.address)
					continue;
				if (child.address == game::local_player.address)
					continue;

				const std::string raw_name = child.get_name();
				if (raw_name.empty() || raw_name == "unknown")
					continue;

				const std::string lowered = lower_copy(raw_name);
				if (lowered.find("watcher") != std::string::npos)
					continue;

				const rbx::instance_t hrp = child.find_first_child("HumanoidRootPart");
				if (!hrp.address)
					continue;

				primitive_data_t primitive{};
				if (!read_primitive(hrp, primitive))
					continue;

				deepwoken::entity_t entity{};
				entity.instance = child;
				entity.name = display_name_from(raw_name);
				entity.position = primitive.position;

				const math::matrix3 rotation = memory->read<math::matrix3>(
					primitive.primitive + Offsets::Primitive::Rotation);
				entity.facing = rotation.forward();
				const float facing_length = entity.facing.length();
				entity.facing_valid = std::isfinite(entity.facing.x)
					&& std::isfinite(entity.facing.y)
					&& std::isfinite(entity.facing.z)
					&& facing_length > 0.001f && facing_length < 2.0f;
				if (settings::deepwoken::esp_mobs || settings::deepwoken::esp_skeleton)
					entity.bounds = stable_character_box(child, primitive.position, primitive.size);
				if (settings::deepwoken::esp_skeleton)
					fill_skeleton(child, entity);

				if (s.local_valid)
					entity.distance = entity.position.distance(s.local_position);

				const rbx::instance_t humanoid = child.find_first_child("Humanoid");
				if (humanoid.address)
				{
					entity.has_humanoid = true;
					entity.health = memory->read<float>(humanoid.address + Offsets::Humanoid::Health);
					entity.max_health = memory->read<float>(humanoid.address + Offsets::Humanoid::MaxHealth);
					if (!std::isfinite(entity.health) || entity.health < 0.f)
						entity.health = 0.f;
					if (!std::isfinite(entity.max_health) || entity.max_health < 0.f)
						entity.max_health = 0.f;
				}

				s.mobs.push_back(std::move(entity));
			}
		}

		// --- thrown props (chests) ----------------------------------
		const rbx::instance_t thrown = game::workspace.find_first_child("Thrown");
		if (thrown.address)
		{
			for (const rbx::instance_t& child : thrown.get_children<rbx::instance_t>())
			{
				if (!child.address)
					continue;

				const std::string raw_name = child.get_name();
				const std::string lowered = lower_copy(raw_name);

				const bool has_lid = child.find_first_child("Lid").address != 0;
				const bool is_chest = has_lid
					|| lowered.find("chest") != std::string::npos
					|| lowered.find("crate") != std::string::npos
					|| lowered.find("cache") != std::string::npos;
				const bool is_campfire = lowered.find("campfire") != std::string::npos;

				if (!is_chest && !is_campfire)
					continue;

				deepwoken::entity_t entity{};
				entity.instance = child;
				entity.name = display_name_from(raw_name);
				if (settings::deepwoken::esp_chests || settings::deepwoken::esp_campfires)
					entity.bounds = compute_bounds(child, 2);

				if (entity.bounds.valid)
				{
					entity.position = {
						(entity.bounds.min.x + entity.bounds.max.x) * 0.5f,
						(entity.bounds.min.y + entity.bounds.max.y) * 0.5f,
						(entity.bounds.min.z + entity.bounds.max.z) * 0.5f
					};
				}
				else if (!find_any_position(child, entity.position, 2))
				{
					continue;
				}

				if (s.local_valid)
					entity.distance = entity.position.distance(s.local_position);

				if (is_campfire)
					s.campfires.push_back(std::move(entity));
				else
					s.chests.push_back(std::move(entity));
			}
		}

		// --- destructibles (campfires) ------------------------------
		const rbx::instance_t destructibles = game::workspace.find_first_child("Destructibles");
		if (destructibles.address)
		{
			for (const rbx::instance_t& child : destructibles.get_children<rbx::instance_t>())
			{
				if (!child.address)
					continue;

				const std::string raw_name = child.get_name();
				if (lower_copy(raw_name).find("campfire") == std::string::npos)
					continue;

				deepwoken::entity_t entity{};
				entity.instance = child;
				entity.name = display_name_from(raw_name);
				if (settings::deepwoken::esp_chests || settings::deepwoken::esp_campfires)
					entity.bounds = compute_bounds(child, 2);

				if (entity.bounds.valid)
				{
					entity.position = {
						(entity.bounds.min.x + entity.bounds.max.x) * 0.5f,
						(entity.bounds.min.y + entity.bounds.max.y) * 0.5f,
						(entity.bounds.min.z + entity.bounds.max.z) * 0.5f
					};
				}
				else if (!find_any_position(child, entity.position, 2))
				{
					continue;
				}

				if (s.local_valid)
					entity.distance = entity.position.distance(s.local_position);

				s.campfires.push_back(std::move(entity));
			}
		}

		std::sort(s.mobs.begin(), s.mobs.end(), [](const deepwoken::entity_t& a, const deepwoken::entity_t& b)
		{
			return a.distance < b.distance;
		});
		std::sort(s.chests.begin(), s.chests.end(), [](const deepwoken::entity_t& a, const deepwoken::entity_t& b)
		{
			return a.distance < b.distance;
		});
		std::sort(s.campfires.begin(), s.campfires.end(), [](const deepwoken::entity_t& a, const deepwoken::entity_t& b)
		{
			return a.distance < b.distance;
		});

		return true;
	}

	void automation_tick(deepwoken::snapshot_t& s)
	{
		if (!settings::deepwoken::ap_breaker && !settings::deepwoken::auto_assassinate)
		{
			g_pending.clear();
			g_pending_clicks.clear();
			mouse_left_up();
			mouse_right_up();
			return;
		}

		if (!input_allowed())
		{
			g_pending.clear();
			g_pending_clicks.clear();
			mouse_left_up();
			mouse_right_up();
			return;
		}

		assassination_tick(s);
		apb_tick(s);
	}

	ImU32 color_from(const float rgba[4], float alpha_multiplier = 1.f)
	{
		const float a = std::clamp(rgba[3] * alpha_multiplier, 0.f, 1.f);
		return IM_COL32(
			static_cast<int>(std::clamp(rgba[0], 0.f, 1.f) * 255.f),
			static_cast<int>(std::clamp(rgba[1], 0.f, 1.f) * 255.f),
			static_cast<int>(std::clamp(rgba[2], 0.f, 1.f) * 255.f),
			static_cast<int>(a * 255.f));
	}

	bool project_bounds(const deepwoken::box_t& bounds,
		const math::matrix4& view,
		const math::vector2& dims,
		ImVec2& out_min,
		ImVec2& out_max)
	{
		if (!bounds.valid)
			return false;

		const math::vector3 corners[8] = {
			{ bounds.min.x, bounds.min.y, bounds.min.z },
			{ bounds.max.x, bounds.min.y, bounds.min.z },
			{ bounds.min.x, bounds.max.y, bounds.min.z },
			{ bounds.max.x, bounds.max.y, bounds.min.z },
			{ bounds.min.x, bounds.min.y, bounds.max.z },
			{ bounds.max.x, bounds.min.y, bounds.max.z },
			{ bounds.min.x, bounds.max.y, bounds.max.z },
			{ bounds.max.x, bounds.max.y, bounds.max.z },
		};

		float left = 1.0e9f, top = 1.0e9f, right = -1.0e9f, bottom = -1.0e9f;
		int projected = 0;

		for (const math::vector3& corner : corners)
		{
			math::vector2 screen{};
			if (!game::visengine.world_to_screen(corner, screen, dims, view))
				continue;

			left = (std::min)(left, screen.x);
			top = (std::min)(top, screen.y);
			right = (std::max)(right, screen.x);
			bottom = (std::max)(bottom, screen.y);
			++projected;
		}

		if (projected < 4 || right - left < 2.f || bottom - top < 2.f)
			return false;

		// Clamp to the render target so huge off-screen boxes don't explode.
		out_min = ImVec2((std::max)(left, -64.f), (std::max)(top, -64.f));
		out_max = ImVec2((std::min)(right, dims.x + 64.f), (std::min)(bottom, dims.y + 64.f));
		return true;
	}

	void draw_corner_box(ImDrawList* draw, const ImVec2& min, const ImVec2& max, ImU32 color, float thickness)
	{
		const float width = max.x - min.x;
		const float height = max.y - min.y;
		const float corner_w = (std::min)(width * 0.24f, 13.0f);
		const float corner_h = (std::min)(height * 0.18f, 13.0f);

		draw->AddLine(ImVec2(min.x, min.y), ImVec2(min.x + corner_w, min.y), color, thickness);
		draw->AddLine(ImVec2(min.x, min.y), ImVec2(min.x, min.y + corner_h), color, thickness);
		draw->AddLine(ImVec2(max.x, min.y), ImVec2(max.x - corner_w, min.y), color, thickness);
		draw->AddLine(ImVec2(max.x, min.y), ImVec2(max.x, min.y + corner_h), color, thickness);
		draw->AddLine(ImVec2(min.x, max.y), ImVec2(min.x + corner_w, max.y), color, thickness);
		draw->AddLine(ImVec2(min.x, max.y), ImVec2(min.x, max.y - corner_h), color, thickness);
		draw->AddLine(ImVec2(max.x, max.y), ImVec2(max.x - corner_w, max.y), color, thickness);
		draw->AddLine(ImVec2(max.x, max.y), ImVec2(max.x, max.y - corner_h), color, thickness);

		draw->AddRect(min, max, (color & 0x00FFFFFF) | 0x25000000, 0.f, 0, 1.f);
	}

	void draw_label(ImDrawList* draw, const ImVec2& pos, ImU32 color, const char* text)
	{
		draw->AddText(ImVec2(pos.x + 1.f, pos.y + 1.f), IM_COL32(0, 0, 0, 190), text);
		draw->AddText(pos, color, text);
	}

	void draw_entity_esp(const deepwoken::entity_t& entity,
		const math::matrix4& view,
		const math::vector2& dims,
		const float color[4],
		bool health_bar)
	{
		ImVec2 min{}, max{};
		if (!project_bounds(entity.bounds, view, dims, min, max))
			return;

		const ImU32 base = color_from(color);
		const float box_height = max.y - min.y;
		const float box_width = max.x - min.x;

		if (box_width < 2.f || box_height < 2.f)
			return;

		draw_corner_box(ImGui::GetBackgroundDrawList(), min, max, base, 1.5f);

		if (entity.has_humanoid && settings::deepwoken::esp_skeleton)
		{
			static const int links[][2] = {
				{ 0, 1 }, { 1, 2 }, { 2, 11 },
				{ 1, 3 }, { 3, 4 }, { 1, 5 }, { 5, 6 },
				{ 2, 7 }, { 7, 8 }, { 2, 9 }, { 9, 10 }
			};

			for (const auto& link : links)
			{
				if (!entity.bone_valid[link[0]] || !entity.bone_valid[link[1]])
					continue;

				math::vector2 a{}, b{};
				if (!game::visengine.world_to_screen(entity.bones[link[0]], a, dims, view))
					continue;
				if (!game::visengine.world_to_screen(entity.bones[link[1]], b, dims, view))
					continue;

				ImGui::GetBackgroundDrawList()->AddLine(
					ImVec2(a.x, a.y), ImVec2(b.x, b.y), base, 1.4f);
			}
		}

		if (settings::deepwoken::esp_tracers)
		{
			ImGui::GetBackgroundDrawList()->AddLine(
				ImVec2(dims.x * 0.5f, dims.y),
				ImVec2(min.x + box_width * 0.5f, max.y),
				color_from(settings::deepwoken::tracer_color, 0.85f), 1.2f);
		}

		if (settings::deepwoken::esp_names)
		{
			char text[160];
			if (settings::deepwoken::esp_distance && entity.distance >= 0.f)
				snprintf(text, sizeof(text), "%s  [%dm]", entity.name.c_str(), static_cast<int>(entity.distance));
			else
				snprintf(text, sizeof(text), "%s", entity.name.c_str());

			const ImVec2 size = ImGui::CalcTextSize(text);
			draw_label(ImGui::GetBackgroundDrawList(),
				ImVec2(min.x + (box_width - size.x) * 0.5f, min.y - size.y - 4.f),
				base, text);
		}

		if (entity.has_humanoid && entity.max_health > 0.f)
		{
			const float fraction = std::clamp(entity.health / entity.max_health, 0.f, 1.f);
			const float bar_top = max.y + 4.f;
			const ImU32 bar_color = fraction > 0.5f
				? IM_COL32(120, 235, 150, 235)
				: (fraction > 0.25f ? IM_COL32(255, 205, 100, 235) : IM_COL32(255, 95, 95, 235));

			ImGui::GetBackgroundDrawList()->AddRectFilled(
				ImVec2(min.x - 1.f, bar_top - 1.f),
				ImVec2(max.x + 1.f, bar_top + 4.f),
				IM_COL32(0, 0, 0, 140));

			ImGui::GetBackgroundDrawList()->AddRectFilled(
				ImVec2(min.x, bar_top),
				ImVec2(min.x + box_width * fraction, bar_top + 3.f),
				bar_color);

			if (settings::deepwoken::esp_health && box_width > 46.f)
			{
				char hp_text[48];
				snprintf(hp_text, sizeof(hp_text), "%.0f / %.0f", entity.health, entity.max_health);
				draw_label(ImGui::GetBackgroundDrawList(),
					ImVec2(min.x + (box_width - ImGui::CalcTextSize(hp_text).x) * 0.5f, bar_top + 5.f),
					IM_COL32(215, 220, 235, 220), hp_text);
			}
		}
		else if (health_bar)
		{
			// Chests / campfires get a subtle baseline marker instead of a healthbar.
			ImGui::GetBackgroundDrawList()->AddLine(
				ImVec2(min.x, max.y + 3.f),
				ImVec2(max.x, max.y + 3.f),
				color_from(color, 0.6f), 1.f);
		}
	}

	const char* game_label_value = "Deepwoken";
}

namespace deepwoken
{
	bool active()
	{
		return game::is_deepwoken;
	}

	const char* game_label()
	{
		return game_label_value;
	}

	snapshot_t snapshot()
	{
		std::lock_guard<std::mutex> lock(g_snapshot_mtx);
		return g_snapshot;
	}

	void run()
	{
		snapshot_t working{};
		std::uint64_t next_scan = 0;
		std::uint64_t last_scan_ms = 0;
		g_last_window_lookup = 0;

		while (true)
		{
			// A C++ exception escaping this detached thread function calls
			// std::terminate -> abort() and kills the whole overlay. The
			// scan/cue paths operate on untrusted game memory, so guard the
			// whole iteration: drop mouse buttons, breathe, retry next tick.
			try
			{
			if (!active())
			{
				mouse_left_up();
				mouse_right_up();
				g_pending_clicks.clear();
				g_pending.clear(); // stale presses must not fire on re-activation
				sleep_ms(750);
				continue;
			}


			// Debug enable edge: one header line with the effective
			// settings, so a returned log shows what was actually on.
			{
				static bool was_ap_breaker_debug = false;
				if (settings::deepwoken::ap_breaker_debug && !was_ap_breaker_debug)
				{
					apb_logf("enabled ap_breaker=%d assassinate=%d anim_container_off=0x%llx",
						settings::deepwoken::ap_breaker ? 1 : 0,
						settings::deepwoken::auto_assassinate ? 1 : 0,
						static_cast<unsigned long long>(Offsets::Animator::ActiveAnimations));
				}
				was_ap_breaker_debug = settings::deepwoken::ap_breaker_debug;
			}

			// Heartbeat (ap_breaker_debug only, every 5s): proves the loop is alive
			// and shows pipeline counts even when no cue ever fires. Placed at
			// loop top so it reports last-completed scan/tick state even if
			// this iteration's scan throws (the catch below logs that too).
			{
				static std::uint64_t last_heartbeat = 0;
				const std::uint64_t hb_now = now_ms();
				if (settings::deepwoken::ap_breaker_debug && hb_now - last_heartbeat >= 5000)
				{
					last_heartbeat = hb_now;
					apb_logf("heartbeat local_valid=%d input_allowed=%d menu=%d mobs=%zu chests=%zu campfires=%zu live_children=%d tracks_window=%d zero_track_enemies_window=%d no_animator_window=%d container=persisted=0x%llx discovered=0x%llx discovery_done=%d discovery_attempts=%d discovery_best=%zu animator_cache=%zu animator_discoveries=%d last_scan=%llums workspace=0x%llx",
						working.local_valid ? 1 : 0,
						input_allowed() ? 1 : 0,
						Menu::m_bMenuVisible ? 1 : 0,
						working.mobs.size(), working.chests.size(), working.campfires.size(),
						g_dbg_live_children, g_dbg_tracks_last_tick,
						g_dbg_zero_track_enemies, g_dbg_no_animator,
						static_cast<unsigned long long>(Offsets::Animator::ActiveAnimations),
						static_cast<unsigned long long>(g_anim_discovered_off),
						g_anim_discovery_done ? 1 : 0,
						g_dbg_discovery_attempts, g_dbg_discovery_best_tracks,
						g_animator_cache.size(), g_dbg_animator_discoveries,
						static_cast<unsigned long long>(last_scan_ms),
						static_cast<unsigned long long>(game::workspace.address));
					g_dbg_tracks_last_tick = 0;
					g_dbg_zero_track_enemies = 0;
					g_dbg_no_animator = 0;
				}
			}

			// Dispatch due reactions every iteration (~8ms), independent of
			// scan cadence, so press times track their scheduled due time.
			process_pending();

			movement_tick();

			const std::uint64_t now = now_ms();

			if (now >= next_scan)
			{
				const std::uint64_t scan_started = now_ms();
				if (scan_workspace(working))
				{
					{
						std::lock_guard<std::mutex> lock(g_snapshot_mtx);
						g_snapshot = working;
					}

					automation_tick(working);
				}
				else
				{
					apb_log_throttled("scan-failed", 5000,
						"scan_workspace failed workspace=0x%llx",
						static_cast<unsigned long long>(game::workspace.address));
				}
				last_scan_ms = now_ms() - scan_started;

				// Reaction-relevant modes scan tighter: detection latency is
				// bounded by the scan period, and many table delays are
				// 250-400ms. The playhead subtraction in the cue tick removes
				// already-elapsed clip time, but a tick that runs after the
				// clip (or its hit) has passed cannot recover it.
				const bool reaction_relevant = settings::deepwoken::ap_breaker;
				next_scan = now + (reaction_relevant
					? random_int(25, 45)
					: random_int(85, 125));
			}

			sleep_ms(8);
			}
			catch (const std::exception& e)
			{
				// Logged (throttled): a silent catch here previously made a
				// throwing scan/cue path indistinguishable from an idle one.
				static std::uint64_t last_exc_log = 0;
				const std::uint64_t exc_now = now_ms();
				if (exc_now - last_exc_log >= 5000)
				{
					last_exc_log = exc_now;
					const char* what = "unavailable";
					try { what = e.what(); } catch (...) {}
					apb_logf("worker exception type=%s what=%s (loop continues)",
						typeid(e).name(), what);
				}
				mouse_left_up();
				mouse_right_up();
				sleep_ms(50);
			}
			catch (...)
			{
				static std::uint64_t last_exc_log = 0;
				const std::uint64_t exc_now = now_ms();
				if (exc_now - last_exc_log >= 5000)
				{
					last_exc_log = exc_now;
					apb_logf("worker unknown exception (loop continues)");
				}
				mouse_left_up();
				mouse_right_up();
				sleep_ms(50);
			}
		}
	}

	void render_visuals()
	{
		if (!active())
			return;

		if (!game::visengine.address)
			return;

		const snapshot_t s = snapshot();
		if (s.mobs.empty() && s.chests.empty() && s.campfires.empty())
			return;

		const math::matrix4 view = game::visengine.get_viewmatrix();
		const math::vector2 dims = game::visengine.get_dimensions();
		if (dims.x <= 1.f || dims.y <= 1.f)
			return;


		if (settings::deepwoken::esp_chests)
		{
			for (const entity_t& chest : s.chests)
			{
				if (chest.distance > settings::deepwoken::esp_max_distance)
					continue;
				draw_entity_esp(chest, view, dims, settings::deepwoken::chest_color, false);
			}
		}

		if (settings::deepwoken::esp_campfires)
		{
			for (const entity_t& campfire : s.campfires)
			{
				if (campfire.distance > settings::deepwoken::esp_max_distance)
					continue;
				draw_entity_esp(campfire, view, dims, settings::deepwoken::campfire_color, false);
			}
		}

		if (settings::deepwoken::esp_mobs)
		{
			for (const entity_t& mob : s.mobs)
			{
				if (mob.distance > settings::deepwoken::esp_max_distance)
					continue;
				draw_entity_esp(mob, view, dims, settings::deepwoken::mob_color, true);
			}
		}
	}

	// Combat-page sections (AP breaker + auto assassination).
	// Split out of the old tabbed draw_menu() for the flat UI (Phase F);
	// control bodies are verbatim, only the subtab wrapper was removed.
	void draw_combat_menu()
	{
		ImGui::TextDisabled("External combat - reads Workspace.Live, sends input only");
		ImGui::Separator();

		ImGui::TextDisabled("AP breaker (external input feints, default off)");
		ImAdd::CheckBox("AP Breaker", &settings::deepwoken::ap_breaker);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Disrupts an opponent's auto-parry timing with timed M1->M2 feints or roll/jump movement. SendInput only - no fake animations are played (external client cannot load animations). Fires only on a facing, in-range target that is not currently attacking.");
		if (settings::deepwoken::ap_breaker)
		{
			ImAdd::SliderInt("APB Method (0=Feint 1=Move 2=Mixed)", &settings::deepwoken::ap_breaker_method, 0, 2, "%d");
			ImAdd::SliderInt("APB Intensity", &settings::deepwoken::ap_breaker_intensity, 1, 10, "%d");
			ImAdd::SliderFloat("APB Range", &settings::deepwoken::ap_breaker_range, 3.f, 30.f, "%.0f");
			ImAdd::CheckBox("Break On Idle", &settings::deepwoken::apb_break_on_idle);
			ImAdd::CheckBox("Break After Attack", &settings::deepwoken::apb_break_on_after);
			ImAdd::CheckBox("Varying Patterns", &settings::deepwoken::apb_varying);
			keybind::keybind_selector("Roll Key", &settings::deepwoken::roll_key);
		}

		ImAdd::CheckBox("AP Breaker Debug Log", &settings::deepwoken::ap_breaker_debug);
		ImGui::SameLine();
		ImGui::TextDisabled("(?)");
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Logs AP-breaker activations, skip reasons and a 5s heartbeat to deepwoken-apbreaker.log next to NIGHTFALL.exe. Enable for a test fight, then send the log back.");

		ImAdd::CheckBox("Auto Assassination", &settings::deepwoken::auto_assassinate);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Taps Execute (B) when standing behind a target. External version cannot verify unawareness.");
		if (settings::deepwoken::auto_assassinate)
		{
			ImAdd::SliderFloat("Assassinate Range", &settings::deepwoken::assassinate_range, 3.f, 30.f, "%.1f");
			ImAdd::CheckBox("Require Behind", &settings::deepwoken::assassinate_require_behind);
			ImAdd::SliderInt("Assassinate Cooldown", &settings::deepwoken::assassinate_cooldown_ms, 1000, 15000, "%d ms");
			keybind::keybind_selector("Execute Key", &settings::deepwoken::assassinate_key);
		}
		ImGui::Separator();
		ImGui::TextDisabled("Stealers (act on the player you are spectating via the in-game leaderboard)");
		{
			cache::entity_t sel{};
			bool found = false;
			if (settings::playerlist::is_spectating && !settings::playerlist::spectate_target_name.empty())
			{
				std::lock_guard<std::mutex> lock(cache::mtx);
				for (const auto& e : cache::cached_players)
				{
					if (e.name == settings::playerlist::spectate_target_name) { sel = e; found = true; break; }
				}
			}
			if (!found)
			{
				ImGui::TextDisabled("Spectate someone via the in-game leaderboard first");
			}
			else
			{
				if (ImAdd::ButtonAccent("Steal Build", ImVec2(ImGui::GetContentRegionAvail().x, 0)))
				{
					try
					{
						const std::string report = stealers::steal_build_report(sel);
						stealers::write_report_file(sel.name, "build", report);
						ImGui::SetClipboardText(report.c_str());
					}
					catch (...) {}
				}
				if (ImAdd::ButtonAccent("Steal Hair ID", ImVec2(ImGui::GetContentRegionAvail().x, 0)))
				{
					try
					{
						const std::string report = stealers::steal_hair_report(sel);
						stealers::write_report_file(sel.name, "hair", report);
						ImGui::SetClipboardText(report.c_str());
					}
					catch (...) {}
				}
			}
		}

	}

	// Visuals-page Deepwoken ESP section (was draw_menu subtab 1).
	void draw_dw_visuals_menu()
	{
		ImGui::TextDisabled("Overlay visuals");
		ImGui::Separator();

		ImAdd::CheckBox("Mob ESP", &settings::deepwoken::esp_mobs);
		ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth());
		ImAdd::ColorEdit4("##mob_color", settings::deepwoken::mob_color);

		ImAdd::CheckBox("Chest ESP", &settings::deepwoken::esp_chests);
		ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth());
		ImAdd::ColorEdit4("##chest_color", settings::deepwoken::chest_color);

		ImAdd::CheckBox("Campfire ESP", &settings::deepwoken::esp_campfires);
		ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth());
		ImAdd::ColorEdit4("##campfire_color", settings::deepwoken::campfire_color);

		ImGui::Spacing();
		ImAdd::CheckBox("Names", &settings::deepwoken::esp_names);
		ImAdd::CheckBox("Distance", &settings::deepwoken::esp_distance);
		ImAdd::CheckBox("Health Bars", &settings::deepwoken::esp_health);
		ImAdd::CheckBox("Skeleton", &settings::deepwoken::esp_skeleton);
		ImAdd::CheckBox("Tracers", &settings::deepwoken::esp_tracers);
		if (settings::deepwoken::esp_tracers)
		{
			ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth());
			ImAdd::ColorEdit4("##tracer_color", settings::deepwoken::tracer_color);
		}
		ImAdd::SliderFloat("Max Distance", &settings::deepwoken::esp_max_distance, 50.f, 3000.f, "%.0f");
	}
}
