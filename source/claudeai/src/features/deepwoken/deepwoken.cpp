#define IMGUI_DEFINE_MATH_OPERATORS

#include "deepwoken.h"
#include "parry_db.h"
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

	std::FILE* anim_log_file()
	{
		// Magic static: initialization is thread-safe even if a future
		// caller logs from another thread (the old tried-flag was not).
		static std::FILE* file = []() -> std::FILE* {
			std::FILE* f = nullptr;
			if (fopen_s(&f, "deepwoken-anim.log", "a") != 0)
				return nullptr;
			return f;
		}();
		return file;
	}

	// -----------------------------------------------------------------
	// auto-parry diagnostics (settings::deepwoken::parry_debug, default off)
	// One line per cue decision / skip reason / dispatch, appended to
	// deepwoken-parry.log next to the exe. Every line is flushed.
	// -----------------------------------------------------------------
	std::FILE* parry_log_file()
	{
		// Magic static: thread-safe one-time lazy open (the old tried-flag
		// was a plain bool mutated without synchronization).
		static std::FILE* file = []() -> std::FILE* {
			char path[MAX_PATH]{};
			DWORD len = GetModuleFileNameA(nullptr, path, MAX_PATH);
			std::string full = "deepwoken-parry.log";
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

	void parry_logf(const char* fmt, ...)
	{
		if (!settings::deepwoken::parry_debug)
			return;
		std::FILE* file = parry_log_file();
		if (!file)
			return;
		std::fprintf(file, "%llu PARRY ",
			static_cast<unsigned long long>(now_ms()));
		va_list args;
		va_start(args, fmt);
		std::vfprintf(file, fmt, args);
		va_end(args);
		std::fprintf(file, "\n");
		std::fflush(file);
	}

	// Same, but at most once per key per interval_ms (flood-prone skips).
	void parry_log_throttled(const std::string& key, std::uint64_t interval_ms, const char* fmt, ...)
	{
		if (!settings::deepwoken::parry_debug)
			return;
		static std::unordered_map<std::string, std::uint64_t> last;
		const std::uint64_t now = now_ms();
		const auto it = last.find(key);
		if (it != last.end() && now - it->second < interval_ms)
			return;
		last[key] = now;
		std::FILE* file = parry_log_file();
		if (!file)
			return;
		std::fprintf(file, "%llu PARRY ", static_cast<unsigned long long>(now));
		va_list args;
		va_start(args, fmt);
		std::vfprintf(file, fmt, args);
		va_end(args);
		std::fprintf(file, "\n");
		std::fflush(file);
	}

	// True when our last parry press is still inside the game's parry
	// cooldown: a successful parry chains only for 0.3s, otherwise the next
	// press cannot register for 1.2s. Pressing anyway is a guaranteed whiff.
	bool parry_on_cooldown(std::uint64_t last_parry_at)
	{
		if (!last_parry_at)
			return false;
		const std::uint64_t dt = now_ms() - last_parry_at;
		if (dt > 120000) // stale timestamp (clock/state reset)
			return false;
		return dt > 300 && dt < 1175;
	}

	// --- parry-pipeline diagnostics (worker thread only) ------------------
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
	// clear-all on overflow, plus age pruning (30s unseen) in the cue
	// tick. A stale entry left by a reused address can only add a wasted
	// holder scan - the per-animator zero-yield trigger re-discovers.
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
			parry_log_throttled("idempty", 5000,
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
		if (g_animator_cache.find(animator.address) == g_animator_cache.end()
			&& g_animator_cache.size() >= 64)
			g_animator_cache.clear();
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
		// Per-Animator discovery trigger: this Animator yields nothing from
		// persisted+global+own holders, or its own discovery has never run.
		// First encounter resolves immediately (own retry clock, 5s), not
		// after global-retry delays. The !discovered clause also keeps a
		// locomotion-only persisted yield from starving out own discovery.
		const bool need_discovery = out.empty() || !acache.discovered;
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
			parry_log_throttled("discovery-attempt", 15000,
				"discovery attempt=%d animator=0x%llx trigger=%s holders_tried=%d candidates=%llu track_class_ok=%llu anim_ptr_ok=%llu anim_accept_ok=%llu accepted=%llu sample=%s best=%s",
				g_dbg_discovery_attempts, trigger_zero ? "peranim-zero" : "peranim-first",
				static_cast<unsigned long long>(animator.address), holders_tried,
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
				acache.best_off = best_off;
				acache.discovered = true;
				g_anim_discovered_off = best_off;
				g_anim_discovery_done = true;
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
				parry_logf("anim container: discovered animator+0x%llx for animator=0x%llx (%zu tracks, %zu candidate fields, %d extra holders; persisted=0x%llx tracks=%zu)",
					static_cast<unsigned long long>(best_off),
					static_cast<unsigned long long>(animator.address), best_tracks,
					found.size(), extra_count,
					static_cast<unsigned long long>(container_off), out.size());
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

	void animation_tick(const deepwoken::snapshot_t& s)
	{
		if (!settings::deepwoken::anim_debug || !Offsets::Animator::ActiveAnimations)
			return;

		static std::uint64_t last_log = 0;
		const std::uint64_t now = now_ms();
		if (now - last_log < 200)
			return;
		last_log = now;

		std::vector<const deepwoken::entity_t*> close;
		for (const deepwoken::entity_t& e : s.mobs)
		{
			if (!e.has_humanoid || e.distance <= 0.1f || e.distance > 35.f)
				continue;
			close.push_back(&e);
		}
		if (close.empty())
			return;
		std::sort(close.begin(), close.end(),
			[](const deepwoken::entity_t* a, const deepwoken::entity_t* b)
			{ return a->distance < b->distance; });
		if (close.size() > 4)
			close.resize(4);

		std::FILE* file = anim_log_file();
		if (!file)
			return;
		static std::unordered_map<std::uint64_t, std::string> last_sig;
		for (const deepwoken::entity_t* e : close)
		{
			const std::vector<active_anim_t> anims = read_active_animations(e->instance);
			if (anims.empty())
				continue;

			std::string sig;
			for (const active_anim_t& a : anims)
			{
				sig += a.id.empty() ? "?" : a.id;
				sig += '@';
			}

			std::string& previous = last_sig[e->instance.address];
			if (previous == sig)
				continue;
			previous = sig;

			std::fprintf(file, "%llu %-24s d=%.1f hp=%.0f",
				static_cast<unsigned long long>(now),
				e->name.c_str(), e->distance, e->health);
			for (const active_anim_t& a : anims)
				std::fprintf(file, " | t=%.2f s=%.2f p=%d l=%d %s",
					a.time, a.speed, a.playing ? 1 : 0, a.looped ? 1 : 0,
					a.id.empty() ? "?" : a.id.c_str());
			std::fprintf(file, "\n");
			std::fflush(file);
		}
	}

	// -----------------------------------------------------------------
	// input
	// -----------------------------------------------------------------
	// responsive=true is for time-critical queued reactions (parry/dodge):
	// the press edge matters and a human-scale 35-85ms hold would block the
	// worker thread and delay every other due press behind it. A short
	// 14-30ms tap still reads as a tap (parry fires on keydown).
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

		const int actual_hold = responsive
			? (settings::deepwoken::legit_mode ? random_int(14, 30) : hold_ms)
			: (settings::deepwoken::legit_mode ? random_int(35, 85) : hold_ms);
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

		const int actual_hold = settings::deepwoken::legit_mode
			? random_int(40, 90)
			: hold_ms;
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

		const int actual_hold = settings::deepwoken::legit_mode
			? random_int(35, 85)
			: hold_ms;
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
		if (!settings::deepwoken::require_foreground)
			return true;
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
	bool break_meter_ratio(float& ratio)
	{
		ratio = 0.f;
		if (!game::local_character.address)
			return false;

		const rbx::instance_t meter = game::local_character.find_first_child("BreakMeter");
		if (!meter.address)
			return false;

		float value = memory->read<float>(meter.address + Offsets::Misc::Value);
		if (!std::isfinite(value) || std::fabs(value) > 100000.f)
		{
			const rbx::instance_t value_child = meter.find_first_child("Value");
			if (!value_child.address)
				return false;
			value = memory->read<float>(value_child.address + Offsets::Misc::Value);
			if (!std::isfinite(value) || std::fabs(value) > 100000.f)
				return false;
		}

		float maximum = 0.f;
		const rbx::instance_t max_child = meter.find_first_child("MaxValue");
		if (max_child.address)
		{
			maximum = memory->read<float>(max_child.address + Offsets::Misc::Value);
			if (!std::isfinite(maximum) || maximum <= 0.f)
				maximum = 0.f;
		}

		if (maximum <= 0.f)
			maximum = 100.f;

		ratio = std::clamp(value / maximum, 0.f, 1.f);
		return true;
	}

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
	bool local_humanoid_state(std::uint16_t& state)
	{
		if (!game::local_character.address)
			return false;

		const rbx::instance_t humanoid = game::local_character.find_first_child("Humanoid");
		if (!humanoid.address)
			return false;

		state = rbx::humanoid_t{ humanoid.address }.get_state();
		return state < 64;
	}

	bool local_airborne()
	{
		std::uint16_t state = 0;
		if (!local_humanoid_state(state))
			return false;
		return state == 3 || state == 5;
	}

	void write_velocity_zero(std::uintptr_t primitive)
	{
		if (!primitive)
			return;

		const math::vector3 zero{ 0.f, 0.f, 0.f };
		memory->write<math::vector3>(primitive + Offsets::Primitive::AssemblyLinearVelocity, zero);
		memory->write<math::vector3>(primitive + Offsets::Primitive::AssemblyAngularVelocity, zero);
	}

	void teleport_primitive(std::uintptr_t primitive, const math::vector3& target)
	{
		if (!primitive)
			return;

		// Repetition mirrors the write loop used by the LT2 support module: the
		// replication layer overwrites a single write, so nudge it a few times.
		for (int i = 0; i < 96; ++i)
		{
			memory->write<math::vector3>(primitive + Offsets::Primitive::Position, target);
			write_velocity_zero(primitive);
		}
	}

	void teleport_local(const math::vector3& target)
	{
		const std::uint64_t hrp = local_hrp_address();
		if (!hrp)
			return;

		const std::uintptr_t primitive = memory->read<std::uintptr_t>(hrp + Offsets::BasePart::Primitive);
		teleport_primitive(primitive, target);
	}

	// Server-Safe Mode is intentionally opinionated: it keeps the Deepwoken
	// module on the input-only path and switches off every feature that produces
	// replicated position/velocity writes. A user can still disable it from the
	// Stealth tab, but the safe posture is the default and survives restarts.
	void enforce_safe_mode()
	{
		if (!settings::deepwoken::safe_mode)
			return;

		settings::deepwoken::input_only = true;
		settings::deepwoken::legit_mode = true;
		settings::deepwoken::spam_parry = false;
		settings::deepwoken::farm_teleport = false;
		settings::deepwoken::bring_mobs = false;

		// Keep the visible timing knobs within a plausible human range even if
		// an old config contains a machine-speed value.
		if (settings::deepwoken::attack_interval_ms < 160)
			settings::deepwoken::attack_interval_ms = 160;
		if (settings::deepwoken::reaction_miss_percent < 8)
			settings::deepwoken::reaction_miss_percent = 8;

		settings::movement::noclip::enabled = false;
		settings::movement::speedhack::enabled = false;
		settings::movement::jumphack::enabled = false;
		settings::movement::flyhack::enabled = false;
		settings::movement::no_fall::enabled = false;
		settings::movement::infinite_jump::enabled = false;
		settings::movement::nojumpcooldown::enabled = false;
		settings::movement::tickrate::enabled = false;
		settings::movement::gravity::enabled = false;
		settings::exploits::freezeplayer::enabled = false;
	}

	std::uint64_t g_next_no_fall = 0;
	std::uint64_t g_next_infinite_jump = 0;

	// Deepwoken movement helpers ported from the Project Rain movement tab.
	// No Fall is a write, so it is disabled by Input-Only/Safe Mode. Infinite
	// Jump is implemented as synthetic SPACE taps instead of writing
	// Humanoid.Jump, which keeps it on the same input path as a real player.
	void movement_tick()
	{
		const bool no_fall = settings::movement::no_fall::enabled
			&& !settings::deepwoken::input_only;
		const bool infinite_jump = settings::movement::infinite_jump::enabled;
		if (!no_fall && !infinite_jump)
			return;

		const std::uint64_t now = now_ms();

		if (no_fall)
		{
			const std::uint64_t hrp = local_hrp_address();
			if (hrp && !settings::movement::flyhack::enabled && now >= g_next_no_fall)
			{
				const std::uintptr_t primitive = memory->read<std::uintptr_t>(hrp + Offsets::BasePart::Primitive);
				if (primitive)
				{
					math::vector3 velocity = memory->read<math::vector3>(
						primitive + Offsets::Primitive::AssemblyLinearVelocity);

					if (std::isfinite(velocity.y) && velocity.y < -55.0f)
					{
						// Kill lethal fall speed but leave normal jumps alone.
						// A single throttled write is much less noisy than the
						// previous multi-write loop running at loop frequency.
						velocity.y = -12.0f;
						memory->write<math::vector3>(
							primitive + Offsets::Primitive::AssemblyLinearVelocity,
							velocity);
						g_next_no_fall = now + static_cast<std::uint64_t>(
							settings::deepwoken::legit_mode ? random_int(45, 80) : 25);
					}
				}
			}
		}

		if (infinite_jump && input_allowed()
			&& (GetAsyncKeyState(VK_SPACE) & 0x8000) != 0
			&& now >= g_next_infinite_jump)
		{
			tap_vk(VK_SPACE, 18);
			g_next_infinite_jump = now + static_cast<std::uint64_t>(
				settings::deepwoken::legit_mode ? random_int(280, 460) : 180);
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
	struct aim_candidate_t
	{
		math::vector3 world{};
		math::vector2 screen{};
		float screen_distance{ 0.f };
	};

	void consider_aim_candidate(std::vector<aim_candidate_t>& candidates,
		const math::vector3& world,
		const math::matrix4& view,
		const math::vector2& dims,
		const math::vector2& center,
		float max_screen_distance)
	{
		math::vector2 screen{};
		if (!game::visengine.world_to_screen(world, screen, dims, view))
			return;

		const float dx = screen.x - center.x;
		const float dy = screen.y - center.y;
		const float distance = std::sqrt(dx * dx + dy * dy);
		if (distance > max_screen_distance)
			return;

		candidates.push_back({ world, screen, distance });
	}

	void aim_tick(const deepwoken::snapshot_t& s)
	{
		if (!settings::deepwoken::aim_assist)
			return;
		if (!input_allowed() || !game::visengine.address)
			return;

		if (settings::deepwoken::aim_require_attack)
		{
			const bool attacking = settings::deepwoken::auto_attack
				|| settings::deepwoken::auto_farm
				|| (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
			if (!attacking)
				return;
		}

		static std::uint64_t next_aim = 0;
		const std::uint64_t now = now_ms();
		if (now < next_aim)
			return;
		next_aim = now + (settings::deepwoken::legit_mode ? random_int(24, 42) : 12);

		const math::matrix4 view = game::visengine.get_viewmatrix();
		const math::vector2 dims = game::visengine.get_dimensions();
		if (dims.x <= 1.f || dims.y <= 1.f)
			return;

		const math::vector2 center{ dims.x * 0.5f, dims.y * 0.5f };
		std::vector<aim_candidate_t> candidates;
		candidates.reserve(24);

		if (settings::deepwoken::aim_target_mobs)
		{
			for (const deepwoken::entity_t& mob : s.mobs)
			{
				if (!mob.has_humanoid || mob.health <= 0.f)
					continue;
				if (mob.distance > settings::deepwoken::combat_range)
					continue;

				math::vector3 aim_point = mob.position;
				aim_point.y += 1.2f;
				if (mob.bounds.valid)
				{
					aim_point.x = (mob.bounds.min.x + mob.bounds.max.x) * 0.5f;
					aim_point.z = (mob.bounds.min.z + mob.bounds.max.z) * 0.5f;
					aim_point.y = mob.bounds.max.y - 0.3f;
				}

				consider_aim_candidate(candidates, aim_point, view, dims, center,
					settings::deepwoken::aim_fov);
			}
		}

		if (settings::deepwoken::aim_target_players && game::players.address)
		{
			for (rbx::player_t& player : game::players.get_children<rbx::player_t>())
			{
				if (!player.address || player.address == game::local_player.address)
					continue;

				const std::string name = player.get_name();
				if (settings::deepwoken::aim_ignore_whitelist
					&& settings::playerlist::is_whitelisted(name))
					continue;

				const rbx::model_instance_t model = player.get_model_instance();
				if (!model.address)
					continue;

				const rbx::instance_t humanoid = model.find_first_child("Humanoid");
				if (humanoid.address)
				{
					const float health = memory->read<float>(humanoid.address + Offsets::Humanoid::Health);
					if (std::isfinite(health) && health <= 0.f)
						continue;
				}

				const rbx::instance_t head = model.find_first_child("Head");
				const rbx::instance_t root = model.find_first_child("HumanoidRootPart");

				primitive_data_t primitive{};
				if (head.address)
				{
					if (!read_primitive(head, primitive))
						continue;
				}
				else if (root.address)
				{
					if (!read_primitive(root, primitive))
						continue;
					primitive.position.y += 1.4f;
				}
				else
				{
					continue;
				}

				consider_aim_candidate(candidates, primitive.position, view, dims, center,
					settings::deepwoken::aim_fov);
			}
		}

		if (settings::deepwoken::aim_target_mobs && settings::deepwoken::aim_target_players)
		{
			// Mobs and players compete purely on screen distance.
		}

		if (candidates.empty())
			return;

		const aim_candidate_t* best = &candidates.front();
		for (const aim_candidate_t& candidate : candidates)
		{
			if (candidate.screen_distance < best->screen_distance)
				best = &candidate;
		}

		const float delta_x = best->screen.x - center.x;
		const float delta_y = best->screen.y - center.y;
		if (std::fabs(delta_x) < 2.f && std::fabs(delta_y) < 2.f)
			return;

		const float smooth = (std::max)(1.2f, settings::deepwoken::aim_smooth);
		int dx = static_cast<int>(std::lround(delta_x / smooth));
		int dy = static_cast<int>(std::lround(delta_y / smooth));

		if (settings::deepwoken::legit_mode)
		{
			dx += random_int(-1, 1);
			dy += random_int(-1, 1);
			if (random_int(0, 99) < 2)
				return;
		}

		dx = std::clamp(dx, -70, 70);
		dy = std::clamp(dy, -70, 70);
		move_mouse_relative(dx, dy);
	}

	std::uint64_t g_roll_cancel_at = 0;

	void defense_tick(deepwoken::snapshot_t& s)
	{
		if (!input_allowed() || !s.local_valid)
			return;

		static std::uint64_t last_vent = 0;
		static std::uint64_t last_roll = 0;
		const std::uint64_t now = now_ms();

		if (settings::deepwoken::auto_vent && now - last_vent >= static_cast<std::uint64_t>(
			(std::max)(1000, settings::deepwoken::vent_cooldown_ms)))
		{
			float ratio = 0.f;
			const float threshold = std::clamp(settings::deepwoken::break_guard_percent, 1, 100) / 100.f;
			if (break_meter_ratio(ratio) && ratio >= threshold)
			{
				tap_vk(settings::deepwoken::vent_key, 22);
				last_vent = now;
			}
		}

		if (settings::deepwoken::roll_behind && settings::deepwoken::auto_dodge
			&& now - last_roll >= 900)
		{
			math::vector3 forward{};
			if (!camera_forward(forward))
				return;

			for (const deepwoken::entity_t& mob : s.mobs)
			{
				if (mob.distance > settings::deepwoken::combat_range || mob.distance < 0.1f)
					continue;

				math::vector3 direction{
					mob.position.x - s.local_position.x,
					0.f,
					mob.position.z - s.local_position.z
				};
				const float length = std::sqrt(direction.x * direction.x + direction.z * direction.z);
				if (length < 0.001f)
					continue;

				const float dot = (direction.x * forward.x + direction.z * forward.z) / length;
				if (dot < -0.25f)
				{
					tap_vk(dodge_key(), 16);
					last_roll = now;
					if (settings::deepwoken::roll_cancel)
					{
						const int delay = settings::deepwoken::legit_mode
							? settings::deepwoken::roll_cancel_delay_ms + random_int(-20, 45)
							: settings::deepwoken::roll_cancel_delay_ms;
						g_roll_cancel_at = now + static_cast<std::uint64_t>((std::max)(50, delay));
					}
					break;
				}
			}
		}
	}

	void world_tick()
	{
		static std::uint64_t next_run = 0;
		static bool fullbright_applied = false;
		static bool fov_applied = false;
		static float original_brightness = 0.f;
		static math::vector3 original_ambient{};
		static math::vector3 original_outdoor{};
		static float original_fov = 1.22173f; // 70 degrees, stored in radians

		const std::uint64_t now = now_ms();
		if (now < next_run)
			return;
		next_run = now + 250;

		if (!game::datamodel.address)
			return;

		const rbx::instance_t lighting = game::datamodel.find_first_child_by_class("Lighting");
		if (lighting.address)
		{
			if (settings::deepwoken::fullbright)
			{
				if (!fullbright_applied)
				{
					original_brightness = memory->read<float>(lighting.address + Offsets::Lighting::Brightness);
					original_ambient = memory->read<math::vector3>(lighting.address + Offsets::Lighting::Ambient);
					original_outdoor = memory->read<math::vector3>(lighting.address + Offsets::Lighting::OutdoorAmbient);
					fullbright_applied = true;
				}

				const float ambient = std::clamp(settings::deepwoken::fullbright_ambient, 0.f, 1.f);
				memory->write<float>(lighting.address + Offsets::Lighting::Brightness,
					std::clamp(settings::deepwoken::fullbright_brightness, 0.f, 10.f));
				memory->write<math::vector3>(lighting.address + Offsets::Lighting::Ambient,
					{ ambient, ambient, ambient });
				memory->write<math::vector3>(lighting.address + Offsets::Lighting::OutdoorAmbient,
					{ ambient, ambient, ambient });
			}
			else if (fullbright_applied)
			{
				memory->write<float>(lighting.address + Offsets::Lighting::Brightness, original_brightness);
				memory->write<math::vector3>(lighting.address + Offsets::Lighting::Ambient, original_ambient);
				memory->write<math::vector3>(lighting.address + Offsets::Lighting::OutdoorAmbient, original_outdoor);
				fullbright_applied = false;
			}
		}

		if (game::camera)
		{
			if (settings::deepwoken::fov_override)
			{
				if (!fov_applied)
				{
					// The engine stores Camera.FieldOfView in radians.
					original_fov = memory->read<float>(game::camera + Offsets::Camera::FieldOfView);
					if (!std::isfinite(original_fov) || original_fov < 0.2f || original_fov > 3.2f)
						original_fov = 1.22173f; // 70 degrees
					fov_applied = true;
				}

				constexpr float kDegToRad = 0.017453292519943295f;
				memory->write<float>(game::camera + Offsets::Camera::FieldOfView,
					std::clamp(settings::deepwoken::fov_value, 20.f, 120.f) * kDegToRad);
			}
			else if (fov_applied)
			{
				memory->write<float>(game::camera + Offsets::Camera::FieldOfView, original_fov);
				fov_applied = false;
			}
		}
	}


	// -----------------------------------------------------------------
	// state
	// -----------------------------------------------------------------
	std::mutex g_snapshot_mtx;
	deepwoken::snapshot_t g_snapshot{};

	std::unordered_map<std::uint64_t, std::uint64_t> g_seen_live;
	bool g_live_initialized = false;

	struct pending_t
	{
		int vk{ 0 };
		std::uint64_t due{ 0 };
	};
	std::vector<pending_t> g_pending{};

	std::uint64_t g_last_parry = 0;
	std::uint64_t g_last_dodge = 0;
	std::uint64_t g_last_attack = 0;
	std::uint64_t g_next_m1_release = 0;
	std::uint64_t g_m1_release_until = 0;
	std::uint64_t g_last_farm_tp = 0;
	std::uint64_t g_last_bring = 0;
	std::uint64_t g_next_loot_try = 0;

	// Mira combat ports.
	std::uint64_t g_last_feint = 0;
	std::uint64_t g_last_assassinate = 0;
	std::uint64_t g_last_uppercut = 0;
	std::uint64_t g_last_air_counter = 0;
	bool g_roll_key_prev = false;
	bool g_uppercut_key_prev = false;

	struct pending_click_t
	{
		bool right{ false };
		std::uint64_t due{ 0 };
	};
	std::vector<pending_click_t> g_pending_clicks{};

	std::unordered_map<std::uint64_t, std::uint64_t> g_loot_cooldown{};

	struct interact_state_t
	{
		std::uint64_t instance{ 0 };
		std::uint64_t at{ 0 };
		int remaining{ 0 };
	};
	interact_state_t g_interact{};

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
				if (it->vk == 'F')
				{
					g_last_parry = now;
					parry_logf("sent F due=%llums late=%llums",
						static_cast<unsigned long long>(it->due),
						static_cast<unsigned long long>(lateness));
				}
				else if (it->vk == dodge_key())
				{
					g_last_dodge = now;
					parry_logf("sent dodge(vk=%d) due=%llums late=%llums",
						it->vk,
						static_cast<unsigned long long>(it->due),
						static_cast<unsigned long long>(lateness));
					if (settings::deepwoken::roll_cancel)
					{
						const int delay = settings::deepwoken::legit_mode
							? settings::deepwoken::roll_cancel_delay_ms + random_int(-20, 45)
							: settings::deepwoken::roll_cancel_delay_ms;
						g_roll_cancel_at = now + static_cast<std::uint64_t>((std::max)(50, delay));
					}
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

	bool is_projectile_name(const std::string& lower_name)
	{
		static const char* kProjectileTokens[] = {
			"arrow", "bolt", "projectile", "bullet", "musket", "gunshot",
			"shot", "thrown", "dart", "javelin"
		};

		for (const char* token : kProjectileTokens)
		{
			if (lower_name.find(token) != std::string::npos)
				return true;
		}
		return false;
	}

	bool is_cue_name(const std::string& lower_name)
	{
		if (lower_name == "spikestabeff" || lower_name == "hittendril")
			return true;

		// Attack / effect objects that get replicated into Workspace.Live.
		// Mob models are excluded before this is called.
		static const char* kCueTokens[] = {
			"slash", "swing", "strike", "cast", "charge", "telegraph",
			"windup", "clash", "hitbox", "attackeff", "hiteff", "effect",
			"tendril", "spike"
		};

		for (const char* token : kCueTokens)
		{
			if (lower_name.find(token) != std::string::npos)
				return true;
		}

		// Short suffix style names used by Deepwoken: XxxEff / XxxHit.
		if (lower_name.size() > 3)
		{
			const std::string suffix = lower_name.substr(lower_name.size() - 3);
			if (suffix == "eff" || suffix == "hit")
				return true;
		}

		return false;
	}

	void react_to_cue(const std::string& name, const math::vector3& position, const deepwoken::snapshot_t& s)
	{
		if (!settings::deepwoken::cue_reactions)
			return;
		if (!settings::deepwoken::auto_parry && !settings::deepwoken::auto_dodge
			&& !settings::deepwoken::auto_air_counter)
			return;

		const std::string lower_name = lower_copy(name);

		if (s.local_valid)
		{
			const float distance = position.distance(s.local_position);
			if (distance > settings::deepwoken::combat_range)
				return;
		}

		// Air counter: M2 deflects projectiles while airborne. This is a
		// projectile-only reaction so it never competes with parry/dodge.
		if (settings::deepwoken::auto_air_counter)
		{
			const bool projectile = is_projectile_name(lower_name);

			if (projectile
				&& (settings::deepwoken::air_counter_on_ground || local_airborne()))
			{
				const std::uint64_t now = now_ms();
				if (now - g_last_air_counter >= static_cast<std::uint64_t>(
					(std::max)(120, settings::deepwoken::air_counter_cooldown_ms)))
				{
					const int jitter = settings::deepwoken::legit_mode
						? random_int(0, 40)
						: 0;
					queue_click(true, settings::deepwoken::air_counter_delay_ms + jitter);
					g_last_air_counter = now;
				}
			}
		}

		// Deliberate human error. Perfect cue coverage is the strongest
		// behavioral fingerprint of an automation client.
		const int miss_percent = settings::deepwoken::legit_mode
			? std::clamp(settings::deepwoken::reaction_miss_percent, 0, 40)
			: 0;
		if (miss_percent > 0 && random_int(0, 99) < miss_percent)
		{
			parry_logf("live-cue skip=miss-roll name=%s miss%%=%d",
				name.c_str(), miss_percent);
			return;
		}

		const int jitter = settings::deepwoken::legit_mode
			? random_int(-(std::max)(1, settings::deepwoken::parry_jitter_ms),
				(std::max)(1, settings::deepwoken::parry_jitter_ms))
			: 0;

		// Anti-breaker: a parry attempt at a high break meter usually gets
		// guard-broken instead. Mira guards this the same way.
		bool parry_blocked = false;
		if (settings::deepwoken::break_guard)
		{
			float ratio = 0.f;
			if (break_meter_ratio(ratio)
				&& ratio * 100.f >= static_cast<float>(settings::deepwoken::break_guard_percent))
			{
				parry_blocked = true;
			}
		}

		if (lower_name.find("tendril") != std::string::npos)
		{
			if (settings::deepwoken::auto_dodge)
			{
				// The reference script waits ~0.585 s for HitTendril before dodging.
				const int delay = settings::deepwoken::legit_mode ? (560 + jitter) : 585;
				queue_action(dodge_key(), delay);
			}
			return;
		}

		if (lower_name.find("spikestab") != std::string::npos)
		{
			if (settings::deepwoken::auto_parry && !parry_blocked
				&& !parry_on_cooldown(g_last_parry))
			{
				// ... and ~0.6 s for the chaser SpikeStabEff before parrying.
				const int delay = settings::deepwoken::legit_mode ? (575 + jitter) : 600;
				queue_action('F', delay);
				parry_logf("live-cue queue F name=%s delay=%dms", name.c_str(), delay);
			}
			return;
		}

		if (settings::deepwoken::auto_parry && !parry_blocked
			&& !parry_on_cooldown(g_last_parry))
		{
			queue_action('F', settings::deepwoken::parry_delay_ms + jitter);
			parry_logf("live-cue queue F name=%s delay=%dms",
				name.c_str(), settings::deepwoken::parry_delay_ms + jitter);
		}
		else if (settings::deepwoken::auto_parry)
		{
			parry_logf("live-cue skip=%s name=%s",
				parry_blocked ? "break-guard" : "parry-cd", name.c_str());
		}

		if (settings::deepwoken::auto_dodge && random_int(0, 3) == 0)
			queue_action(dodge_key(), settings::deepwoken::dodge_delay_ms + jitter);
	}

	// -----------------------------------------------------------------
	// animation-based cue detection (structural, self-calibrating)
	// -----------------------------------------------------------------
	struct cue_track_t
	{
		std::uint64_t first_seen{ 0 };
		std::uint64_t last_seen{ 0 };
		std::string id{};      // clip currently bound to this track pointer
		float last_time{ 0.f }; // playhead at previous observation
		bool has_time{ false };
	};

	struct cue_state_t
	{
		std::uint64_t first_obs{ 0 };
		std::uint64_t last_touch{ 0 };
		std::uint64_t last_cue{ 0 };
		std::unordered_map<std::uint64_t, cue_track_t> tracks;
		std::unordered_map<std::string, std::uint64_t> baseline;
	};

	// 1.0 = facing the local player head-on, -1.0 = facing away.
	// Returns 1.0 when facing data is unavailable (fail-open).
	float enemy_facing_dot(const deepwoken::entity_t& e, const math::vector3& local)
	{
		if (!e.facing_valid)
			return 1.f;
		const float tx = local.x - e.position.x;
		const float tz = local.z - e.position.z;
		const float tlen = std::sqrt(tx * tx + tz * tz);
		const float flen = std::sqrt(e.facing.x * e.facing.x + e.facing.z * e.facing.z);
		if (tlen < 0.001f || flen < 0.001f)
			return 1.f;
		return (tx * e.facing.x + tz * e.facing.z) / (tlen * flen);
	}

	bool enemy_faces_local(const deepwoken::entity_t& e,
		const math::vector3& local, float min_dot)
	{
		return enemy_facing_dot(e, local) >= min_dot;
	}

	// Reacts to *new* animation tracks on nearby enemies. It learns which clips
	// each enemy keeps looping (idle/walk/run) and treats any newly spawned
	// non-locomotion track as an action cue. Works without hardcoded asset ids,
	// so it survives animation updates.
	void animation_cue_tick(const deepwoken::snapshot_t& s)
	{
		// NOTE: g_dbg_* counters accumulate across ticks and are reset by
		// the heartbeat in run() after logging (window semantics). The
		// previous per-tick reset made heartbeats read 0 whenever the last
		// tick before the heartbeat happened to skip the enemy.
		if (!settings::deepwoken::anim_cues)
			return;
		if (!s.local_valid || !input_allowed())
		{
			// Previously silent: with local_valid stuck false (or input
			// blocked) this returned every tick and the parry log contained
			// literally nothing after the enable header.
			parry_log_throttled("animtick-blocked", 5000,
				"anim tick blocked local_valid=%d input_allowed=%d menu_visible=%d require_fg=%d mobs=%zu",
				s.local_valid ? 1 : 0, input_allowed() ? 1 : 0,
				Menu::m_bMenuVisible ? 1 : 0,
				settings::deepwoken::require_foreground ? 1 : 0, s.mobs.size());
			return;
		}

		static std::unordered_map<std::uint64_t, cue_state_t> states;
		const std::uint64_t now = now_ms();
		const std::uint64_t baseline_ms = static_cast<std::uint64_t>(
			std::clamp(settings::deepwoken::anim_cue_baseline_ms, 300, 6000));
		const std::uint64_t cooldown_ms = static_cast<std::uint64_t>(
			std::clamp(settings::deepwoken::anim_cue_cooldown_ms, 50, 3000));
		const float max_range = std::clamp(settings::deepwoken::anim_cue_range, 3.f, 60.f);

		for (const deepwoken::entity_t& e : s.mobs)
		{
			if (!e.has_humanoid || e.distance < 0.6f || e.distance > max_range)
			{
				parry_log_throttled("animtick-filter", 5000,
					"anim tick filtered enemy=%s has_humanoid=%d d=%.1f range=%.1f (mobs=%zu)",
					e.name.c_str(), e.has_humanoid ? 1 : 0, e.distance, max_range, s.mobs.size());
				continue;
			}
			// Warming (round 4): no facing gate here. Track harvesting and
			// per-Animator discovery run for every in-range enemy; the
			// facing gate below only suppresses the REACTION. Previously
			// facing-failed ticks never called read_active_animations, so
			// discovery never warmed for strafed enemies (live evidence:
			// facing skips at d=5.8 with zero_track windows building).
			const std::vector<active_anim_t> anims = read_active_animations(e.instance);
			g_dbg_tracks_last_tick += static_cast<int>(anims.size());
			if (anims.empty())
			{
				++g_dbg_zero_track_enemies;
				parry_log_throttled("zero-tracks:" + e.name, 5000,
					"zero tracks enemy=%s d=%.1f (missing Animator or empty containers)",
					e.name.c_str(), e.distance);
			}
			cue_state_t& st = states[e.instance.address];
			if (!st.first_obs)
				st.first_obs = now;
			st.last_touch = now;

			std::unordered_set<std::uint64_t> present;
			// Tracks that started (or restarted) a clip this tick. A swing is
			// a newly seen track, a different clip on a reused track pointer,
			// OR the same clip replayed (playhead jumps back near zero). The
			// old code only accepted "track pointer first seen ever", so any
			// pooled/replayed AnimationTrack - i.e. every repeat swing and
			// every combo follow-up - was invisible forever.
			std::unordered_map<std::uint64_t, bool> fresh;
			int fresh_count = 0;
			for (const active_anim_t& a : anims)
			{
				if (a.id.empty() || a.track == 0)
				{
					if (a.track)
						parry_log_throttled("idempty-track", 5000,
							"track with empty asset id enemy=%s track=0x%llx t=%.2f",
							e.name.c_str(), static_cast<unsigned long long>(a.track), a.time);
					continue;
				}
				present.insert(a.track);

				bool is_new = false;
				auto it = st.tracks.find(a.track);
				if (it == st.tracks.end())
				{
					it = st.tracks.emplace(a.track, cue_track_t{}).first;
					is_new = true;
				}
				else if (it->second.id != a.id)
				{
					// Track pointer reused for a different clip.
					is_new = true;
				}
				else if (a.playing && it->second.has_time
					&& a.time < it->second.last_time - 0.08f && a.time <= 0.75f)
				{
					// Same clip replayed: playhead reset. This is how combos
					// (slash2, slash3, repeat M1) re-trigger on one track.
					is_new = true;
				}

				cue_track_t& tr = it->second;
				if (is_new)
					tr.first_seen = now;
				tr.last_seen = now;
				tr.id = a.id;
				tr.last_time = a.time;
				tr.has_time = true;
				fresh[a.track] = is_new;
				if (is_new)
					++fresh_count;

				// Known table clips are attacks by definition; never let the
				// locomotion baseline swallow them (a long windup > baseline
				// window, or a reused track pointer, used to poison an id
				// permanently for this enemy).
				if (deepwoken::find_attack_anim(a.id))
					continue;
				// Looped clips are idle/walk/run by definition, so they are
				// locomotion immediately instead of after the learning window.
				if (a.looped)
					st.baseline[a.id] = now;
				// A track that keeps playing is also locomotion/idle.
				else if (now - tr.first_seen >= baseline_ms)
					st.baseline[a.id] = now;
			}

			// If nothing reports as playing, the IsPlaying offset is likely
			// unset for this client and should not suppress every cue.
			bool any_playing = false;
			for (const active_anim_t& a : anims)
			{
				if (a.playing)
				{
					any_playing = true;
					break;
				}
			}

			// Milliseconds of clip already elapsed, at the clip's own speed.
			auto elapsed_ms_of = [](const active_anim_t& a) {
				const float sp = (a.speed > 0.05f && a.speed < 20.f) ? a.speed : 1.f;
				return std::clamp(static_cast<int>(a.time / sp * 1000.f), 0, 900);
			};

			bool cue = false;
			std::string cue_ids;
			const deepwoken::anim_time_t* cue_hit = nullptr;
			float cue_progress_s = 0.f;
			float cue_speed = 1.f;
			int cue_remaining_ms = 0;
			// First fresh track's playhead/speed regardless of table hit -
			// used to enrich unknown-id logs for later calibration.
			float cue_first_progress_s = 0.f;
			float cue_first_speed = 1.f;
			bool cue_first_set = false;
			if (now - st.first_obs >= 700)
			{
				for (const active_anim_t& a : anims)
				{
					// Only a live, one-shot clip that just started can be a swing.
					if (a.id.empty() || (any_playing && !a.playing) || a.looped
						|| a.time > 0.75f)
						continue;
					const auto fit = fresh.find(a.track);
					if (fit == fresh.end() || !fit->second)
						continue;
					const deepwoken::anim_time_t* hit = deepwoken::find_attack_anim(a.id);
					// Baseline (locomotion learning) never suppresses a known
					// attack clip; it only filters unknown fluff clips.
					if (!hit && st.baseline.find(a.id) != st.baseline.end())
						continue;
					if (!cue_first_set)
					{
						cue_first_set = true;
						cue_first_progress_s = a.time;
						cue_first_speed = a.speed;
					}
					cue = true;
					cue_ids += " ";
					cue_ids += a.id;

					if (hit)
					{
						if (hit->label && *hit->label)
						{
							cue_ids += "(";
							cue_ids += hit->label;
							cue_ids += ")";
						}
						// Several clips starting in one tick: react to the one
						// whose hit lands soonest (delay minus elapsed), not
						// the slowest. The old code preferred the maximum
						// delay, i.e. the latest possible press.
						const int tuned = hit->delay_ms >= 0
							? hit->delay_ms
							: settings::deepwoken::anim_cue_delay_ms;
						const int remaining = tuned - elapsed_ms_of(a);
						if (!cue_hit || remaining < cue_remaining_ms)
						{
							cue_hit = hit;
							cue_progress_s = a.time;
							cue_speed = a.speed;
							cue_remaining_ms = remaining;
						}
					}
				}
			}

			for (auto it = st.tracks.begin(); it != st.tracks.end();)
			{
				if (!present.count(it->first) && now - it->second.last_seen > 3000)
					it = st.tracks.erase(it);
				else
					++it;
			}

			if (!cue)
				continue;
			if (st.last_cue && now - st.last_cue < cooldown_ms)
			{
				parry_logf("skip=cue-cooldown enemy=%s ids=%s age=%llums",
					e.name.c_str(), cue_ids.c_str(),
					static_cast<unsigned long long>(now - st.last_cue));
				continue;
			}
			// Facing gates the REACTION only (harvesting/discovery already
			// ran above - warming). Fresh tracks seen while facing failed
			// are not retroactively cued on later ticks (fresh is one-tick).
			if (!enemy_faces_local(e, s.local_position, settings::deepwoken::anim_cue_facing_dot))
			{
				parry_log_throttled("facing:" + e.name, 3000,
					"skip=facing enemy=%s d=%.1f dot=%.2f need>=%.2f fresh=%d ids=%s (harvested/warmed, reaction gated)",
					e.name.c_str(), e.distance,
					enemy_facing_dot(e, s.local_position),
					settings::deepwoken::anim_cue_facing_dot, fresh_count, cue_ids.c_str());
				continue;
			}

			// last_cue is only stamped when an action is actually queued
			// below; stamping it here used to consume the cooldown even when
			// a later gate (unknown-id, range, miss roll, break guard)
			// dropped the reaction, and with the old first-seen logic the
			// swing could never be re-cued.

			if (std::FILE* file = anim_log_file())
			{
				std::fprintf(file, "%llu ANIMCUE %-22s d=%.1f hp=%.0f%s\n",
					static_cast<unsigned long long>(now), e.name.c_str(), e.distance,
					e.health, cue_ids.c_str());
				std::fflush(file);
			}

			if (!settings::deepwoken::auto_parry && !settings::deepwoken::auto_dodge)
			{
				parry_logf("skip=no-auto-parry/dodge enemy=%s d=%.1f ids=%s",
					e.name.c_str(), e.distance, cue_ids.c_str());
				continue;
			}

			// Unknown clips are usually fluff, taunts or new moves; unless the
			// user opts in they should not trigger a blind parry.
			if (!cue_hit && settings::deepwoken::anim_known_only)
			{
				parry_logf("skip=unknown-id enemy=%s d=%.1f ids=%s progress=%.2fs speed=%.2f known_only=1",
					e.name.c_str(), e.distance, cue_ids.c_str(),
					cue_first_progress_s, cue_first_speed);
				continue;
			}

			// Every table entry carries the distance its timing was tuned for.
			if (cue_hit && cue_hit->range > 0
				&& e.distance > static_cast<float>(cue_hit->range))
			{
				parry_logf("skip=range enemy=%s d=%.1f > table_range=%d ids=%s",
					e.name.c_str(), e.distance, cue_hit->range, cue_ids.c_str());
				continue;
			}

			if (settings::deepwoken::legit_mode)
			{
				const int miss = std::clamp(settings::deepwoken::reaction_miss_percent, 0, 40);
				if (miss > 0 && random_int(0, 99) < miss)
				{
					parry_logf("skip=miss-roll enemy=%s miss%%=%d ids=%s",
						e.name.c_str(), miss, cue_ids.c_str());
					continue;
				}
			}

			bool parry_blocked = false;
			float break_ratio = 0.f;
			bool break_read = false;
			if (settings::deepwoken::break_guard)
			{
				if (break_meter_ratio(break_ratio))
				{
					break_read = true;
					if (break_ratio * 100.f >= static_cast<float>(settings::deepwoken::break_guard_percent))
						parry_blocked = true;
				}
			}
			if (parry_blocked)
				parry_logf("parry=blocked-by-break-guard enemy=%s break=%.0f%% ids=%s",
					e.name.c_str(), break_ratio * 100.f, cue_ids.c_str());

			// Symmetric jitter: the old 0..+jitter roll could only ever press
			// LATE relative to the calibrated hit time.
			const int jitter_cap = settings::deepwoken::legit_mode
				? (std::max)(1, settings::deepwoken::parry_jitter_ms) : 0;
			const int jitter = jitter_cap ? random_int(-jitter_cap, jitter_cap) : 0;
			const int bias = std::clamp(settings::deepwoken::anim_cue_bias_ms, -300, 500);

			int parry_ms = settings::deepwoken::anim_cue_delay_ms + jitter;
			int dodge_ms = settings::deepwoken::dodge_delay_ms + jitter;
			bool want_parry = settings::deepwoken::auto_parry;
			bool want_dodge = settings::deepwoken::auto_dodge
				&& random_int(0, 3) == 0;

			// Log-only timing evidence (no behavior change): how far into
			// the clip we already were vs the tuned delay. A future
			// late-first-seen threshold must be decided from this data,
			// not guessed - the 0.70s-progress Slash3 send was unproven.
			int tuned_effective = settings::deepwoken::anim_cue_delay_ms;
			int elapsed_effective = 0;
			if (cue_hit)
			{
				// A calibrated delay is the time from clip start to the hit, so
				// the key press itself must wait exactly that long.
				const int tuned = cue_hit->delay_ms >= 0
					? cue_hit->delay_ms
					: settings::deepwoken::anim_cue_delay_ms;
				// Playhead already elapsed, at the clip's own speed (a
				// slowed/speeded track reaches its hit earlier/later in
				// wall-clock time than raw TimePosition suggests).
				const float sp = (cue_speed > 0.05f && cue_speed < 20.f) ? cue_speed : 1.f;
				const int elapsed = std::clamp(
					static_cast<int>(cue_progress_s / sp * 1000.f), 0, 900);
				tuned_effective = tuned;
				elapsed_effective = elapsed;
				parry_ms = tuned - elapsed + bias + jitter;
				dodge_ms = tuned - elapsed + bias + jitter;

				if (cue_hit->action == deepwoken::anim_action::dodge)
				{
					// Grabs and unblockables cannot be parried; dodge instead.
					want_parry = false;
					want_dodge = settings::deepwoken::auto_dodge;
				}
				else if (cue_hit->action == deepwoken::anim_action::parry)
				{
					want_parry = settings::deepwoken::auto_parry;
					want_dodge = false;
				}
			}

			parry_ms = (std::max)(0, parry_ms);
			dodge_ms = (std::max)(0, dodge_ms);

			if (std::FILE* file = anim_log_file())
			{
				std::fprintf(file, "%llu ANIMACT %-22s parry=%dms dodge=%dms action=%s\n",
					static_cast<unsigned long long>(now), e.name.c_str(), parry_ms, dodge_ms,
					!cue_hit ? "unknown"
						: cue_hit->action == deepwoken::anim_action::dodge ? "dodge"
						: cue_hit->action == deepwoken::anim_action::parry ? "parry" : "either");
				std::fflush(file);
			}

			// Own parry cooldown: presses inside (0.3s chain, 1.2s CD) cannot
			// register in game, so queueing one only wastes the swing's slot.
			const bool on_parry_cd = want_parry && parry_on_cooldown(g_last_parry);
			if (on_parry_cd)
				parry_logf("skip=parry-cd enemy=%s last_parry_age=%llums ids=%s",
					e.name.c_str(),
					static_cast<unsigned long long>(now - g_last_parry), cue_ids.c_str());

			const bool do_parry = want_parry && !parry_blocked && !on_parry_cd;
			parry_logf("decision enemy=%s d=%.1f dot=%.2f ids=%s known=%s tuned=%dms progress=%.2fs speed=%.2f progress_ms=%d tuned_ms=%d overshoot_ms=%d bias=%d jitter=%d -> parry=%dms dodge=%dms queueF=%d queueDodge=%d break=%s%.0f%%",
				e.name.c_str(), e.distance,
				enemy_facing_dot(e, s.local_position), cue_ids.c_str(),
				cue_hit ? (cue_hit->label && *cue_hit->label ? cue_hit->label : cue_hit->id) : "none",
				cue_hit ? cue_hit->delay_ms : -1, cue_progress_s, cue_speed,
				cue_hit ? elapsed_effective
					: static_cast<int>(cue_first_progress_s * 1000.f),
				tuned_effective,
				cue_hit ? (elapsed_effective - tuned_effective) : 0,
				bias, jitter,
				parry_ms, dodge_ms, do_parry ? 1 : 0, want_dodge ? 1 : 0,
				break_read ? "" : "unread/", break_ratio * 100.f);

			if (do_parry)
			{
				queue_action('F', parry_ms);
				st.last_cue = now;
			}
			if (want_dodge)
			{
				queue_action(dodge_key(), dodge_ms);
				st.last_cue = now;
			}
		}

		for (auto it = states.begin(); it != states.end();)
		{
			if (now - it->second.last_touch > 10000)
				it = states.erase(it);
			else
				++it;
		}

		// Prune per-Animator container cache entries unseen for 30s
		// (character despawned / client transition). Bounded clear-all at
		// insert time is the hard cap; this keeps stale keys from
		// accumulating across a long session.
		for (auto it = g_animator_cache.begin(); it != g_animator_cache.end();)
		{
			if (now - it->second.last_seen > 30000)
				it = g_animator_cache.erase(it);
			else
				++it;
		}
	}

	void process_live_cues(const deepwoken::snapshot_t& s, const std::vector<rbx::instance_t>& live_children)
	{
		std::unordered_map<std::uint64_t, std::uint64_t> next_seen;
		next_seen.reserve(live_children.size() * 2 + 8);

		for (const rbx::instance_t& child : live_children)
		{
			if (!child.address)
				continue;

			next_seen.emplace(child.address, now_ms());

			if (!g_live_initialized)
				continue;

			if (g_seen_live.find(child.address) != g_seen_live.end())
				continue;

			// Mobs are character models; only non-character children are cues.
			if (child.find_first_child("Humanoid").address)
				continue;

			const std::string name = child.get_name();
			if (name.empty() || name == "unknown")
				continue;

			const std::string lower_name = lower_copy(name);
			if (!is_cue_name(lower_name) && !is_projectile_name(lower_name))
				continue;

			math::vector3 position = s.local_position;
			if (!find_any_position(child, position, 1) && !s.local_valid)
				continue;

			react_to_cue(name, position, s);
		}

		g_seen_live.swap(next_seen);
		g_live_initialized = true;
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

	void run_loot_and_campfire(const deepwoken::snapshot_t& s)
	{
		const std::uint64_t now = now_ms();
		if (now < g_next_loot_try)
			return;

		const deepwoken::entity_t* target = nullptr;
		bool is_chest = false;

		if (settings::deepwoken::auto_loot)
		{
			for (const deepwoken::entity_t& chest : s.chests)
			{
				if (chest.distance > settings::deepwoken::loot_range)
					continue;
				const auto it = g_loot_cooldown.find(chest.instance.address);
				if (it != g_loot_cooldown.end() && it->second > now)
					continue;

				target = &chest;
				is_chest = true;
				break;
			}
		}

		if (!target && settings::deepwoken::auto_campfire)
		{
			for (const deepwoken::entity_t& campfire : s.campfires)
			{
				if (campfire.distance > settings::deepwoken::loot_range)
					continue;
				const auto it = g_loot_cooldown.find(campfire.instance.address);
				if (it != g_loot_cooldown.end() && it->second > now)
					continue;

				target = &campfire;
				is_chest = false;
				break;
			}
		}

		if (!target)
			return;

		// Input-only mode cannot move to the chest; only interact if it is in reach.
		if (settings::deepwoken::input_only && target->distance > 9.f)
			return;

		// Don't yank the player away mid-fight.
		if (!s.mobs.empty() && s.mobs.front().distance < 22.f)
			return;

		if (!settings::deepwoken::input_only)
		{
			math::vector3 destination = target->position;
			destination.y += is_chest ? 2.8f : 2.2f;
			teleport_local(destination);
		}

		g_interact.instance = target->instance.address;
		g_interact.at = now + 260;
		g_interact.remaining = (std::max)(1, settings::deepwoken::loot_presses);
		g_next_loot_try = now + 1400;
	}

	void process_interact(const deepwoken::snapshot_t& s)
	{
		if (!g_interact.remaining)
			return;

		const std::uint64_t now = now_ms();
		if (now < g_interact.at)
			return;

		if (!input_allowed())
		{
			g_interact.at = now + 150;
			return;
		}

		tap_vk('E', 24);
		--g_interact.remaining;
		g_interact.at = now + 380 + random_int(0, settings::deepwoken::legit_mode ? 160 : 20);

		if (g_interact.remaining <= 0)
		{
			g_loot_cooldown[g_interact.instance] = now + 30'000;
			g_interact = {};
		}
	}

	void run_combat(deepwoken::snapshot_t& s)
	{
		const std::uint64_t now = now_ms();
		const bool allowed = input_allowed();

		if (!allowed)
		{
			mouse_left_up();
			mouse_right_up();
			g_pending_clicks.clear();
			g_roll_key_prev = (GetAsyncKeyState(settings::deepwoken::roll_key) & 0x8000) != 0;
			g_uppercut_key_prev = (GetAsyncKeyState(settings::deepwoken::uppercut_key) & 0x8000) != 0;
			return;
		}

		// Due queued clicks/keys are dispatched by process_pending() on every
		// worker-loop iteration; see there. (Previously dispatched only here,
		// i.e. once per scan tick, which made parry timing miss by up to a
		// full scan period plus scan duration.)

		// --- roll cancel ------------------------------------------------
		if (settings::deepwoken::roll_cancel)
		{
			const int roll_key = settings::deepwoken::roll_key;
			const bool down = roll_key > 0 && (GetAsyncKeyState(roll_key) & 0x8000) != 0;
			if (down && !g_roll_key_prev)
			{
				const int delay = settings::deepwoken::legit_mode
					? settings::deepwoken::roll_cancel_delay_ms + random_int(-20, 45)
					: settings::deepwoken::roll_cancel_delay_ms;
				g_roll_cancel_at = now + static_cast<std::uint64_t>((std::max)(50, delay));
			}
			g_roll_key_prev = down;

			if (g_roll_cancel_at && now >= g_roll_cancel_at)
			{
				click_left(14);
				g_roll_cancel_at = 0;
			}
		}
		else
		{
			g_roll_cancel_at = 0;
		}

		// --- auto uppercut ----------------------------------------------
		bool uppercut_pressed = false;
		if (settings::deepwoken::auto_uppercut && settings::deepwoken::uppercut_on_crouch)
		{
			const int key = settings::deepwoken::uppercut_key;
			const bool down = key > 0 && (GetAsyncKeyState(key) & 0x8000) != 0;
			uppercut_pressed = down && !g_uppercut_key_prev;
			g_uppercut_key_prev = down;
		}

		if (settings::deepwoken::auto_uppercut
			&& now - g_last_uppercut >= static_cast<std::uint64_t>(
				(std::max)(400, settings::deepwoken::uppercut_cooldown_ms)))
		{
			const bool trigger = settings::deepwoken::uppercut_on_crouch
				? uppercut_pressed
				: true;

			if (trigger)
			{
				float uppercut_distance = -1.f;
				deepwoken::entity_t* uppercut_target = nearest_mob(
					s, settings::deepwoken::uppercut_range, uppercut_distance);

				const bool target_ok = uppercut_target && uppercut_distance >= 0.f
					&& (!s.local_valid
						|| facing_target(s.local_position, uppercut_target->position, 0.2f));

				if (target_ok)
				{
					tap_vk(VK_SPACE, 16);
					queue_click(false, settings::deepwoken::uppercut_delay_ms);
					g_last_uppercut = now;
				}
			}
		}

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

		// --- proximity air counter (midair or opted-in on ground) ------
		if (settings::deepwoken::auto_air_counter
			&& (settings::deepwoken::air_counter_on_ground || local_airborne())
			&& now - g_last_air_counter >= static_cast<std::uint64_t>(
				(std::max)(120, settings::deepwoken::air_counter_cooldown_ms)))
		{
			float counter_distance = -1.f;
			deepwoken::entity_t* counter_target = nearest_mob(
				s, settings::deepwoken::air_counter_range, counter_distance);
			if (counter_target && counter_distance >= 0.f)
			{
				click_right(14);
				g_last_air_counter = now;
			}
		}

		float nearest_distance = -1.f;
		deepwoken::entity_t* target = nearest_mob(s, settings::deepwoken::combat_range, nearest_distance);
		(void)target;

		// Rhythm fallback: tap parry at a fixed interval while a mob is close.
		bool pending_parry = false;
		for (const pending_t& pending : g_pending)
		{
			if (pending.vk == 'F')
			{
				pending_parry = true;
				break;
			}
		}

		if (settings::deepwoken::auto_parry && settings::deepwoken::spam_parry && !pending_parry && nearest_distance >= 0.f)
		{
			const int interval = settings::deepwoken::legit_mode
				? settings::deepwoken::spam_interval_ms + random_int(-35, 45)
				: settings::deepwoken::spam_interval_ms;

			if (now - g_last_parry >= static_cast<std::uint64_t>((std::max)(80, interval)))
			{
				tap_vk('F', 16);
				g_last_parry = now;
			}
		}

		// Queued cue reactions: dispatched by process_pending() (see above).

		// Attack / farm.
		const bool wants_attack = settings::deepwoken::auto_attack || settings::deepwoken::auto_farm;

		// Auto Feint works both for our own auto-attacks and for a manual M1
		// the user is holding: cancel the current swing with M2.
		bool feinted_this_tick = false;
		if (settings::deepwoken::auto_feint
			&& now - g_last_feint >= static_cast<std::uint64_t>(
				(std::max)(400, settings::deepwoken::feint_cooldown_ms)))
		{
			const bool manual_attack = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
			if (wants_attack || manual_attack)
			{
				float feint_distance = -1.f;
				deepwoken::entity_t* feint_target = nearest_mob(
					s, settings::deepwoken::attack_range, feint_distance);
				const bool target_ok = feint_target && feint_distance >= 0.f
					&& (!s.local_valid
						|| facing_target(s.local_position, feint_target->position));

				if (target_ok
					&& random_int(0, 99) < std::clamp(settings::deepwoken::feint_chance_percent, 0, 100))
				{
					if (!manual_attack)
					{
						mouse_left_up();
						click_left(14);
					}

					const int delay = settings::deepwoken::legit_mode
						? settings::deepwoken::feint_delay_ms + random_int(-15, 30)
						: settings::deepwoken::feint_delay_ms;
					queue_click(true, delay);
					g_last_feint = now;
					g_last_attack = now;
					feinted_this_tick = true;
				}
			}
		}

		if (wants_attack && !feinted_this_tick)
		{
			float attack_distance = -1.f;
			deepwoken::entity_t* attack_target = nearest_mob(s, settings::deepwoken::attack_range, attack_distance);

			const bool attack_facing = attack_target && s.local_valid
				? facing_target(s.local_position, attack_target->position)
				: true;
			const bool pause_attack = settings::deepwoken::legit_mode
				&& random_int(0, 99) < 4;

			if (attack_target && attack_distance >= 0.f && attack_facing && !pause_attack)
			{
				if (settings::deepwoken::m1_hold)
				{
					// M1-hold with short, randomized releases. Endless perfectly
					// continuous M1 is both unnatural and easy to spot.
					if (now >= g_next_m1_release)
					{
						g_m1_release_until = now + static_cast<std::uint64_t>(random_int(60, 180));
						g_next_m1_release = now + static_cast<std::uint64_t>(random_int(2500, 6000));
					}

					if (now < g_m1_release_until)
						mouse_left_up();
					else
						mouse_left_down();
				}
				else
				{
					mouse_left_up();

					const int interval = settings::deepwoken::legit_mode
						? settings::deepwoken::attack_interval_ms + random_int(-25, 55)
						: settings::deepwoken::attack_interval_ms;

					if (now - g_last_attack >= static_cast<std::uint64_t>((std::max)(60, interval)))
					{
						click_left(14);
						g_last_attack = now;
					}
				}
			}
			else
			{
				mouse_left_up();
			}
		}
		else
		{
			mouse_left_up();
		}

		// Teleport farm.
		if (settings::deepwoken::auto_farm && settings::deepwoken::farm_teleport && !settings::deepwoken::input_only)
		{
			const int interval = settings::deepwoken::legit_mode
				? settings::deepwoken::farm_interval_ms + random_int(0, 90)
				: settings::deepwoken::farm_interval_ms;

			if (now - g_last_farm_tp >= static_cast<std::uint64_t>((std::max)(80, interval)))
			{
				float farm_distance = -1.f;
				deepwoken::entity_t* farm_target = nearest_mob(s, settings::deepwoken::farm_range, farm_distance);
				if (farm_target)
				{
					const rbx::instance_t hrp = farm_target->instance.find_first_child("HumanoidRootPart");
					primitive_data_t primitive{};
					if (hrp.address && read_primitive(hrp, primitive))
					{
						const math::vector3 mob_position = primitive.position;
						math::vector3 destination = mob_position;
						destination.y += 1.2f;

						math::vector3 forward{};
						if (camera_forward(forward))
						{
							const float distance = (std::max)(2.5f, settings::deepwoken::farm_offset);
							destination.x -= forward.x * distance;
							destination.z -= forward.z * distance;
						}

						teleport_local(destination);
						g_last_farm_tp = now;
					}
				}
			}
		}
	}

	void run_bring_mobs(const deepwoken::snapshot_t& s)
	{
		if (!settings::deepwoken::bring_mobs || settings::deepwoken::input_only)
			return;

		const std::uint64_t now = now_ms();
		if (now - g_last_bring < 350)
			return;

		g_last_bring = now;
		if (!s.local_valid)
			return;

		int index = 0;
		for (const deepwoken::entity_t& mob : s.mobs)
		{
			if (mob.distance > settings::deepwoken::bring_range)
				continue;

			const rbx::instance_t hrp = mob.instance.find_first_child("HumanoidRootPart");
			primitive_data_t primitive{};
			if (!hrp.address || !read_primitive(hrp, primitive))
				continue;

			const float angle = static_cast<float>(index) * 1.7f;
			math::vector3 destination = s.local_position;
			destination.x += std::cos(angle) * settings::deepwoken::bring_distance;
			destination.z += std::sin(angle) * settings::deepwoken::bring_distance;
			destination.y += 1.0f;

			teleport_primitive(primitive.primitive, destination);
			++index;
			if (index >= 30)
				break;
		}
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
			process_live_cues(s, children);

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

	void prune_loot_cooldowns()
	{
		const std::uint64_t now = now_ms();
		for (auto it = g_loot_cooldown.begin(); it != g_loot_cooldown.end();)
		{
			if (it->second <= now)
				it = g_loot_cooldown.erase(it);
			else
				++it;
		}
	}

	void automation_tick(deepwoken::snapshot_t& s)
	{
		if (!settings::deepwoken::auto_parry
			&& !settings::deepwoken::auto_dodge
			&& !settings::deepwoken::auto_attack
			&& !settings::deepwoken::auto_farm
			&& !settings::deepwoken::auto_loot
			&& !settings::deepwoken::auto_campfire
			&& !settings::deepwoken::bring_mobs
			&& !settings::deepwoken::auto_feint
			&& !settings::deepwoken::auto_assassinate
			&& !settings::deepwoken::auto_uppercut
			&& !settings::deepwoken::auto_air_counter
			&& !settings::deepwoken::roll_cancel)
		{
			g_pending.clear();
			g_pending_clicks.clear();
			mouse_left_up();
			mouse_right_up();
			return;
		}

		if (settings::deepwoken::panic_low_health
			&& s.local_valid
			&& s.local_max_health > 0.f
			&& s.local_health > 0.f
			&& (s.local_health / s.local_max_health) * 100.f <= settings::deepwoken::panic_health)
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

		run_combat(s);
		run_bring_mobs(s);
		run_loot_and_campfire(s);
		process_interact(s);
		prune_loot_cooldowns();
	}

	// -----------------------------------------------------------------
	// ESP helpers
	// -----------------------------------------------------------------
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

			enforce_safe_mode();

			// Parry-debug enable edge: one header line with the effective
			// settings, so a returned log shows what was actually on.
			{
				static bool was_parry_debug = false;
				if (settings::deepwoken::parry_debug && !was_parry_debug)
				{
					parry_logf("enabled auto_parry=%d auto_dodge=%d anim_cues=%d known_only=%d cue_cooldown=%dms bias=%dms fallback_delay=%dms range=%.1f facing_dot=%.2f safe=%d legit=%d miss%%=%d break_guard=%d@%d%% require_fg=%d anim_container_off=0x%llx",
						settings::deepwoken::auto_parry ? 1 : 0,
						settings::deepwoken::auto_dodge ? 1 : 0,
						settings::deepwoken::anim_cues ? 1 : 0,
						settings::deepwoken::anim_known_only ? 1 : 0,
						settings::deepwoken::anim_cue_cooldown_ms,
						settings::deepwoken::anim_cue_bias_ms,
						settings::deepwoken::anim_cue_delay_ms,
						settings::deepwoken::anim_cue_range,
						settings::deepwoken::anim_cue_facing_dot,
						settings::deepwoken::safe_mode ? 1 : 0,
						settings::deepwoken::legit_mode ? 1 : 0,
						settings::deepwoken::reaction_miss_percent,
						settings::deepwoken::break_guard ? 1 : 0,
						settings::deepwoken::break_guard_percent,
						settings::deepwoken::require_foreground ? 1 : 0,
						static_cast<unsigned long long>(Offsets::Animator::ActiveAnimations));
				}
				was_parry_debug = settings::deepwoken::parry_debug;
			}

			// Heartbeat (parry_debug only, every 5s): proves the loop is alive
			// and shows pipeline counts even when no cue ever fires. Placed at
			// loop top so it reports last-completed scan/tick state even if
			// this iteration's scan throws (the catch below logs that too).
			{
				static std::uint64_t last_heartbeat = 0;
				const std::uint64_t hb_now = now_ms();
				if (settings::deepwoken::parry_debug && hb_now - last_heartbeat >= 5000)
				{
					last_heartbeat = hb_now;
					parry_logf("heartbeat local_valid=%d input_allowed=%d menu=%d mobs=%zu chests=%zu campfires=%zu live_children=%d tracks_window=%d zero_track_enemies_window=%d no_animator_window=%d container=persisted=0x%llx discovered=0x%llx discovery_done=%d discovery_attempts=%d discovery_best=%zu animator_cache=%zu animator_discoveries=%d last_scan=%llums workspace=0x%llx",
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
			world_tick();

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

					animation_cue_tick(working);
					// Zero-delay reactions queued by the cue tick dispatch now,
					// not at the next loop iteration.
					process_pending();
					automation_tick(working);
					aim_tick(working);
					defense_tick(working);
					animation_tick(working);
				}
				else
				{
					parry_log_throttled("scan-failed", 5000,
						"scan_workspace failed workspace=0x%llx",
						static_cast<unsigned long long>(game::workspace.address));
				}
				last_scan_ms = now_ms() - scan_started;

				// Reaction-relevant modes scan tighter: detection latency is
				// bounded by the scan period, and many table delays are
				// 250-400ms. The playhead subtraction in the cue tick removes
				// already-elapsed clip time, but a tick that runs after the
				// clip (or its hit) has passed cannot recover it.
				const bool parry_relevant = settings::deepwoken::auto_parry
					|| settings::deepwoken::auto_dodge;
				next_scan = now + (parry_relevant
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
					parry_logf("worker exception type=%s what=%s (loop continues)",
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
					parry_logf("worker unknown exception (loop continues)");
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

		if (settings::deepwoken::aim_assist && settings::deepwoken::aim_show_fov)
		{
			ImGui::GetBackgroundDrawList()->AddCircle(
				ImVec2(dims.x * 0.5f, dims.y * 0.5f),
				settings::deepwoken::aim_fov,
				color_from(settings::deepwoken::aim_color, 0.55f),
				96, 1.2f);
		}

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

	void draw_menu()
	{
		static int subtab = 0;
		if (ImAdd::BeginChild("Deepwoken", { "Combat", "Farm", "Visuals", "Parry Dex", "Stealth" }, &subtab, ImGui::GetContentRegionAvail()))
		{
			if (subtab == 0)
			{
				ImGui::TextDisabled("External combat - reads Workspace.Live, sends input only");
				ImGui::Separator();

				{
					const bool was_auto_parry = settings::deepwoken::auto_parry;
					ImAdd::CheckBox("Auto Parry", &settings::deepwoken::auto_parry);
					// Animation reactions are the calibrated path; enabling
					// Auto Parry implies Animation Cues (checkbox below stays
					// the visible OFF switch - the user can turn it back off).
					if (!was_auto_parry && settings::deepwoken::auto_parry)
						settings::deepwoken::anim_cues = true;
				}
				if (settings::deepwoken::auto_parry)
				{
					ImAdd::SliderInt("Parry Delay", &settings::deepwoken::parry_delay_ms, 0, 800, "%d ms");
					ImAdd::SliderInt("Timing Jitter", &settings::deepwoken::parry_jitter_ms, 0, 250, "%d ms");
					ImGui::BeginDisabled(settings::deepwoken::safe_mode);
					ImAdd::CheckBox("Spam Fallback", &settings::deepwoken::spam_parry);
					ImGui::EndDisabled();
					if (settings::deepwoken::spam_parry)
						ImAdd::SliderInt("Spam Interval", &settings::deepwoken::spam_interval_ms, 120, 900, "%d ms");
				}

				ImAdd::CheckBox("Auto Dodge", &settings::deepwoken::auto_dodge);
				if (settings::deepwoken::auto_dodge)
				{
					ImAdd::SliderInt("Dodge Delay", &settings::deepwoken::dodge_delay_ms, 0, 800, "%d ms");
					keybind::keybind_selector("Dodge Key", &settings::deepwoken::roll_key);
				}

				ImAdd::CheckBox("Cue Reactions", &settings::deepwoken::cue_reactions);
				ImGui::SameLine();
				ImGui::TextDisabled("(?)");
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Watches new Workspace.Live effect objects (SpikeStabEff, HitTendril, slashes, casts) and reacts after a timing delay.");

				ImAdd::CheckBox("Animation Cues", &settings::deepwoken::anim_cues);
				ImGui::SameLine();
				ImGui::TextDisabled("(?)");
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("React to new animation tracks on nearby enemies. Learns each enemy's idle/walk loops and treats a new non-locomotion clip as an attack. Known clips use a calibrated hit delay and are parried or dodged accordingly. Needs Auto Parry and/or Auto Dodge; uses Animator.ActiveAnimations.");
				if (settings::deepwoken::anim_cues)
				{
					ImAdd::CheckBox("Known Attacks Only", &settings::deepwoken::anim_known_only);
					ImGui::SameLine();
					ImGui::TextDisabled("(?)");
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("Only react to clips found in the built-in Deepwoken timing table (250+ attacks, parry vs dodge aware). Disable to also react to unknown clips with the fallback delay below.");

					ImAdd::SliderInt("Timing Bias", &settings::deepwoken::anim_cue_bias_ms, -250, 400, "%+d ms");
					ImGui::SameLine();
					ImGui::TextDisabled("(?)");
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("Shifts every calibrated table timing. Negative = press earlier, positive = later. Tune against your ping.");

					ImAdd::SliderInt("Fallback Delay", &settings::deepwoken::anim_cue_delay_ms, 0, 600, "%d ms");
					ImGui::SameLine();
					ImGui::TextDisabled("(?)");
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("Used only for clips that are not in the timing table.");

					ImAdd::SliderFloat("Anim Cue Range", &settings::deepwoken::anim_cue_range, 3.f, 40.f, "%.0f");
					ImAdd::SliderInt("Anim Cue Cooldown", &settings::deepwoken::anim_cue_cooldown_ms, 50, 1500, "%d ms");
				}

				ImAdd::CheckBox("Parry Debug Log", &settings::deepwoken::parry_debug);
				ImGui::SameLine();
				ImGui::TextDisabled("(?)");
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Logs every auto-parry decision and skip reason to deepwoken-parry.log next to NIGHTFALL.exe. Enable for a test fight, then send the log back.");

				ImAdd::CheckBox("Animation Telemetry", &settings::deepwoken::anim_debug);
				ImGui::SameLine();
				ImGui::TextDisabled("(?)");
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Read-only. Logs nearby enemies' playing animation ids/playheads to deepwoken-anim.log. Sends no input. Needs Animator.ActiveAnimations recovered by the offsets daemon.");

				ImAdd::CheckBox("Auto Attack (M1)", &settings::deepwoken::auto_attack);
				if (settings::deepwoken::auto_attack)
				{
					ImAdd::CheckBox("M1 Hold (no click spam)", &settings::deepwoken::m1_hold);
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("Holds the left mouse button while a target is in attack range instead of clicking at an interval.");
				}
				ImAdd::SliderFloat("Combat Range", &settings::deepwoken::combat_range, 5.f, 150.f, "%.0f");
				ImAdd::SliderFloat("Attack Range", &settings::deepwoken::attack_range, 3.f, 40.f, "%.0f");
				ImAdd::SliderInt("Attack Interval", &settings::deepwoken::attack_interval_ms,
					settings::deepwoken::safe_mode ? 160 : 40, 800, "%d ms");
				ImAdd::CheckBox("Require Game Focus", &settings::deepwoken::require_foreground);

				ImGui::Spacing();
				ImGui::TextDisabled("Aim assist (external mouse movement)");
				ImAdd::CheckBox("Aim Assist", &settings::deepwoken::aim_assist);
				if (settings::deepwoken::aim_assist)
				{
					ImAdd::SliderFloat("FOV Radius", &settings::deepwoken::aim_fov, 20.f, 600.f, "%.0f px");
					ImAdd::SliderFloat("Smoothing", &settings::deepwoken::aim_smooth, 1.2f, 20.f, "%.1f");
					ImAdd::CheckBox("Target Players", &settings::deepwoken::aim_target_players);
					ImAdd::CheckBox("Target Mobs", &settings::deepwoken::aim_target_mobs);
					ImAdd::CheckBox("Ignore Whitelist", &settings::deepwoken::aim_ignore_whitelist);
					ImAdd::CheckBox("Only While Attacking", &settings::deepwoken::aim_require_attack);
					ImAdd::CheckBox("Show FOV Circle", &settings::deepwoken::aim_show_fov);
					ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImAdd::GetColorPickerWidth());
					ImAdd::ColorEdit4("##aim_color", settings::deepwoken::aim_color);
				}

				ImGui::Spacing();
				ImGui::TextDisabled("Defense extensions");
				ImAdd::CheckBox("Break Guard", &settings::deepwoken::break_guard);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Skips parry attempts while your break meter is above the threshold.");
				if (settings::deepwoken::break_guard)
					ImAdd::SliderInt("Break Threshold", &settings::deepwoken::break_guard_percent, 10, 95, "%d%%");

				ImAdd::CheckBox("Auto Vent", &settings::deepwoken::auto_vent);
				if (settings::deepwoken::auto_vent)
					ImAdd::SliderInt("Vent Cooldown", &settings::deepwoken::vent_cooldown_ms, 1500, 20000, "%d ms");

				ImAdd::CheckBox("Roll If Behind", &settings::deepwoken::roll_behind);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Dodges when an attacker is behind you within combat range.");

				ImGui::Spacing();
				ImGui::TextDisabled("Mira combat automation (external input only)");

				ImAdd::CheckBox("Auto Feint", &settings::deepwoken::auto_feint);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Starts a swing and cancels it with M2 to bait a parry.");
				if (settings::deepwoken::auto_feint)
				{
					ImAdd::SliderInt("Feint Chance", &settings::deepwoken::feint_chance_percent, 1, 100, "%d%%");
					ImAdd::SliderInt("Feint Delay", &settings::deepwoken::feint_delay_ms, 40, 260, "%d ms");
					ImAdd::SliderInt("Feint Cooldown", &settings::deepwoken::feint_cooldown_ms, 400, 8000, "%d ms");
				}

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

				ImAdd::CheckBox("Auto Uppercut", &settings::deepwoken::auto_uppercut);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Jumps and attacks to perform an air uppercut.");
				if (settings::deepwoken::auto_uppercut)
				{
					ImAdd::CheckBox("Only On Crouch", &settings::deepwoken::uppercut_on_crouch);
					if (settings::deepwoken::uppercut_on_crouch)
						keybind::keybind_selector("Crouch Key", &settings::deepwoken::uppercut_key);
					ImAdd::SliderFloat("Uppercut Range", &settings::deepwoken::uppercut_range, 3.f, 40.f, "%.1f");
					ImAdd::SliderInt("Uppercut Delay", &settings::deepwoken::uppercut_delay_ms, 20, 400, "%d ms");
					ImAdd::SliderInt("Uppercut Cooldown", &settings::deepwoken::uppercut_cooldown_ms, 500, 10000, "%d ms");
				}

				ImAdd::CheckBox("Auto Air Counter", &settings::deepwoken::auto_air_counter);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Right-clicks when a projectile/attack cue is detected. Works midair by default.");
				if (settings::deepwoken::auto_air_counter)
				{
					ImAdd::CheckBox("Air Counter On Ground", &settings::deepwoken::air_counter_on_ground);
					ImAdd::SliderFloat("Air Counter Range", &settings::deepwoken::air_counter_range, 5.f, 80.f, "%.0f");
					ImAdd::SliderInt("Air Counter Delay", &settings::deepwoken::air_counter_delay_ms, 0, 400, "%d ms");
					ImAdd::SliderInt("Air Counter Cooldown", &settings::deepwoken::air_counter_cooldown_ms, 150, 4000, "%d ms");
				}

				ImAdd::CheckBox("Roll Cancel", &settings::deepwoken::roll_cancel);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Taps M1 shortly after a dodge to cancel the roll recovery.");
				if (settings::deepwoken::roll_cancel)
				{
					ImAdd::SliderInt("Roll Cancel Delay", &settings::deepwoken::roll_cancel_delay_ms, 40, 600, "%d ms");
				}

				ImGui::Spacing();
				ImGui::TextDisabled("Cue delays use the reference timings:");
				ImGui::TextDisabled("SpikeStabEff -> parry @ ~0.60s, HitTendril -> dodge @ ~0.59s");
				ImGui::TextDisabled("No Fall and Infinite Jump are in the Movement tab.");
			}
			else if (subtab == 1)
			{
				ImGui::TextDisabled("Automation / loot");
				ImGui::Separator();

				ImAdd::CheckBox("Auto Farm", &settings::deepwoken::auto_farm);
				if (settings::deepwoken::auto_farm)
				{
					ImGui::BeginDisabled(settings::deepwoken::safe_mode);
					ImAdd::CheckBox("Teleport Farm", &settings::deepwoken::farm_teleport);
					ImGui::EndDisabled();
					ImAdd::SliderFloat("Farm Range", &settings::deepwoken::farm_range, 10.f, 500.f, "%.0f");
					ImAdd::SliderFloat("Farm Offset", &settings::deepwoken::farm_offset, 2.f, 20.f, "%.1f");
					ImAdd::SliderInt("Farm Interval", &settings::deepwoken::farm_interval_ms, 60, 800, "%d ms");

					if (settings::deepwoken::farm_teleport || settings::deepwoken::bring_mobs)
					{
						ImGui::Spacing();
						ImGui::TextColored(ImVec4(1.f, 0.42f, 0.38f, 1.f), "HIGH RISK");
						ImGui::TextWrapped("Teleport writes and mob pulling are server-visible. Use input-only mode for a clean, human-looking setup. NIGHTFALL never hides this trade-off.");
					}
				}

				ImGui::Spacing();
				ImAdd::CheckBox("Auto Loot (Chests)", &settings::deepwoken::auto_loot);
				if (settings::deepwoken::auto_loot)
				{
					ImAdd::SliderFloat("Loot Range", &settings::deepwoken::loot_range, 10.f, 500.f, "%.0f");
					ImAdd::SliderInt("Interact Presses", &settings::deepwoken::loot_presses, 1, 5, "%d");
				}

				ImAdd::CheckBox("Auto Campfire", &settings::deepwoken::auto_campfire);
				ImGui::BeginDisabled(settings::deepwoken::safe_mode);
				ImAdd::CheckBox("Bring Mobs (experimental)", &settings::deepwoken::bring_mobs);
				ImGui::EndDisabled();
				if (settings::deepwoken::bring_mobs)
				{
					ImAdd::SliderFloat("Bring Range", &settings::deepwoken::bring_range, 10.f, 300.f, "%.0f");
					ImAdd::SliderFloat("Bring Distance", &settings::deepwoken::bring_distance, 2.f, 20.f, "%.1f");
				}

				ImGui::Spacing();
				ImGui::TextDisabled("Targets are chosen from Workspace.Live,");
				ImGui::TextDisabled("chests from Workspace.Thrown (Lid / Chest),");
				ImGui::TextDisabled("campfires from Thrown + Destructibles.");
			}
			else if (subtab == 2)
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

				ImGui::Spacing();
				ImGui::TextDisabled("World");
				ImAdd::CheckBox("Fullbright", &settings::deepwoken::fullbright);
				if (settings::deepwoken::fullbright)
				{
					ImAdd::SliderFloat("Brightness", &settings::deepwoken::fullbright_brightness, 0.5f, 8.f, "%.1f");
					ImAdd::SliderFloat("Ambient", &settings::deepwoken::fullbright_ambient, 0.f, 1.f, "%.2f");
				}

				ImAdd::CheckBox("FOV Override", &settings::deepwoken::fov_override);
				if (settings::deepwoken::fov_override)
					ImAdd::SliderFloat("Camera FOV", &settings::deepwoken::fov_value, 20.f, 120.f, "%.0f");
			}
			else if (subtab == 3)
			{
				ImGui::TextDisabled("%d recorded parry windows from the reference hitbox database", parry_db::count);
				ImGui::Separator();

				static char filter[64]{};
				ImGui::InputTextWithHint("##dex_filter", "search animation / attack name...", filter, sizeof(filter));

				const std::string needle = lower_copy(filter);
				std::vector<int> matches;
				matches.reserve(parry_db::count);
				for (int i = 0; i < parry_db::count; ++i)
				{
					if (needle.empty()
						|| lower_copy(parry_db::entries[i].name).find(needle) != std::string::npos
						|| lower_copy(parry_db::entries[i].type).find(needle) != std::string::npos)
					{
						matches.push_back(i);
					}
				}

				ImGui::TextDisabled("%d match(es)", static_cast<int>(matches.size()));

				if (ImGui::BeginTable("##dex_table", 3,
					ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY,
					ImVec2(0, ImGui::GetContentRegionAvail().y)))
				{
					ImGui::TableSetupColumn("Animation", ImGuiTableColumnFlags_WidthStretch, 0.55f);
					ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthStretch, 0.25f);
					ImGui::TableSetupColumn("Timing", ImGuiTableColumnFlags_WidthStretch, 0.20f);
					ImGui::TableHeadersRow();

					ImGuiListClipper clipper;
					clipper.Begin(static_cast<int>(matches.size()));
					while (clipper.Step())
					{
						for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
						{
							const parry_db::entry_t& entry = parry_db::entries[matches[row]];
							ImGui::TableNextRow();
							ImGui::TableSetColumnIndex(0);
							ImGui::TextUnformatted(entry.name);
							ImGui::TableSetColumnIndex(1);
							ImGui::TextUnformatted(entry.type);
							ImGui::TableSetColumnIndex(2);
							ImGui::Text("%.3fs", entry.time);
						}
					}

					ImGui::EndTable();
				}
			}
			else
			{
				ImGui::TextDisabled("Anti-cheat posture");
				ImGui::Separator();

				ImAdd::CheckBox("Server-Safe Mode (recommended)", &settings::deepwoken::safe_mode);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Forces Input-Only, humanized timing and no spam parry. Disables teleport farming, mob pulling, no-fall, infinite jump, noclip, speed, fly, jump power, tickrate, gravity and freeze-player while Deepwoken is active.");

				if (settings::deepwoken::safe_mode)
					ImGui::TextColored(ImVec4(0.42f, 0.92f, 0.58f, 1.f), "ACTIVE - all replicated movement writes are forced off");
				else
					ImGui::TextColored(ImVec4(1.f, 0.42f, 0.38f, 1.f), "DISABLED - only use this on accounts you are willing to lose");

				ImGui::Spacing();
				ImGui::BeginDisabled(settings::deepwoken::safe_mode);
				ImAdd::CheckBox("Input-Only Mode", &settings::deepwoken::input_only);
				ImGui::EndDisabled();
				ImGui::TextWrapped("Blocks every memory write from the Deepwoken module (teleports, mob pulling, position tweaks). Only synthetic keyboard/mouse input remains at the server boundary.");

				ImGui::Spacing();
				ImGui::BeginDisabled(settings::deepwoken::safe_mode);
				ImAdd::CheckBox("Humanized Timing", &settings::deepwoken::legit_mode);
				ImGui::EndDisabled();
				ImGui::TextWrapped("Randomized delay, interval jitter and deliberate reaction misses. Safe Mode keeps this enabled.");

				if (settings::deepwoken::legit_mode)
				{
					ImAdd::SliderInt("Reaction Miss Chance", &settings::deepwoken::reaction_miss_percent,
						settings::deepwoken::safe_mode ? 8 : 0, 40, "%d%%");
					ImGui::TextDisabled("Skipped cues make parry/dodge coverage look human rather than perfect.");
				}

				ImGui::Spacing();
				ImAdd::CheckBox("Panic on Low Health", &settings::deepwoken::panic_low_health);
				if (settings::deepwoken::panic_low_health)
					ImAdd::SliderFloat("Panic Threshold", &settings::deepwoken::panic_health, 5.f, 80.f, "%.0f%%");

				ImGui::Spacing();
				ImGui::Separator();
				ImGui::TextDisabled("Why this is externally safe");
				ImGui::TextWrapped("NIGHTFALL never injects a DLL, never creates a remote thread, never executes Lua and never calls Roblox remotes. Process reads use direct syscalls and minimal handle rights. Deepwoken's server-side validation therefore sees ordinary input, not a script executor.");
				ImGui::Spacing();
				ImGui::TextWrapped("This does not make writes invisible. Teleports, noclip, fly and spamming inputs are server-visible and are the first things a behavioral check will catch. No external client can guarantee immunity from reports, manual review or a kernel anti-cheat.");
			}
		}
		ImAdd::EndChild();
	}
}
