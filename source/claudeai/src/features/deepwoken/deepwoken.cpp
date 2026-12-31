#define IMGUI_DEFINE_MATH_OPERATORS

#include "deepwoken.h"
#include <features/stealers/stealers.h>
#include "anim_times.hpp"
#include "anim_windup.hpp"

#include <windows.h>
#include <imgui/imgui.h>
#include <imgui/imgui_internal.h>
#include <imgui/addons/imgui_addons.h>

#include <settings.h>
#include <features/config/config.h>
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
#include <cstdlib>
#include <cstring>
#include <share.h>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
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

	struct anim_small_block_t
	{
		unsigned char bytes[0x400];
	};

	struct anim_animator_block_t
	{
		unsigned char bytes[0x1400];
	};

	std::FILE* ap_log_file()
	{
		// Magic static: thread-safe one-time lazy open (the old tried-flag
		// was a plain bool mutated without synchronization).
		static std::FILE* file = []() -> std::FILE* {
			char path[MAX_PATH]{};
			DWORD len = GetModuleFileNameA(nullptr, path, MAX_PATH);
			std::string full = "deepwoken-autoparry.log";
			if (len > 0 && len < MAX_PATH)
			{
				std::string exe(path, len);
				const std::size_t slash = exe.find_last_of("\\/");
				if (slash != std::string::npos)
					full = exe.substr(0, slash + 1) + full;
			}
			std::FILE* f = nullptr;
			// _SH_DENYNO: the tester reads the live log while the overlay runs.
			f = _fsopen(full.c_str(), "a", _SH_DENYNO);
			if (!f)
				return nullptr;
			return f;
		}();
		return file;
	}

	void ap_logf(const char* fmt, ...)
	{
		if (!settings::deepwoken::auto_parry_debug)
			return;
		std::FILE* file = ap_log_file();
		if (!file)
			return;
		std::fprintf(file, "%llu AP ",
			static_cast<unsigned long long>(now_ms()));
		va_list args;
		va_start(args, fmt);
		std::vfprintf(file, fmt, args);
		va_end(args);
		std::fprintf(file, "\n");
		std::fflush(file);
	}

	// Same, but at most once per key per interval_ms (flood-prone skips).
	void ap_log_throttled(const std::string& key, std::uint64_t interval_ms, const char* fmt, ...)
	{
		if (!settings::deepwoken::auto_parry_debug)
			return;
		static std::unordered_map<std::string, std::uint64_t> last;
		const std::uint64_t now = now_ms();
		const auto it = last.find(key);
		if (it != last.end() && now - it->second < interval_ms)
			return;
		last[key] = now;
		std::FILE* file = ap_log_file();
		if (!file)
			return;
		std::fprintf(file, "%llu AP ", static_cast<unsigned long long>(now));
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
	// Learned AnimationTrack class descriptor for fast candidate rejection.
	std::uint64_t g_anim_track_desc{ 0 };
	// Additional multi-track holder fields found by discovery (capped).
	// Live refl scans show one Animator's tracks spread over several
	// holder blocks; merging the top few avoids missing attack tracks
	// that live outside the single best block.
	// Seed the fields observed on live clients. Dense scans below cover
	// neighbours automatically; these keep the common holders on the fast
	// path even before the first dense scan runs.
	std::uintptr_t g_anim_seed_offs[12]{ 0x7e8, 0x800, 0x820, 0x888, 0x890, 0x940, 0, 0, 0, 0, 0, 0 };
	std::uintptr_t g_anim_extra_offs[16]{ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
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
		std::uintptr_t extra_offs[16]{};
		// ALL yielding holder fields for this Animator (bounded). Live runs
		// proved the single-best+extras cache misses attack holders: the
		// locomotion holder wins discovery, then attack tracks in sibling
		// holders never trigger a rescan because out is never empty.
		std::uintptr_t all_offs[32]{};
		std::size_t all_count{ 0 };
		std::uint64_t next_retry{ 0 };
		std::uint64_t next_dense{ 0 };
		std::uint64_t last_seen{ 0 };
		int discovery_attempts{ 0 };
		int dense_attempts{ 0 };
		bool discovered{ false };
		bool saw_oneshot{ false };
		bool dense_done{ false };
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
	// Learned Animation class descriptor (same trick as AnimationTrack) and
	// per-instance name cache: every poll used to call get_class_name() and
	// get_name() on every active Animation, costing hundreds of syscalls per
	// second while an enemy was animating.
	std::uint64_t g_anim_class_desc{ 0 };

	std::string cached_animation_name(std::uint64_t animation)
	{
		static std::unordered_map<std::uint64_t, std::string> cache;
		const auto it = cache.find(animation);
		if (it != cache.end())
			return it->second;
		std::string name = rbx::instance_t(animation).get_name();
		// Animation instances report the class name through this path
		// (name container does not hold the asset name for this class). An
		// empty result keeps name-based matching from "matching" the literal
		// word Animation against generic table rows.
		if (name == "Animation" || name == "unknown")
			name.clear();
		if (cache.size() >= 8192)
			cache.clear();
		cache.emplace(animation, name);
		return name;
	}

	bool animation_class_ok(std::uint64_t animation)
	{
		if (g_anim_class_desc)
			return memory->read<std::uint64_t>(
				animation + Offsets::Instance::ClassDescriptor) == g_anim_class_desc;
		if (rbx::instance_t(animation).get_class_name() != "Animation")
			return false;
		g_anim_class_desc = memory->read<std::uint64_t>(
			animation + Offsets::Instance::ClassDescriptor);
		return true;
	}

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
			ap_log_throttled("idempty", 5000,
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
		std::string name{};
		// Which Animator field yielded this track (diagnostic only).
		std::uintptr_t source_off{ 0 };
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

	// Validates one candidate pointer and appends it to out. Mirrors the
	// offset dumper's descriptor check (AnimationTrack class + Animation
	// pointer/id) so discovery and vector reads share identical acceptance.
	bool append_track(std::uint64_t track, std::vector<active_anim_t>& out,
		collect_stats_t* stats, std::uintptr_t source_off)
	{
		if (track < 0x10000 || track >= 0x00007FFFFFFFFFFFULL || (track % 8) != 0)
			return false;
		if (out.size() >= 16)
			return false;

		std::size_t duplicate_idx = static_cast<std::size_t>(-1);
		for (std::size_t di = 0; di < out.size(); ++di)
			if (out[di].track == track)
			{
				duplicate_idx = di;
				break;
			}
		if (duplicate_idx == static_cast<std::size_t>(-1) && out.size() >= 16)
			return false;
		if (stats)
			++stats->qwords;

		// Fast class check: compare the instance class-descriptor pointer.
		// Calling get_class_name() for every qword in every holder block made
		// a 640-field discovery scan take ~130ms, delaying clip_start and
		// key sends. The descriptor is learned once from a real track.
		bool class_ok = false;
		if (g_anim_track_desc)
		{
			class_ok = memory->read<std::uint64_t>(
				track + Offsets::Instance::ClassDescriptor) == g_anim_track_desc;
		}
		else
		{
			class_ok = rbx::instance_t(track).get_class_name() == "AnimationTrack";
			if (class_ok)
				g_anim_track_desc = memory->read<std::uint64_t>(
					track + Offsets::Instance::ClassDescriptor);
		}
		if (!class_ok)
			return false;
		if (stats)
			++stats->track_class_ok;

		const std::uint64_t animation =
			memory->read<std::uint64_t>(track + Offsets::AnimationTrack::Animation);
		if (animation < 0x10000 || animation >= 0x00007FFFFFFFFFFFULL)
			return false;
		if (stats)
			++stats->anim_ptr_ok;

		std::string id = cached_asset_id(animation);
		const bool anim_class_ok = animation_class_ok(animation);
		if (!anim_class_ok && id.empty())
			return false;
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
		info.source_off = source_off;
		info.name = cached_animation_name(animation);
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
		if (duplicate_idx != static_cast<std::size_t>(-1))
		{
			// Same track seen through another holder/source: keep the fresher
			// sample (higher playhead, or valid speed over a paused 0 read).
			active_anim_t& old = out[duplicate_idx];
			const bool newer = t > old.time + 0.0005f
				|| (s > 0.05f && old.speed <= 0.05f)
				|| (info.playing && !old.playing);
			if (newer)
				old = std::move(info);
			return false;
		}
		out.push_back(std::move(info));
		return true;
	}

	// Reads a std::vector<AnimationTrack*> header at `base`: {start, stop,
	// capacity}. Dumper evidence: the active track list on this client can
	// live in a vector (inline in Animator or inside a pointed-to holder).
	// The previous runtime reader only scanned raw blocks, so tracks appended
	// to a vector after the first discovery were invisible.
	bool collect_tracks_in_vector_at(std::uintptr_t base,
		std::vector<active_anim_t>& out, collect_stats_t* stats,
		std::uintptr_t source_off)
	{
		if (base < 0x10000)
			return false;
		const std::uint64_t start = memory->read<std::uint64_t>(base);
		const std::uint64_t stop = memory->read<std::uint64_t>(base + 8);
		if (start < 0x10000 || start >= 0x00007FFFFFFFFFFFULL
			|| stop < 0x10000 || stop >= 0x00007FFFFFFFFFFFULL)
			return false;
		if (stop <= start)
			return false;
		const std::uint64_t bytes = stop - start;
		if (bytes > 0x4000 || (bytes % 8) != 0)
			return false;

		// Cheap first-element sanity check before trusting the range.
		const std::uint64_t first = memory->read<std::uint64_t>(start);
		if (first < 0x10000 || first >= 0x00007FFFFFFFFFFFULL || (first % 8) != 0)
			return false;
		const bool first_class_ok = g_anim_track_desc
			? memory->read<std::uint64_t>(first + Offsets::Instance::ClassDescriptor) == g_anim_track_desc
			: rbx::instance_t(first).get_class_name() == "AnimationTrack";
		if (!first_class_ok)
			return false;

		bool any = false;
		const std::size_t count = static_cast<std::size_t>(bytes / 8);
		for (std::size_t i = 0; i < count && i < 16; ++i)
		{
			const std::uint64_t track = memory->read<std::uint64_t>(start + i * 8);
			if (append_track(track, out, stats, source_off))
				any = true;
		}
		return any;
	}

	// Enumerates AnimationTrack instances held in a raw holder block:
	//   1. raw track pointers (inline storage / direct pointers), and
	//   2. vector headers {start, stop, end} at ANY qword offset inside the
	//      holder. A manager object often embeds its active-track vector at
	//      +0x10/+0x20 rather than at +0; scanning only holder+0 plus raw
	//      pointers misses tracks stored in the vector's heap backing array,
	//      which is exactly how a one-shot attack can be invisible while the
	//      cached locomotion track stays visible.
	std::vector<active_anim_t> collect_tracks_in_block(std::uint64_t base,
		std::vector<active_anim_t>& out, collect_stats_t* stats = nullptr,
		std::uintptr_t source_off = 0, std::size_t scan_bytes = 0x2000,
		bool vectors_only = false)
	{
		if (base < 0x10000 || out.size() >= 16)
			return out;
		if (scan_bytes > 0x2000)
			scan_bytes = 0x2000;
		unsigned char bytes_buf[0x2000]{};
		const std::size_t before = out.size();
		auto scan_buffer = [&](std::size_t len) {
			// 1. Vector headers FIRST. A single holder read is cheap; what
			// used to cost 50-200ms per poll was validating every random heap
			// pointer in the block as an AnimationTrack (class descriptor read +
			// AnimationId string read). Vector headers are rare and give the
			// exact active tracks, so only fall back to the raw-pointer scan
			// when no vector in the block yielded anything.
			for (std::size_t i = 0; i + 24 <= len && out.size() < 16; i += 8)
			{
				std::uint64_t start = 0, stop = 0, end = 0;
				std::memcpy(&start, bytes_buf + i, 8);
				std::memcpy(&stop, bytes_buf + i + 8, 8);
				std::memcpy(&end, bytes_buf + i + 16, 8);
				if (start < 0x10000 || start >= 0x00007FFFFFFFFFFFULL
					|| stop < 0x10000 || stop >= 0x00007FFFFFFFFFFFULL
					|| stop <= start || end < stop || end >= 0x00007FFFFFFFFFFFULL)
					continue;
				const std::uint64_t bytes = stop - start;
				const std::uint64_t cap = end - start;
				if ((bytes % 8) != 0 || bytes > 0x4000 || cap > 0x10000)
					continue;
				collect_tracks_in_vector_at(base + static_cast<std::uintptr_t>(i),
					out, stats, source_off);
			}
			if (out.size() > before || vectors_only)
				return;
			// 2. Legacy raw track-pointer array (inline storage / direct pointers).
			for (std::size_t i = 0; i + 8 <= len && out.size() < 16; i += 8)
			{
				std::uint64_t track = 0;
				std::memcpy(&track, bytes_buf + i, 8);
				if (track < 0x10000 || track >= 0x00007FFFFFFFFFFFULL || (track % 8) != 0)
					continue;
				append_track(track, out, stats, source_off);
			}
		};

		// Stage 1: first 0x400 bytes. Most non-holder pointers die here for
		// 1KB instead of 8KB.
		const std::size_t first_len = scan_bytes < 0x400 ? scan_bytes : 0x400;
		std::memcpy(bytes_buf, memory->read<anim_small_block_t>(base).bytes, first_len);
		scan_buffer(first_len);
		if (out.size() > before || scan_bytes <= 0x400)
			return out;

		// Stage 2: full 0x2000 block when the holder may be larger.
		std::memcpy(bytes_buf, memory->read<anim_scan_block_t>(base).bytes, 0x2000);
		scan_buffer(scan_bytes);
		return out;
	}

	// Active AnimationTracks are stored as an intrusive circular doubly linked
	// list owned by the Animator: Animator+ActiveAnimations -> sentinel; each
	// node is {next(+0), prev(+8), ... AnimationTrack* at +0x38}. This is the
	// layout Roblox's Animator:GetPlayingAnimationTracks() walks. Live probe
	// verified on both dummy and local player (idle tracks matched playhead
	// progression, looped flag and ids).
	//
	// The old holder-field/vector heuristics are retained only as a fallback
	// when the list head is unreadable. They scanned 0x2000 blocks for raw
	// pointers and repeatedly picked up stale/reused heap memory from other
	// animators, producing ghost tracks at playhead 0.5-0.7 and bogus speeds.
	struct anim_list_node_t
	{
		std::uint64_t words[8]; // +0x00 .. +0x3f (node+0x38 = AnimationTrack*)
	};

	bool is_plausible_ptr(std::uint64_t p)
	{
		return p >= 0x10000 && p < 0x00007FFFFFFFFFFFULL && (p % 8) == 0;
	}

	// Returns false only when the list head itself is unreadable (fallback
	// allowed). Returns true with out filled (or empty for a valid empty list).
	bool collect_tracks_from_list(std::uint64_t animator,
		std::vector<active_anim_t>& out, std::uintptr_t source_off = 0)
	{
		const std::uintptr_t list_off = Offsets::Animator::ActiveAnimations;
		if (!list_off)
			return false;
		const std::uint64_t sentinel = memory->read<std::uint64_t>(animator + list_off);
		if (!is_plausible_ptr(sentinel) || sentinel == animator)
			return false;
		std::uint64_t next = memory->read<std::uint64_t>(sentinel);
		if (!is_plausible_ptr(next))
			return false;
		for (int guard = 0; guard < 64; ++guard)
		{
			if (next == sentinel || out.size() >= 16)
				break;
			const anim_list_node_t node = memory->read<anim_list_node_t>(next);
			const std::uint64_t node_next = node.words[0];
			const std::uint64_t track = node.words[7]; // +0x38
			if (is_plausible_ptr(track))
				append_track(track, out, nullptr, source_off ? source_off : list_off);
			if (!is_plausible_ptr(node_next))
				break;
			next = node_next;
		}
		return true;
	}

	bool track_in_animator_list(std::uint64_t animator, std::uint64_t track)
	{
		const std::uintptr_t list_off = Offsets::Animator::ActiveAnimations;
		if (!list_off || !animator || !track)
			return false;
		const std::uint64_t sentinel = memory->read<std::uint64_t>(animator + list_off);
		if (!is_plausible_ptr(sentinel) || sentinel == animator)
			return false;
		std::uint64_t next = memory->read<std::uint64_t>(sentinel);
		for (int guard = 0; guard < 64; ++guard)
		{
			if (next == sentinel || !is_plausible_ptr(next))
				return false;
			const anim_list_node_t node = memory->read<anim_list_node_t>(next);
			if (node.words[7] == track)
				return true;
			next = node.words[0];
		}
		return false;
	}

	// ActiveAnimations (0x4c0) only holds one linked list; live runs show
	// attack tracks often live in per-Animator holder fields discovered by the
	// fallback collector (seed offsets 0x7e8/0x800/0x820/... or
	// g_animator_cache entries), so list membership alone rejected every
	// tracked swing as swing_canceled (listed=0) right after detect.
	bool collect_tracks_from_source(std::uintptr_t animator, std::uintptr_t off,
		std::vector<active_anim_t>& out, collect_stats_t* stats, bool vectors_only);

	bool offset_tracks_contain(std::uint64_t animator, std::uintptr_t off, std::uint64_t track)
	{
		if (!off || off == Offsets::Instance::This)
			return false;
		std::vector<active_anim_t> tmp;
		try
		{
			collect_tracks_from_source(static_cast<std::uintptr_t>(animator), off, tmp, nullptr, false);
		}
		catch (...)
		{
			return false;
		}
		for (const active_anim_t& a : tmp)
			if (a.track == track)
				return true;
		return false;
	}

	// Liveness of a task track: present in the 0x4c0 linked list OR still
	// reachable through an offset the fallback collector recorded for this
	// Animator. Only when both say no is the track treated as canceled.
	bool track_live_for_task(std::uint64_t animator, std::uint64_t track)
	{
		if (!animator || !track)
			return true;
		if (track_in_animator_list(animator, track))
			return true;

		// Seed holders (0x800 etc.) are read every poll by the collector but
		// are only promoted into the per-Animator cache on the 250ms dense
		// scan. A swing that appears through a seed before that scan was
		// therefore rejected as listed=0 on its very first tick. Probe the
		// seeds directly so liveness matches what detection just read.
		for (std::uintptr_t e : g_anim_seed_offs)
			if (e && offset_tracks_contain(animator, e, track))
				return true;
		if (g_anim_discovered_off && offset_tracks_contain(animator, g_anim_discovered_off, track))
			return true;
		const auto it = g_animator_cache.find(animator);
		if (it == g_animator_cache.end())
			return false;
		if (it->second.best_off && offset_tracks_contain(animator, it->second.best_off, track))
			return true;
		for (std::uintptr_t e : it->second.extra_offs)
			if (e && offset_tracks_contain(animator, e, track))
				return true;
		for (std::size_t i = 0; i < it->second.all_count && i < 32; ++i)
			if (it->second.all_offs[i] && offset_tracks_contain(animator, it->second.all_offs[i], track))
				return true;
		return false;
	}

	std::uintptr_t find_animator_for_model(const rbx::instance_t& model)
	{
		if (!model.address)
			return 0;
		const rbx::instance_t humanoid = model.find_first_child("Humanoid");
		if (!humanoid.address)
			return 0;
		const rbx::instance_t animator = humanoid.find_first_child("Animator");
		return animator.address;
	}

	// Follows one Animator field: pointer forms (holder holding a vector
	// header, holder holding raw track pointers) and inline vector form.
	bool collect_tracks_from_source(std::uintptr_t animator, std::uintptr_t off,
		std::vector<active_anim_t>& out, collect_stats_t* stats, bool vectors_only = false)
	{
		if (!off || off == Offsets::Instance::This)
			return false;
		const std::size_t before = out.size();
		const std::uint64_t holder = memory->read<std::uint64_t>(animator + off);
		if (holder >= 0x10000 && holder < 0x00007FFFFFFFFFFFULL
			&& holder != animator && (holder % 8) == 0)
			collect_tracks_in_block(holder, out, stats, off, 0x2000, vectors_only);
		// Inline vector at animator+off (fast header check before block scan).
		if (collect_tracks_in_vector_at(animator + off, out, stats, off))
			return out.size() > before;
		if (vectors_only)
			return out.size() > before;
		// Inline raw pointer array inside the Animator itself (bounded to 0x400
		// bytes so a read near the end of the Animator never crosses into an
		// unmapped page).
		if (out.size() == before)
			collect_tracks_in_block(animator + off, out, stats, off, 0x400, false);
		return out.size() > before;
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

		// Authoritative source: walk the Animator's active-track linked list.
		// Only if the list head is unreadable do we fall back to the legacy
		// holder/vector heuristics below.
		if (collect_tracks_from_list(animator.address, out))
			return out;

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
		const std::uint64_t read_start = now_ms();
		acache.last_seen = read_start;

		std::uintptr_t tried[96]{};
		int tried_n = 0;
		auto try_once = [&](std::uintptr_t off) {
			if (!off || off == Offsets::Instance::This)
				return;
			for (int i = 0; i < tried_n; ++i)
				if (tried[i] == off)
					return;
			if (tried_n < static_cast<int>(sizeof(tried) / sizeof(tried[0])))
				tried[tried_n++] = off;
			collect_tracks_from_source(animator.address, off, out, nullptr);
		};

		auto cache_add_off = [&](std::uintptr_t off) -> bool {
			if (!off || off == Offsets::Instance::This)
				return false;
			for (std::size_t i = 0; i < acache.all_count; ++i)
				if (acache.all_offs[i] == off)
					return false;
			if (acache.all_count >= sizeof(acache.all_offs) / sizeof(acache.all_offs[0]))
				return false;
			acache.all_offs[acache.all_count++] = off;
			return true;
		};

		// Fast path: persisted offset, global winner, seeds, learned extras,
		// and every holder field ever observed yielding tracks for this
		// Animator. Once a holder is known this costs one small read per
		// holder and is exact.
		try_once(container_off);
		if (g_anim_discovered_off)
			try_once(g_anim_discovered_off);
		for (std::uintptr_t off : g_anim_seed_offs)
			try_once(off);
		for (std::uintptr_t off : g_anim_extra_offs)
			try_once(off);
		if (acache.discovered)
		{
			try_once(acache.best_off);
			for (std::uintptr_t off : acache.extra_offs)
				try_once(off);
			for (std::size_t ai = 0; ai < acache.all_count; ++ai)
				if (acache.all_offs[ai])
					try_once(acache.all_offs[ai]);
		}

		// Dense holder scan: every 250ms walk all pointer fields in the
		// Animator block and record every field whose holder currently
		// contains AnimationTrack vector entries. This is the registration
		// fix: a swing type that plays through a sibling holder field not in
		// the hardcoded seed list (live evidence: src=0x888/0x890/0x940/0x4c0/
		// 0x5c0/0x5b8) is learned within 250ms and then read on every poll.
		// Vectors only, so no random heap pointer is ever class-validated.
		const std::uint64_t disc_now = now_ms();
		if (disc_now >= acache.next_dense)
		{
			acache.next_dense = disc_now + 250;
			++acache.dense_attempts;
			const anim_animator_block_t block =
				memory->read<anim_animator_block_t>(animator.address);
			struct dense_cand_t
			{
				std::uintptr_t off{ 0 };
				std::size_t tracks{ 0 };
				std::string sample{};
			};
			std::vector<dense_cand_t> cands;
			for (std::uintptr_t off = 0x10; off + 8 <= sizeof(block.bytes); off += 8)
			{
				std::uint64_t holder = 0;
				std::memcpy(&holder, block.bytes + off, 8);
				const bool plausible_ptr = holder >= 0x10000
					&& holder < 0x00007FFFFFFFFFFFULL
					&& holder != animator.address && (holder % 8) == 0;
				bool inline_vec = false;
				if (off + 24 <= sizeof(block.bytes))
				{
					std::uint64_t v0 = 0, v1 = 0, v2 = 0;
					std::memcpy(&v0, block.bytes + off, 8);
					std::memcpy(&v1, block.bytes + off + 8, 8);
					std::memcpy(&v2, block.bytes + off + 16, 8);
					if (v0 >= 0x10000 && v0 < 0x00007FFFFFFFFFFFULL
						&& v1 >= 0x10000 && v1 < 0x00007FFFFFFFFFFFULL
						&& v1 > v0 && v2 >= v1 && v2 < 0x00007FFFFFFFFFFFULL
						&& ((v1 - v0) % 8) == 0 && (v1 - v0) <= 0x4000
						&& (v2 - v0) <= 0x10000)
						inline_vec = true;
				}
				if (!plausible_ptr && !inline_vec)
					continue;
				std::vector<active_anim_t> probe;
				collect_tracks_from_source(animator.address, off, probe, nullptr, true);
				if (probe.empty())
					continue;
				dense_cand_t c{};
				c.off = off;
				c.tracks = probe.size();
				c.sample = probe.front().id;
				cands.push_back(std::move(c));
			}
			std::sort(cands.begin(), cands.end(),
				[](const dense_cand_t& a, const dense_cand_t& b) {
					return a.tracks > b.tracks;
				});
			int added = 0;
			for (const dense_cand_t& c : cands)
			{
				if (cache_add_off(c.off))
					++added;
				// Publish learned holders globally so a sibling Animator on
				// the same client class hits them on its very next poll.
				bool known_extra = false;
				for (std::uintptr_t e : g_anim_extra_offs)
					if (e == c.off) { known_extra = true; break; }
				if (!known_extra)
				{
					for (std::uintptr_t& e : g_anim_extra_offs)
						if (!e) { e = c.off; break; }
				}
				try_once(c.off);
			}
			if (!cands.empty() && !acache.discovered)
			{
				acache.best_off = cands.front().off;
				acache.discovered = true;
				acache.dense_done = true;
				++g_dbg_animator_discoveries;
				ap_logf("anim container: discovered animator+0x%llx for animator=0x%llx (%zu tracks, %zu holder fields, persisted=0x%llx tracks=%zu)",
					static_cast<unsigned long long>(cands.front().off),
					static_cast<unsigned long long>(animator.address),
					cands.front().tracks, cands.size(),
					static_cast<unsigned long long>(container_off), out.size());
			}
			if (added > 0)
			{
				ap_logf("DISCOVERY dense animator=0x%llx added=%d holders=%zu first_off=0x%llx first_tracks=%zu sample=%s",
					static_cast<unsigned long long>(animator.address), added,
					acache.all_count,
					cands.empty() ? 0ULL : static_cast<unsigned long long>(cands.front().off),
					cands.empty() ? 0ULL : cands.front().tracks,
					cands.empty() || cands.front().sample.empty() ? "(none)" : cands.front().sample.c_str());
			}
		}

		bool has_oneshot = false;
		for (const active_anim_t& a : out)
			if (!a.looped) { has_oneshot = true; break; }
		if (has_oneshot)
			acache.saw_oneshot = true;

		// Legacy full discovery: only before this Animator has ever produced a
		// one-shot attack and only while it yields nothing at all. Backoff
		// doubles each failure so an idle/local Animator cannot stall the
		// poll loop with 200ms scans.
		const bool need_discovery = !acache.saw_oneshot && out.empty()
			&& disc_now >= acache.next_retry;
		if (need_discovery)
		{
			++g_dbg_discovery_attempts;
			++acache.discovery_attempts;
			const int shift = (std::min)(acache.discovery_attempts - 1, 4);
			const std::uint64_t interval = (std::min)(
				static_cast<std::uint64_t>(12000),
				static_cast<std::uint64_t>(800) << shift);
			acache.next_retry = disc_now + interval;

			const anim_animator_block_t block =
				memory->read<anim_animator_block_t>(animator.address);
			std::vector<std::pair<std::size_t, std::uintptr_t>> found;
			collect_stats_t total_stats{};
			std::size_t holders_tried = 0;
			std::string sample;
			for (std::uintptr_t off = 0x10; off + 8 <= sizeof(block.bytes); off += 8)
			{
				std::uint64_t holder = 0;
				std::memcpy(&holder, block.bytes + off, 8);
				const bool plausible_ptr = holder >= 0x10000
					&& holder < 0x00007FFFFFFFFFFFULL
					&& holder != animator.address && (holder % 8) == 0;
				bool inline_vec = false;
				if (off + 24 <= sizeof(block.bytes))
				{
					std::uint64_t v0 = 0, v1 = 0, v2 = 0;
					std::memcpy(&v0, block.bytes + off, 8);
					std::memcpy(&v1, block.bytes + off + 8, 8);
					std::memcpy(&v2, block.bytes + off + 16, 8);
					if (v0 >= 0x10000 && v0 < 0x00007FFFFFFFFFFFULL
						&& v1 >= 0x10000 && v1 < 0x00007FFFFFFFFFFFULL
						&& v1 > v0 && v2 >= v1 && v2 < 0x00007FFFFFFFFFFFULL
						&& ((v1 - v0) % 8) == 0 && (v1 - v0) <= 0x4000
						&& (v2 - v0) <= 0x10000)
						inline_vec = true;
				}
				if (!plausible_ptr && !inline_vec)
					continue;
				++holders_tried;
				std::vector<active_anim_t> probe;
				collect_stats_t st{};
				collect_tracks_from_source(animator.address, off, probe, &st, true);
				total_stats.qwords += st.qwords;
				total_stats.track_class_ok += st.track_class_ok;
				total_stats.anim_ptr_ok += st.anim_ptr_ok;
				total_stats.anim_accept_ok += st.anim_accept_ok;
				total_stats.accepted += st.accepted;
				if (!probe.empty())
				{
					found.emplace_back(probe.size(), off);
					if (sample.empty())
						sample = probe.front().id;
				}
			}
			std::sort(found.begin(), found.end(),
				[](const std::pair<std::size_t, std::uintptr_t>& a,
					const std::pair<std::size_t, std::uintptr_t>& b) {
					return a.first > b.first;
				});
			ap_logf("discovery attempt=%d animator=0x%llx trigger=backoff holders_tried=%zu track_class_ok=%llu anim_ptr_ok=%llu anim_accept_ok=%llu accepted=%llu sample=%s best=%s",
				acache.discovery_attempts,
				static_cast<unsigned long long>(animator.address),
				holders_tried,
				static_cast<unsigned long long>(total_stats.track_class_ok),
				static_cast<unsigned long long>(total_stats.anim_ptr_ok),
				static_cast<unsigned long long>(total_stats.anim_accept_ok),
				static_cast<unsigned long long>(total_stats.accepted),
				sample.empty() ? "(none)" : sample.c_str(),
				found.empty() ? "none" : "found");
			if (!found.empty())
			{
				const std::uintptr_t best_off = found.front().second;
				const std::size_t best_tracks = found.front().first;
				const bool first_discovery = !acache.discovered;
				acache.best_off = best_off;
				acache.discovered = true;
				g_anim_discovered_off = best_off;
				g_anim_discovery_done = true;
				if (first_discovery)
					++g_dbg_animator_discoveries;
				g_dbg_discovery_best_tracks = best_tracks;
				int extra_count = 0;
				for (std::size_t i = 1; i < found.size() && extra_count < 16; ++i)
				{
					if (found[i].first >= 1)
					{
						acache.extra_offs[extra_count] = found[i].second;
						bool known_extra = false;
						for (std::uintptr_t e : g_anim_extra_offs)
							if (e == found[i].second) { known_extra = true; break; }
						if (!known_extra)
							for (std::uintptr_t& e : g_anim_extra_offs)
								if (!e) { e = found[i].second; break; }
						++extra_count;
					}
				}
				for (const auto& f : found)
					cache_add_off(f.second);
				if (first_discovery)
				{
					ap_logf("anim container: discovered animator+0x%llx for animator=0x%llx (%zu tracks, %zu holder fields, persisted=0x%llx tracks=%zu)",
						static_cast<unsigned long long>(best_off),
						static_cast<unsigned long long>(animator.address), best_tracks,
						found.size(),
						static_cast<unsigned long long>(container_off), out.size());
				}
				for (const auto& f : found)
					try_once(f.second);
			}
		}

		// Fallback: some builds keep the playing track pointers inline in the
		// Animator block itself rather than behind a separate holder.
		if (out.empty())
			collect_tracks_in_block(animator.address, out, nullptr, 0, 0x400, false);
		return out;
	}

	bool tap_vk(int vk, int hold_ms = 18, bool responsive = false)
	{
		INPUT input{};
		input.type = INPUT_KEYBOARD;
		input.ki.wVk = static_cast<WORD>(vk);
		input.ki.wScan = static_cast<WORD>(MapVirtualKeyW(static_cast<UINT>(vk), MAPVK_VK_TO_VSC));
		// Set the scan code explicitly so raw-input readers see the same key
		// as the virtual-key path; wScan without this flag is ignored.
		input.ki.dwFlags = input.ki.wScan ? KEYEVENTF_SCANCODE : 0;
		const UINT down = SendInput(1, &input, sizeof(INPUT));

		const int actual_hold = responsive ? random_int(14, 30) : random_int(35, 85);
		sleep_ms(actual_hold);

		input.ki.dwFlags = (input.ki.wScan ? KEYEVENTF_SCANCODE : 0) | KEYEVENTF_KEYUP;
		const UINT up = SendInput(1, &input, sizeof(INPUT));
		return down == 1 && up == 1;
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
					ap_logf("sent dodge(vk=%d) due=%llums late=%llums",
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
	// Auto-parry (reference Defender model, live external input).
	//
	// One end-to-end "big debug" trace in deepwoken-autoparry.log, enabled
	// by the Auto Parry Debug Log toggle:
	//   TRACK     track appeared / changed / disappeared (source field shown)
	//   DETECT    candidate swing found (id, playhead, speed, clip start)
	//   REJECT    exact prerequisite that failed (no table row, uncalibrated
	//             timing, facing, distance)
	//   SCHEDULE  every calibrated action at clip_start + action.when
	//   EXEC      actual SendInput result, key, due/now/late
	//   LOCALANIM local player animation observed right after the key send
	//   IMPACT    local health drop correlated with the swing (measures the
	//             real hit delay for uncalibrated rows)
	//   RESULT    no damage observed within the swing window
	//   SUMMARY   rolling counters every 5 seconds
	// There is no shadow/dry-run gate: calibrated rows send the configured
	// key. Unknown/uncalibrated rows only measure; they never invent a press.
	// -----------------------------------------------------------------
	struct ap_track_state_t
	{
		std::string id{};
		float last_time{ 0.f };
		std::uint64_t last_seen_ms{ 0 };
		std::uint64_t swing_id{ 0 };
		std::uint64_t swing_start_ms{ 0 };
		std::uint64_t last_progress_ms{ 0 };
		float last_progress_time{ -1.f };
		int miss_polls{ 0 };
		bool swing_logged{ false };
		bool oneshot_rejected{ false };
		bool last_playing{ true };
	};

	struct ap_enemy_state_t
	{
		std::string name{};
		std::uint64_t last_refresh_ms{ 0 };
		std::unordered_map<std::uint64_t, ap_track_state_t> tracks{};
		// Last announced swing, kept even if a transient read miss erases its
		// track state. A reappearing track with the same id at the same clip
		// start is the same swing, never a second press.
		std::string last_swing_id{};
		std::uint64_t last_swing_seq{ 0 };
		std::uint64_t last_swing_clip_start{ 0 };
		std::uint64_t last_swing_ms{ 0 };
	};

	// Keyed by enemy model address. Worker-thread only (run() loop).
	std::unordered_map<std::uint64_t, ap_enemy_state_t> g_ap_enemies{};
	std::uint64_t g_ap_next_poll{ 0 };
	std::uint64_t g_ap_dbg_swings{ 0 };
	std::uint64_t g_ap_dbg_first_seen_max_ms{ 0 };
	std::uint64_t g_ap_swing_seq{ 0 };
	std::uint64_t g_ap_sum_polls{ 0 };
	std::uint64_t g_ap_sum_targets{ 0 };
	std::uint64_t g_ap_sum_unknown{ 0 };
	std::uint64_t g_ap_sum_uncalibrated{ 0 };
	std::uint64_t g_ap_sum_known{ 0 };
	std::uint64_t g_ap_sum_rejected{ 0 };
	std::uint64_t g_ap_sum_tasks{ 0 };
	std::uint64_t g_ap_sum_exec{ 0 };
	std::uint64_t g_ap_sum_skip{ 0 };
	std::uint64_t g_ap_sum_inputs{ 0 };
	std::uint64_t g_ap_sum_impacts{ 0 };
	std::uint64_t g_ap_last_summary_ms{ 0 };
	int g_ap_tracks_now{ 0 };

	const char* ap_action_name(deepwoken::anim_action action)
	{
		switch (action)
		{
		case deepwoken::anim_action::parry: return "Parry";
		case deepwoken::anim_action::dodge: return "Dodge";
		case deepwoken::anim_action::forced_full_dodge: return "Forced Full Dodge";
		case deepwoken::anim_action::start_block: return "Start Block";
		case deepwoken::anim_action::end_block: return "End Block";
		case deepwoken::anim_action::jump: return "Jump";
		case deepwoken::anim_action::teleport_up: return "Teleport Up";
		case deepwoken::anim_action::start_slide: return "Start Slide";
		case deepwoken::anim_action::end_slide: return "End Slide";
		case deepwoken::anim_action::start_crouch: return "Start Crouch";
		case deepwoken::anim_action::end_crouch: return "End Crouch";
		case deepwoken::anim_action::vent: return "Vent";
		default: return "Unknown";
		}
	}

	const char* ap_tag_name(deepwoken::timing_tag tag)
	{
		switch (tag)
		{
		case deepwoken::timing_tag::m1: return "M1";
		case deepwoken::timing_tag::mantra: return "Mantra";
		case deepwoken::timing_tag::critical: return "Critical";
		default: return "Undefined";
		}
	}

	std::string ap_vk_label(int vk)
	{
		if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9'))
			return std::string(1, static_cast<char>(vk));
		if (vk == VK_RSHIFT) return "RSHIFT";
		if (vk == VK_LSHIFT) return "LSHIFT";
		if (vk == VK_SHIFT) return "SHIFT";
		char buf[24]{};
		std::snprintf(buf, sizeof(buf), "vk(0x%x)", static_cast<unsigned>(vk));
		return buf;
	}

	std::string ap_action_key_hint(deepwoken::anim_action type, int parry_vk, int dodge_vk)
	{
		switch (type)
		{
		case deepwoken::anim_action::parry:
			return ap_vk_label(parry_vk);
		case deepwoken::anim_action::dodge:
		case deepwoken::anim_action::forced_full_dodge:
			return ap_vk_label(dodge_vk);
		case deepwoken::anim_action::start_block:
		case deepwoken::anim_action::end_block:
			return ap_vk_label(settings::deepwoken::block_key > 0 ? settings::deepwoken::block_key : 'F');
		case deepwoken::anim_action::jump:
			return "SPACE";
		case deepwoken::anim_action::vent:
			return "G";
		default:
			return "(none)";
		}
	}

	// --- local health + swing outcome watches -----------------------------
	struct ap_watch_t
	{
		std::uint64_t swing_id{ 0 };
		std::uint64_t clip_start{ 0 };
		std::uint64_t expire_ms{ 0 };
		int expected_when_ms{ 0 };
		bool calibrated{ false };
		bool pressed{ false };
		std::uint64_t press_ms{ 0 };
		std::uint64_t due_ms{ 0 };
		std::string rejected{};   // schedule-time rejection reason, if any
		std::string enemy{};
		std::string id{};
		std::string label{};
		// Runtime-calibration inputs (unmeasured clips only): the swing's
		// enemy/track anchor for a playhead-derived hit time and the detection
		// lag so late-joined observations never feed the sample table.
		std::uint64_t enemy_addr{ 0 };
		std::uint64_t track{ 0 };
		float speed{ 1.f };
		int first_seen_elapsed_ms{ 0 };
		// Wall-clock expected hit (clip_start + when) and the time the drop
		// that closed this watch was observed. hit_attributed marks the watch
		// whose own swing produced the damage so later swings cannot steal it.
		std::uint64_t hit_ms{ 0 };
		std::uint64_t hit_at_ms{ 0 };
		bool hit_attributed{ false };
		int outcome{ 0 }; // 0 pending, 1 clean, 2 hit
		bool human_recorded{ false }; // a manual parry press was already timed for this swing
	};

	std::vector<ap_watch_t> g_ap_watches{};
	// Swings whose damage already landed this tick; pending parry presses for
	// them must be dropped, never replayed after the hit.
	std::vector<std::uint64_t> g_ap_damaged_swings{};
	float g_ap_last_health{ -1.f };
	std::uint64_t g_ap_last_damage_ms{ 0 };
	std::uint64_t g_ap_health_humanoid{ 0 };
	std::uint64_t g_ap_health_char{ 0 };
	std::uint64_t g_ap_health_refresh_ms{ 0 };
	std::uint64_t g_ap_last_parry_press_ms{ 0 };
	std::uint64_t g_ap_parry_ready_at{ 0 };

	// One record per parry press. Its outcome is decided only by the damage
	// attributed to that same swing's watch (hit_attributed), never by an
	// unrelated dummy swing landing inside a wall-clock window.
	struct ap_attempt_t
	{
		std::uint64_t swing_id{ 0 };
		std::uint64_t press_ms{ 0 };
		std::uint64_t hit_ms{ 0 };
		std::uint64_t enemy{ 0 };      // enemy model address the press was aimed at
		std::uint64_t release_ms{ 0 }; // press_ms + tap hold, measured from the actual SendInput
		std::string id{};              // attack id this press defended
		float speed{ 1.f };            // live track speed at schedule time
		bool manual{ false };          // human-mode press: release is the player's own
		bool hit{ false };
		bool released{ false };
	};
	std::vector<ap_attempt_t> g_ap_attempts{};

	void ap_attempt_note_damage(std::uint64_t swing_id, std::uint64_t at_ms, bool allow_late = false);
	void ap_attempt_note(std::uint64_t swing_id, std::uint64_t press_ms, std::uint64_t hit_ms,
		std::uint64_t release_ms, std::uint64_t enemy = 0,
		const std::string& id = {}, float speed = 1.f, bool manual = false);
	void ap_attempt_tick(std::uint64_t now);
	bool ap_send_key_state(int vk, bool down);
	
	float ap_read_local_health()
	{
		const std::uint64_t now = now_ms();
		if (game::local_character.address)
		{
			if (g_ap_health_char != game::local_character.address
				|| g_ap_health_humanoid == 0
				|| now - g_ap_health_refresh_ms > 2000)
			{
				g_ap_health_char = game::local_character.address;
				g_ap_health_refresh_ms = now;
				const rbx::instance_t humanoid =
					game::local_character.find_first_child("Humanoid");
				g_ap_health_humanoid = humanoid.address;
			}
			if (g_ap_health_humanoid)
			{
				const float hp = memory->read<float>(
					g_ap_health_humanoid + Offsets::Humanoid::Health);
				if (std::isfinite(hp) && hp >= 0.f && hp < 1.0e9f)
					return hp;
			}
		}
		std::lock_guard<std::mutex> lock(cache::mtx);
		const float hp = cache::cached_local_player.health;
		return (std::isfinite(hp) && hp > 0.f && hp < 1.0e9f) ? hp : -1.f;
	}

	void ap_watch_add(std::uint64_t swing_id, std::uint64_t clip_start,
		std::uint64_t now, int expected_when_ms, bool calibrated,
		const std::string& enemy, const std::string& id, const std::string& label,
		std::uint64_t enemy_addr, std::uint64_t track, float speed,
		int first_seen_elapsed_ms,
		const char* rejected = nullptr, std::uint64_t due_ms = 0)
	{
		// One outcome watch per swing. Duplicate detection paths previously
		// created two watches for the same swing id, producing a stale
		// "no_damage" RESULT after the IMPACT had already consumed the first.
		for (ap_watch_t& existing : g_ap_watches)
		{
			if (existing.swing_id == swing_id)
			{
				existing.expected_when_ms = expected_when_ms;
				existing.calibrated = calibrated;
				if (rejected && *rejected)
					existing.rejected = rejected;
				if (due_ms)
					existing.due_ms = due_ms;
				existing.hit_ms = clip_start + static_cast<std::uint64_t>(
					(std::max)(0, expected_when_ms));
				existing.enemy_addr = enemy_addr;
				existing.track = track;
				existing.speed = speed;
				existing.first_seen_elapsed_ms = first_seen_elapsed_ms;
				return;
			}
		}
		ap_watch_t w{};
		w.swing_id = swing_id;
		w.clip_start = clip_start;
		w.expected_when_ms = expected_when_ms;
		w.calibrated = calibrated;
		w.due_ms = due_ms ? due_ms
			: clip_start + static_cast<std::uint64_t>((std::max)(0, expected_when_ms - 45));
		w.hit_ms = clip_start + static_cast<std::uint64_t>(
			(std::max)(0, expected_when_ms));
		if (rejected)
			w.rejected = rejected;
		w.enemy = enemy;
		w.id = id;
		w.label = label;
		w.enemy_addr = enemy_addr;
		w.track = track;
		w.speed = speed;
		w.first_seen_elapsed_ms = first_seen_elapsed_ms;
		// Watch lives long enough to attribute a windup hit that lands
		// well after a wrong/early schedule, so it can be observed once
		// and saved instead of vanishing unattributed.
		const std::uint64_t tail = static_cast<std::uint64_t>(
			(std::max)(2500, expected_when_ms + 1000));
		w.expire_ms = (std::max)(clip_start + tail, now + 500);
		g_ap_watches.push_back(std::move(w));
		// 5-dummy swarms keep ~10 swings in flight; 16 evicted live watches
		// before their IMPACT landed.
		if (g_ap_watches.size() > 64)
			g_ap_watches.erase(g_ap_watches.begin());
	}

	void ap_watch_mark_pressed(std::uint64_t swing_id, std::uint64_t press_ms)
	{
		for (ap_watch_t& w : g_ap_watches)
		{
			if (w.swing_id == swing_id)
			{
				w.pressed = true;
				w.press_ms = press_ms;
				return;
			}
		}
	}

	// --- runtime calibration for unmeasured animation IDs -----------------
	// Dummy/mob animation sets vary between sessions and the truth table only
	// covers measured clips; a clip absent from the table ("no_table_entry")
	// is measured from clean single-swing IMPACT samples. Only after
	// kApCalibMinSamples consistent hits (within kApCalibToleranceMs) does a
	// runtime row confirm and start scheduling a parry. Nothing is guessed:
	// one or two hits, overlapping swings, misses and orphan impacts never
	// create a row, and static table rows (including -1 telemetry-only rows)
	// are never learned over.
	constexpr int kApCalibMinSamples = 3;
	// A row that has actually defended this many times is trusted: later
	// disagreeing impacts are recorded as a separate variant candidate and
	// never re-center the timing that is already keeping the player alive.
	constexpr int kApTrustClean = 3;
	constexpr int kApVariantMinSamples = 3;
	// How far a measured impact may sit from a trusted row before it counts
	// as a different timing. The parry window is narrow, so the 90 ms
	// clustering tolerance is too loose here: a row that is 80 ms off still
	// misses at runtime even though it clusters "close enough".
	constexpr int kApRowAgreeMs = 55;
	// Health is polled asynchronously from the hit, so a sample inherits the
	// poll interval as error before the midpoint correction below. 60 ms was
	// tighter than the observed poll cadence (test 5 impacts spread 424-475).
	constexpr int kApCalibToleranceMs = 90;
	constexpr int kApCalibMaxSamples = 16;
	constexpr int kApCalibMinWhenMs = 60;
	constexpr int kApCalibMaxWhenMs = 2500;
	constexpr int kApCalibMaxFirstSeenMs = 150;
	constexpr int kApCalibOverlapMs = 500;
	constexpr int kApCalibSimultaneousMs = 120;
	constexpr int kApCalibContestMs = 120;
	constexpr int kApCalibMaxPollCorrectionMs = 40;
	constexpr std::size_t kApCalibMaxRows = 1024;
	// Burn/bleed ticks observed live at 0.1-5.6 hp every ~400ms; real swing
	// impacts in the same logs are >= 6.7 hp. Drops at/below this floor are
	// chip damage: they must never fail a parry attempt or feed calibration.
	constexpr double kApChipDamageHp = 6.2;
	constexpr float kApWallLatencyMs = 105.f;
	constexpr float kApStaticRefSpeed = 0.56f;

	struct ap_learned_row_t
	{
		std::string id{};
		std::string label{};
		std::vector<int> samples{};
		int when_ms{ 0 };
		int speed_bucket{ 0 };   // attack speed * 100 the sample was measured at
		bool confirmed{ false };
		int clean{ 0 };          // consecutive-ish clean parries on this row
		int fail_streak{ 0 };    // consecutive failed parries since the last clean
		// Second real timing for the same id + speed (normal vs crit/windup).
	// Recorded only once the primary is trusted; never overwrites it.
		int alt_when_ms{ 0 };
		int alt_count{ 0 };
		int alt_clean{ 0 };
		deepwoken::anim_time_t entry{};
	};

	std::unordered_map<std::string, ap_learned_row_t> g_ap_learned{};

	void ap_learned_rebuild_entry(ap_learned_row_t& row)
	{
		deepwoken::anim_time_t e{};
		// A row that exists in the static table with an unmeasured delay (-1)
		// keeps its hitbox, range and action type; only the hit delay is
		// replaced by the measured cluster. Table-absent clips get a minimal
		// parry row with an unknown hitbox (gate fails open, dp on).
		const deepwoken::anim_time_t* st = deepwoken::find_attack_anim(row.id);
		if (st != nullptr && st->delay_ms < 0)
		{
			e = *st;
			e.id = row.id.c_str();
			if (!row.label.empty())
				e.label = row.label.c_str();
			e.delay_ms = static_cast<std::int16_t>((std::clamp)(row.when_ms, 0, 32767));
			if (e.action_count == 0)
			{
				e.actions[0] = deepwoken::anim_action_entry_t{};
				e.actions[0].type = deepwoken::anim_action::parry;
				e.action_count = 1;
			}
			e.action = deepwoken::anim_action::parry;
			e.actions[0].when_ms = static_cast<std::int16_t>(e.delay_ms);
			e.action_count = 1;
			row.entry = e;
			return;
		}
		e.id = row.id.c_str();
		e.label = row.label.c_str();
		e.delay_ms = static_cast<std::int16_t>((std::clamp)(row.when_ms, 0, 32767));
		e.range = 0; // no per-row max: the global auto_parry_range gate still applies
		e.action = deepwoken::anim_action::parry;
		e.tag = deepwoken::timing_tag::undefined;
		e.min_distance = 0.f;
		e.actions[0].type = deepwoken::anim_action::parry;
		e.actions[0].when_ms = e.delay_ms;
		e.actions[0].hitbox_x = e.actions[0].hitbox_y = e.actions[0].hitbox_z = 0.f;
		e.actions[0].ihbc = true; // hitbox geometry unknown: gate fails open
		e.action_count = 1;
		// Only the hit delay is measured; do not extrapolate a guessed hitbox.
		e.dp = true;
		row.entry = e;
	}

	// Attack animations play at the attacker's attack speed, and the same clip
	// id lands its hit at a very different wall time per speed (measured on the
	// live dummies: 5808247302 hits at ~536ms at speed 0.56, ~462ms at 0.675,
	// ~408ms at 0.81). Rows are bucketed by speed (speed * 100); an exact
	// bucket always wins, and a row measured at another speed is scaled
	// through ap_scale_when_ms.
	constexpr int kApSpeedBucketTolerance = 6; // 0.06 of playback speed

	int ap_speed_bucket(float speed)
	{
		if (!(speed > 0.05f) || speed > 4.f)
			return 0;
		return (std::clamp)(static_cast<int>(std::lround(speed * 100.f)), 10, 400);
	}

	std::string ap_learned_key(const std::string& id, float speed)
	{
		const int bucket = ap_speed_bucket(speed);
		if (bucket == 0)
			return id;
		return id + "@" + std::to_string(bucket);
	}

	// A row whose wall time sits well past the speed-scaled normal rows for
	// the same id is a windup/crit variant (e.g. greataxe crit at ~720-830ms
	// vs ~350-540ms normal). Such a row must never be borrowed as the
	// cross-speed fallback for a normal clip at another speed; the normal
	// clip would be scheduled hundreds of ms early and guardbroken.
	int ap_scale_when_ms(int when_ms, float row_speed, float live_speed);

	bool ap_learned_is_windup_outlier(const std::string& id, float cand_speed,
		int cand_when)
	{
		int baseline = 0x7fffffff;
		for (const auto& kv : g_ap_learned)
		{
			const ap_learned_row_t& r = kv.second;
			if (!r.confirmed || r.id != id || r.speed_bucket <= 0)
				continue;
			if (r.speed_bucket == ap_speed_bucket(cand_speed))
				continue;
			const int proj = ap_scale_when_ms(r.when_ms,
				static_cast<float>(r.speed_bucket) / 100.f, cand_speed);
			if (proj < baseline)
				baseline = proj;
		}
		return baseline != 0x7fffffff && cand_when > baseline + 170;
	}

	const deepwoken::anim_time_t* ap_learned_find(const std::string& id, float speed,
		float* out_speed = nullptr)
	{
		if (id.empty())
			return nullptr;
		const int bucket = ap_speed_bucket(speed);
		if (bucket != 0)
		{
			for (int d = 0; d <= kApSpeedBucketTolerance; ++d)
			{
				for (int sign = 0; sign < (d == 0 ? 1 : 2); ++sign)
				{
					const int cand = sign == 0 ? bucket + d : bucket - d;
					const auto it = g_ap_learned.find(
						id + "@" + std::to_string(cand));
					if (it != g_ap_learned.end() && it->second.confirmed)
					{
						if (out_speed)
							*out_speed = static_cast<float>(cand) / 100.f;
						return &it->second.entry;
					}
				}
			}
		}
		// If the live bucket has pending observations (1-2 hits) but no
		// confirmed row yet, the clip is still being measured. Never borrow a
		// different speed's row here: the cross-speed projection is off by
		// enough to miss the parry window on that bucket, and the pending
		// hits are already on disk waiting for their next sample to confirm.
		if (bucket != 0)
		{
			for (int d = 0; d <= kApSpeedBucketTolerance; ++d)
			{
				for (int sign = 0; sign < (d == 0 ? 1 : 2); ++sign)
				{
					const int cand = sign == 0 ? bucket + d : bucket - d;
					const auto it = g_ap_learned.find(
						id + "@" + std::to_string(cand));
					if (it != g_ap_learned.end() && !it->second.confirmed
						&& !it->second.samples.empty())
						return nullptr;
				}
			}
		}
		// Cross-speed fallback: a confirmed row measured at another speed
		// still predicts the hit through ap_scale_when_ms (wall = L + K/speed).
		// Exact-bucket rows above always win; otherwise take the confirmed row
		// whose measured speed is closest to the live track speed.
		if (bucket != 0)
		{
			const ap_learned_row_t* best_row = nullptr;
			int best_diff = 0x7fffffff;
			for (const auto& kv : g_ap_learned)
			{
				const ap_learned_row_t& row = kv.second;
				if (!row.confirmed || row.id != id || row.speed_bucket <= 0)
					continue;
				if (ap_learned_is_windup_outlier(id, speed, row.when_ms))
					continue;
				const int diff = row.speed_bucket > bucket
					? row.speed_bucket - bucket : bucket - row.speed_bucket;
				if (diff < best_diff)
				{
					best_diff = diff;
					best_row = &row;
				}
			}
			if (best_row != nullptr)
			{
				if (out_speed)
					*out_speed = static_cast<float>(best_row->speed_bucket) / 100.f;
				return &best_row->entry;
			}
		}
		// Legacy id-only row (v2 file): usable only when the clip was measured
		// at the default attack speed, which is what those rows were.
		const auto legacy = g_ap_learned.find(id);
		if (legacy != g_ap_learned.end() && legacy->second.confirmed)
		{
			if (out_speed)
				*out_speed = kApStaticRefSpeed;
			return &legacy->second.entry;
		}
		return nullptr;
	}

	// Impact wall time is the fixed replication/poll latency plus the clip time
	// of the hit pose divided by playback speed (live dummies: ~537ms at 0.56,
	// ~460ms at 0.675, ~408ms at 0.81, i.e. ~105ms + ~240ms/speed). Rows store a
	// wall time at the speed they were measured at, so re-normalise the row to
	// the live track speed before scheduling. Moving a target earlier gets a
	// small extra margin (a parry registered early still covers the hit, a late
	// one never does); a row already at the live speed is unchanged.
	int ap_scale_when_ms(int when_ms, float row_speed, float live_speed)
	{
		if (when_ms <= 0 || !(row_speed > 0.05f) || !(live_speed > 0.05f)
			|| !std::isfinite(row_speed) || !std::isfinite(live_speed))
			return when_ms;
		const float rs = (std::clamp)(row_speed, 0.2f, 1.6f);
		const float ls = (std::clamp)(live_speed, 0.2f, 1.6f);
		if ((std::fabs)(rs - ls) < 0.03f)
			return when_ms;
		const float span = static_cast<float>(when_ms) - kApWallLatencyMs;
		if (span <= 0.f)
			return when_ms;
		const float scaled = kApWallLatencyMs + span * rs / ls;
		return (std::clamp)(static_cast<int>(std::lround(scaled)), 40, 4000);
	}

	// Running hit-delay prior from accepted samples. Used only to rank
	// competing uncalibrated watches at IMPACT (the swing whose age is nearest
	// the measured hit delay is the likely owner of the drop). Stays 0 until
	// real samples exist; the old recency rule runs until then.
	int g_ap_prior_when_ms{ 0 };
	std::vector<int> g_ap_recent_when{};
	std::uint64_t g_ap_last_health_poll_ms{ 0 };

	// Global, per-user AP store: %LOCALAPPDATA%\NIGHTFALL\autoparry. It lives
	// outside the exe directory so updating/replacing the binary never wipes
	// learned rows, observations, or human timings. Legacy exe-local files
	// are copied in once when the shared copy does not exist yet.
	std::string ap_shared_path(const char* name)
	{
		const std::string base = config::base_dir();
		const std::string dir = base + "\\autoparry";
		CreateDirectoryA(base.c_str(), nullptr);
		CreateDirectoryA(dir.c_str(), nullptr);
		const std::string dst = dir + "\\" + name;
		if (GetFileAttributesA(dst.c_str()) == INVALID_FILE_ATTRIBUTES)
		{
			char buf[MAX_PATH]{};
			const DWORD len = GetModuleFileNameA(nullptr, buf, MAX_PATH);
			std::string exe(buf, len > 0 && len < MAX_PATH ? len : 0);
			const std::size_t slash = exe.find_last_of("\\/");
			const std::string legacy = (slash != std::string::npos
				? exe.substr(0, slash + 1) : std::string()) + name;
			if (GetFileAttributesA(legacy.c_str()) != INVALID_FILE_ATTRIBUTES)
				CopyFileA(legacy.c_str(), dst.c_str(), TRUE);
		}
		return dst;
	}

	// Crash-safe persistence: write a temp file next to the target, snapshot
	// the previous good file to .bak, then atomically replace. Confirmed data
	// is never left truncated by an update, crash, or mid-write kill.
	bool ap_write_atomic(const char* path, const std::string& data)
	{
		const std::string tmp = std::string(path) + ".tmp";
		{
			std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
			if (!f)
				return false;
			f.write(data.data(), static_cast<std::streamsize>(data.size()));
			f.flush();
			if (!f.good())
				return false;
		}
		if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES)
			CopyFileA(path, (std::string(path) + ".bak").c_str(), FALSE);
		if (!MoveFileExA(tmp.c_str(), path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
		{
			DeleteFileA(path);
			if (!MoveFileExA(tmp.c_str(), path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
				return false;
		}
		return true;
	}

	const char* ap_learned_path()
	{
		static const std::string path = ap_shared_path("autoparry-learned.json");
		return path.c_str();
	}

	const char* ap_obs_path()
	{
		static const std::string path = ap_shared_path("autoparry-observations.json");
		return path.c_str();
	}

	// Every non-chip attributed impact is appended here before any
	// calibration gate runs, so observations for all attacks (static,
	// learned, windup, contested, late-join) survive a restart.
	std::unordered_map<std::string, std::vector<int>> g_ap_obs{};
	constexpr std::size_t kApObsMaxPerKey = 32;
	constexpr std::size_t kApObsMaxKeys = 1024;

	void ap_obs_save()
	{
		std::string out = "{\n  \"version\": 1,\n  \"clock\": \"wall\",\n  \"observations\": [\n";
		bool first = true;
		for (const auto& kv : g_ap_obs)
		{
			if (kv.second.empty())
				continue;
			const std::size_t at = kv.first.rfind('@');
			const std::string id = at == std::string::npos ? kv.first : kv.first.substr(0, at);
			const int bucket = at == std::string::npos ? 56 : std::atoi(kv.first.c_str() + at + 1);
			char speed_buf[16]{};
			std::snprintf(speed_buf, sizeof(speed_buf), "%.2f", static_cast<double>(bucket) / 100.0);
			if (!first)
				out += ",\n";
			first = false;
			out += "    {\"id\":\"" + id + "\",\"speed\":" + speed_buf + ",\"hits\":[";
			for (std::size_t i = 0; i < kv.second.size(); ++i)
			{
				if (i)
					out += ",";
				out += std::to_string(kv.second[i]);
			}
			out += "]}";
		}
		out += "\n  ]\n}\n";
		ap_write_atomic(ap_obs_path(), out);
	}

	void ap_learned_save()
	{
		std::string out = "{\n  \"version\": 4,\n  \"clock\": \"wall\",\n  \"rows\": [\n";
		bool first = true;
		for (const auto& kv : g_ap_learned)
		{
			// Pending rows (samples < min) are persisted too so windup
			// observations accumulate across restarts instead of restarting
			// from zero every launch. They stay unschedulable until confirmed.
			if (kv.second.id.empty() || kv.second.samples.empty())
				continue;
			if (!first)
				out += ",\n";
			first = false;
			char speed_buf[16]{};
			std::snprintf(speed_buf, sizeof(speed_buf), "%.2f",
				static_cast<double>(kv.second.speed_bucket) / 100.0);
			out += "    {\"id\":\"" + kv.second.id + "\",\"speed\":" + speed_buf
				+ ",\"when_ms\":"
				+ std::to_string(kv.second.when_ms) + ",\"samples\":"
				+ std::to_string(kv.second.samples.size()) + ",\"confirmed\":"
				+ (kv.second.confirmed ? "1" : "0")
				+ ",\"clean\":" + std::to_string(kv.second.clean)
				+ ",\"fail\":" + std::to_string(kv.second.fail_streak)
				+ ",\"alt_when\":" + std::to_string(kv.second.alt_when_ms)
				+ ",\"alt_count\":" + std::to_string(kv.second.alt_count)
				+ ",\"alt_clean\":" + std::to_string(kv.second.alt_clean)
				+ ",\"obs\":[";
			for (std::size_t i = 0; i < kv.second.samples.size(); ++i)
			{
				if (i)
					out += ",";
				out += std::to_string(kv.second.samples[i]);
			}
			out += "],\"clock\":\"wall\"}";
		}
		out += "\n  ]\n}\n";
		ap_write_atomic(ap_learned_path(), out);
	}

	void ap_learned_load()
	{
		std::ifstream f(ap_learned_path(), std::ios::binary);
		if (!f)
			return;
		std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
		if (s.empty() || s.size() > 65536)
			return;
		// Only wall-clock rows are valid. Version 1 files were authored from
		// the playhead clock (roughly half wall speed) and would schedule
		// presses hundreds of ms early; reject them whole.
		if (s.find("\"clock\": \"wall\"") == std::string::npos
			&& s.find("\"clock\":\"wall\"") == std::string::npos)
		{
			ap_logf("CALIB_LOAD skipped=legacy_clock (autoparry-learned.json is not wall-clock v2; delete or let it be rewritten)");
			return;
		}
		std::size_t pos = 0;
		int loaded = 0;
		while (true)
		{
			const std::size_t idp = s.find("\"id\"", pos);
			if (idp == std::string::npos)
				break;
			const std::size_t c1 = s.find(':', idp);
			const std::size_t q1 = c1 == std::string::npos ? c1 : s.find('"', c1 + 1);
			const std::size_t q2 = q1 == std::string::npos ? q1 : s.find('"', q1 + 1);
			const std::size_t wp = q2 == std::string::npos ? q2 : s.find("\"when_ms\"", q2);
			if (wp == std::string::npos)
				break;
			const std::size_t wc = s.find(':', wp);
			if (wc == std::string::npos)
				break;
			const int when = std::atoi(s.c_str() + wc + 1);
			const std::string id = s.substr(q1 + 1, q2 - q1 - 1);
			pos = wc + 1;
			if (id.empty() || id.size() > 40 || id.find('"') != std::string::npos)
				continue;
			if (when < kApCalibMinWhenMs || when > kApCalibMaxWhenMs)
				continue;
			// v3 rows carry the attack speed the sample was measured at. v2
			// rows were all measured on 0.56-speed dummies, so they default
			// to that bucket instead of being dropped.
			float speed = 0.56f;
			// Row layout is {"id":...,"speed":X,"when_ms":Y,...}; parse the
			// speed that belongs to THIS row (between the id quote and wp).
			const std::size_t speed_pos = s.find("\"speed\"", q2);
			if (speed_pos != std::string::npos && speed_pos < wp)
			{
				const std::size_t speed_colon = s.find(':', speed_pos);
				if (speed_colon != std::string::npos && speed_colon < wp)
					speed = static_cast<float>(std::atof(s.c_str() + speed_colon + 1));
			}
			const std::size_t row_end_raw = s.find("\"id\"", wp);
			const std::size_t row_end = row_end_raw == std::string::npos ? s.size() : row_end_raw;
			const std::string seg = s.substr(wp, row_end - wp);
			bool confirmed = true;
			{
				const std::size_t cp = seg.find("\"confirmed\"");
				if (cp != std::string::npos)
				{
					const std::size_t cc = seg.find(':', cp);
					if (cc != std::string::npos)
					{
						std::size_t vp = cc + 1;
						while (vp < seg.size() && (seg[vp] == ' ' || seg[vp] == '\t'))
							++vp;
						if (vp < seg.size())
							confirmed = seg[vp] == '1' || seg[vp] == 't';
					}
				}
			}
			std::vector<int> obs;
			{
				const std::size_t op = seg.find("\"obs\"");
				if (op != std::string::npos)
				{
					const std::size_t lb = seg.find('[', op);
					const std::size_t rb = lb == std::string::npos ? lb : seg.find(']', lb + 1);
					if (lb != std::string::npos && rb != std::string::npos)
					{
						std::size_t cur = lb + 1;
						while (cur < rb)
						{
							const std::size_t comma = seg.find(',', cur);
							const std::size_t stop = (comma == std::string::npos || comma > rb) ? rb : comma;
							const int v = std::atoi(seg.c_str() + cur);
							if (v >= kApCalibMinWhenMs && v <= kApCalibMaxWhenMs)
								obs.push_back(v);
							if (obs.size() >= static_cast<std::size_t>(kApCalibMaxSamples))
								break;
							if (stop >= rb)
								break;
							cur = stop + 1;
						}
					}
				}
			}
			const std::string key = ap_learned_key(id, speed);
			const deepwoken::anim_time_t* st = deepwoken::find_attack_anim(id);
			if (st != nullptr && st->delay_ms >= 0
				&& (std::fabs)(speed - kApStaticRefSpeed) < 0.03f)
				continue; // static row wins only in its own speed bucket
			if (g_ap_learned.find(key) == g_ap_learned.end()
				&& g_ap_learned.size() >= kApCalibMaxRows)
				break;
			ap_learned_row_t& row = g_ap_learned[key];
			row.id = id;
			row.speed_bucket = ap_speed_bucket(speed);
			row.label = st != nullptr && st->label ? st->label : "runtime_learned";
			row.when_ms = when;
			row.confirmed = confirmed;
			auto read_int_field = [&](const char* name) -> int
			{
				const std::string pat = std::string("\"") + name + "\"";
				const std::size_t fp = seg.find(pat);
				if (fp == std::string::npos)
					return 0;
				const std::size_t fc = seg.find(':', fp);
				if (fc == std::string::npos)
					return 0;
				return std::atoi(seg.c_str() + fc + 1);
			};
			row.clean = (std::max)(0, read_int_field("clean"));
			row.fail_streak = (std::max)(0, read_int_field("fail"));
			row.alt_when_ms = (std::max)(0, read_int_field("alt_when"));
			row.alt_count = (std::max)(0, read_int_field("alt_count"));
			row.alt_clean = (std::max)(0, read_int_field("alt_clean"));
			if (!obs.empty())
				row.samples = obs;
			else
				row.samples.assign(static_cast<std::size_t>(kApCalibMinSamples), when);
			ap_learned_rebuild_entry(row);
			++loaded;
		}
		if (loaded > 0)
			ap_logf("CALIB_LOAD rows=%d path=%s", loaded, ap_learned_path());
	}

	bool ap_learned_trusted(const ap_learned_row_t& row)
	{
		return row.confirmed && row.clean >= kApTrustClean;
	}

	bool ap_learned_is_trusted(const std::string& id, float speed)
	{
		const int bucket = ap_speed_bucket(speed);
		if (bucket <= 0)
			return false;
		const auto it = g_ap_learned.find(id + "@" + std::to_string(bucket));
		return it != g_ap_learned.end() && ap_learned_trusted(it->second);
	}

	// Outcome feedback from the executor. Clean parries raise trust; a row
	// that keeps failing while a consistent alternate timing exists hands
	// over to that alternate instead of being clobbered by calibration.
	void ap_learned_note_result(const std::string& id, float speed, bool clean,
		int measured_when = 0)
	{
		const int bucket = ap_speed_bucket(speed);
		if (id.empty() || bucket <= 0)
			return;
		const std::string key = id + "@" + std::to_string(bucket);
		const auto it = g_ap_learned.find(key);
		if (it == g_ap_learned.end() || !it->second.confirmed)
			return;
		ap_learned_row_t& row = it->second;
		if (clean)
		{
			if (row.clean < 1000)
				++row.clean;
			row.fail_streak = 0;
		}
		else
		{
			if (row.fail_streak < 1000)
				++row.fail_streak;
			// An untrusted row that keeps failing and has a real measured
			// impact far outside its stored value is simply wrong: correct it
			// immediately instead of leaving it mis-scheduled.
			const int delta = measured_when > row.when_ms
				? measured_when - row.when_ms : row.when_ms - measured_when;
			if (!ap_learned_trusted(row) && measured_when > 0
				&& delta > 60 && row.fail_streak >= 2)
			{
				const int old_when = row.when_ms;
				row.when_ms = measured_when;
				row.samples.assign(static_cast<std::size_t>(kApCalibMinSamples), measured_when);
				row.fail_streak = 0;
				ap_learned_rebuild_entry(row);
				ap_learned_save();
				ap_logf("ROW_CORRECT id=%s speed=%.2f from_ms=%d to_ms=%d reason=repeated_failures_untrusted",
					row.id.c_str(), static_cast<double>(row.speed_bucket) / 100.0,
					old_when, row.when_ms);
				return;
			}
		}
		// A trusted row that has now failed four times in a row while a
		// second timing was independently observed at least three times is
		// defending the wrong variant (normal vs crit/windup). Swap to the
		// observed alternate, keeping the old timing as the candidate.
		if (row.fail_streak >= 3 && row.alt_when_ms > 0
			&& row.alt_count >= kApVariantMinSamples)
		{
			const int old_when = row.when_ms;
			row.when_ms = row.alt_when_ms;
			row.samples.assign(static_cast<std::size_t>(kApCalibMinSamples), row.when_ms);
			row.clean = (std::max)(row.clean, kApTrustClean);
			row.fail_streak = 0;
			row.alt_when_ms = old_when;
			row.alt_count = 1;
			row.alt_clean = 0;
			ap_learned_rebuild_entry(row);
			ap_learned_save();
			ap_logf("ROW_SWITCH id=%s speed=%.2f from_ms=%d to_ms=%d reason=repeated_failures_with_observed_variant",
				row.id.c_str(), static_cast<double>(row.speed_bucket) / 100.0,
				old_when, row.when_ms);
			return;
		}
		ap_learned_save();
	}

	// Playhead-derived clip time at impact (TimePosition / Speed). Returns
	// false when the track was reused, stopped, looped, or its frozen playhead
	// disagrees with the wall-clock estimate, so the caller falls back to wall.
	bool ap_track_playhead_elapsed_ms(std::uint64_t track, const std::string& expected_id,
		std::int64_t wall_at_clip_ms, std::int64_t* out_ms)
	{
		if (!out_ms || expected_id.empty() || track < 0x10000
			|| track >= 0x00007FFFFFFFFFFFULL)
			return false;
		const std::uint64_t animation = memory->read<std::uint64_t>(
			track + Offsets::AnimationTrack::Animation);
		if (animation < 0x10000 || animation >= 0x00007FFFFFFFFFFFULL)
			return false;
		if (cached_asset_id(animation) != expected_id)
			return false; // track reused for a different clip
		if (Offsets::AnimationTrack::Looped
			&& memory->read<unsigned char>(track + Offsets::AnimationTrack::Looped) != 0)
			return false;
		const float t = memory->read<float>(track + Offsets::AnimationTrack::TimePosition);
		float s = memory->read<float>(track + Offsets::AnimationTrack::Speed);
		if (!std::isfinite(t) || t <= 0.f || !std::isfinite(s))
			return false;
		if (s <= 0.05f || s > 20.f)
			s = 1.f;
		const double elapsed = static_cast<double>(t) / static_cast<double>(s) * 1000.0;
		if (elapsed <= 0.0 || elapsed > 5000.0)
			return false;
		const std::int64_t ph = static_cast<std::int64_t>(elapsed);
		if (wall_at_clip_ms > 0)
		{
			const std::int64_t diff = ph > wall_at_clip_ms
				? ph - wall_at_clip_ms : wall_at_clip_ms - ph;
			if (diff > 350)
				return false;
		}
		*out_ms = ph;
		return true;
	}

	// A competing watch is any still-pending swing that could own the same
	// health drop: the same enemy's own previous swing within
	// kApCalibOverlapMs, or any enemy's swing within kApCalibSimultaneousMs
	// of this clip start. Watches already consumed by their own IMPACT were
	// erased from g_ap_watches, so only genuinely live rivals count. (The old
	// blanket "any watch in the last 500ms" rule rejected every swing in a
	// multi-dummy swarm.)
	bool ap_calib_ambiguous(const ap_watch_t& w)
	{
		for (const ap_watch_t& o : g_ap_watches)
		{
			if (o.swing_id == w.swing_id)
				continue;
			if (o.clip_start > w.clip_start)
			{
				if (o.clip_start - w.clip_start
					<= static_cast<std::uint64_t>(kApCalibSimultaneousMs))
					return true;
				continue;
			}
			const std::uint64_t ago = w.clip_start - o.clip_start;
			if (o.enemy_addr == w.enemy_addr)
			{
				if (ago <= static_cast<std::uint64_t>(kApCalibOverlapMs))
					return true;
			}
			else if (ago <= static_cast<std::uint64_t>(kApCalibSimultaneousMs))
			{
				return true;
			}
		}
		return false;
	}

	int ap_calib_median(std::vector<int> values)
	{
		if (values.empty())
			return 0;
		std::sort(values.begin(), values.end());
		const std::size_t mid = values.size() / 2;
		if (values.size() % 2 == 1)
			return values[mid];
		return (values[mid - 1] + values[mid]) / 2;
	}

	void ap_calib_note_accepted(int when)
	{
		g_ap_recent_when.push_back(when);
		if (g_ap_recent_when.size() > 32)
			g_ap_recent_when.erase(g_ap_recent_when.begin());
		g_ap_prior_when_ms = ap_calib_median(g_ap_recent_when);
	}

	void ap_obs_record(const std::string& id, float speed, int at_clip)
	{
		if (id.empty() || at_clip < 30 || at_clip > 3000)
			return;
		if (ap_speed_bucket(speed) <= 0)
			return;
		const std::string key = ap_learned_key(id, speed);
		auto it = g_ap_obs.find(key);
		if (it == g_ap_obs.end())
		{
			if (g_ap_obs.size() >= kApObsMaxKeys)
				return;
			it = g_ap_obs.emplace(key, std::vector<int>{}).first;
		}
		std::vector<int>& v = it->second;
		v.push_back(at_clip);
		if (v.size() > kApObsMaxPerKey)
			v.erase(v.begin());
		ap_obs_save();
	}

	// Merge saved observations into the learned table at startup. A key with
	// >= kApCalibMinSamples consistent hits restores/confirms a schedulable
	// row, so an attack learned in an earlier session does not have to be
	// tanked again after a restart. Static calibrated rows stay authoritative.
	void ap_obs_merge(const std::string& id, float speed, const std::vector<int>& hits)
	{
		const int bucket = ap_speed_bucket(speed);
		if (id.empty() || bucket <= 0 || hits.empty())
			return;
		const deepwoken::anim_time_t* st = deepwoken::find_attack_anim(id);
		// A static row only owns its reference speed bucket; other buckets
		// may still be restored from observations.
		if (st != nullptr && st->delay_ms >= 0
			&& (std::fabs)(speed - kApStaticRefSpeed) < 0.03f)
			return;
		int best_count = 0;
		int best_center = 0;
		for (int c : hits)
		{
			int cnt = 0;
			for (int h : hits)
			{
				const int d = h > c ? h - c : c - h;
				if (d <= kApCalibToleranceMs)
					++cnt;
			}
			if (cnt > best_count || (cnt == best_count && c > best_center))
			{
				best_count = cnt;
				best_center = c;
			}
		}
		std::vector<int> cluster;
		for (int h : hits)
		{
			const int d = h > best_center ? h - best_center : best_center - h;
			if (d <= kApCalibToleranceMs)
				cluster.push_back(h);
		}
		if (cluster.size() > static_cast<std::size_t>(kApCalibMaxSamples))
			cluster.erase(cluster.begin(), cluster.end() - kApCalibMaxSamples);
		const int med = ap_calib_median(cluster);
		const std::string key = ap_learned_key(id, speed);
		auto it = g_ap_learned.find(key);
		if (best_count >= kApCalibMinSamples)
		{
			if (it == g_ap_learned.end())
			{
				if (g_ap_learned.size() >= kApCalibMaxRows)
					return;
				it = g_ap_learned.emplace(key, ap_learned_row_t{}).first;
			}
			ap_learned_row_t& row = it->second;
			if (!row.confirmed)
			{
				row.id = id;
				row.speed_bucket = bucket;
				if (row.label.empty() || row.label == "runtime_learned")
					row.label = st != nullptr && st->label ? st->label : "runtime_learned";
				row.samples = cluster;
				row.when_ms = med;
				row.confirmed = true;
				ap_learned_rebuild_entry(row);
				ap_learned_save();
				ap_logf("CALIB_RESTORE id=%s label=%s speed=%.2f when_ms=%d samples=%zu src=obs (timing restored from saved observations)",
					row.id.c_str(), row.label.c_str(),
					static_cast<double>(row.speed_bucket) / 100.0,
					row.when_ms, cluster.size());
			}
			else
			{
				// Already confirmed in autoparry-learned.json. Startup
				// observations are informational only: a single same-id clip
				// can have two real variants (normal vs windup/crit) and
				// saved hits from one must not silently clobber the other.
				// Live calibration in-session still handles recentering.
				const int d = med > row.when_ms ? med - row.when_ms : row.when_ms - med;
				if (d > kApCalibToleranceMs)
					ap_logf("OBS_NOTE id=%s speed=%.2f row_ms=%d obs_med=%d hits=%zu kept_row=1",
						row.id.c_str(),
						static_cast<double>(row.speed_bucket) / 100.0,
						row.when_ms, med, cluster.size());
			}
		}
		else if (it == g_ap_learned.end())
		{
			if (g_ap_learned.size() >= kApCalibMaxRows)
				return;
			ap_learned_row_t& row = g_ap_learned[key];
			row.id = id;
			row.speed_bucket = bucket;
			row.label = st != nullptr && st->label ? st->label : "runtime_learned";
			row.samples = hits;
			if (row.samples.size() > static_cast<std::size_t>(kApCalibMaxSamples))
				row.samples.erase(row.samples.begin(), row.samples.end() - kApCalibMaxSamples);
			row.when_ms = hits.back();
			row.confirmed = false;
			ap_learned_save();
			ap_logf("OBS_RESTORE id=%s label=%s speed=%.2f hits=%zu when_ms=%d confirmed=0 (pending observations restored)",
				row.id.c_str(), row.label.c_str(),
				static_cast<double>(row.speed_bucket) / 100.0,
				row.samples.size(), row.when_ms);
		}
	}

	void ap_obs_load()
	{
		std::ifstream f(ap_obs_path(), std::ios::binary);
		if (!f)
			return;
		std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
		if (s.empty() || s.size() > 1048576)
			return;
		if (s.find("\"clock\": \"wall\"") == std::string::npos
			&& s.find("\"clock\":\"wall\"") == std::string::npos)
			return;
		int keys = 0;
		std::size_t pos = 0;
		while (true)
		{
			const std::size_t idk = s.find("\"id\"", pos);
			if (idk == std::string::npos)
				break;
			const std::size_t icol = s.find(':', idk);
			if (icol == std::string::npos)
				break;
			const std::size_t q1 = s.find('"', icol + 1);
			const std::size_t q2 = q1 == std::string::npos ? q1 : s.find('"', q1 + 1);
			if (q1 == std::string::npos || q2 == std::string::npos)
				break;
			const std::string id = s.substr(q1 + 1, q2 - q1 - 1);
			const std::size_t obj_end_raw = s.find('}', q2);
			const std::size_t obj_end = obj_end_raw == std::string::npos ? s.size() : obj_end_raw;
			const std::string seg = s.substr(q2, obj_end - q2);
			float speed = 0.56f;
			const std::size_t sk = seg.find("\"speed\"");
			if (sk != std::string::npos)
			{
				const std::size_t col = seg.find(':', sk);
				if (col != std::string::npos)
					speed = static_cast<float>(std::atof(seg.c_str() + col + 1));
			}
			std::vector<int> hits;
			const std::size_t hk = seg.find("\"hits\"");
			if (hk != std::string::npos)
			{
				const std::size_t lb = seg.find('[', hk);
				const std::size_t rb = lb == std::string::npos ? lb : seg.find(']', lb + 1);
				if (lb != std::string::npos && rb != std::string::npos)
				{
					std::size_t cur = lb + 1;
					while (cur < rb && hits.size() < 32)
					{
						while (cur < rb && (seg[cur] == ' ' || seg[cur] == ','))
							++cur;
						if (cur >= rb)
							break;
						char* endp = nullptr;
						const long v = std::strtol(seg.c_str() + cur, &endp, 10);
						if (endp == seg.c_str() + cur)
							break;
						if (v >= 25 && v <= 3500)
							hits.push_back(static_cast<int>(v));
						cur = static_cast<std::size_t>(endp - seg.c_str());
					}
				}
			}
			if (!id.empty() && !hits.empty())
			{
				// Keep the loaded observations in memory too so the next
				// ap_obs_save() writes the full history instead of only
				// hits recorded since this launch.
				const std::string okey = ap_learned_key(id, speed);
				if (g_ap_obs.find(okey) == g_ap_obs.end()
					&& g_ap_obs.size() >= kApObsMaxKeys)
					break;
				std::vector<int>& kept = g_ap_obs[okey];
				for (int h : hits)
				{
					if (kept.size() < kApObsMaxPerKey)
						kept.push_back(h);
				}
				ap_obs_merge(id, speed, hits);
				++keys;
			}
			pos = obj_end + 1;
		}
		if (keys > 0)
			ap_obs_save();
		ap_logf("OBS_LOAD keys=%d path=%s", keys, ap_obs_path());
	}

	// --- optional human-timing mode ---------------------------------------
	// Records the player's own parry keypresses against detected enemy
	// swings and stores the reaction delay (press wall time minus the
	// swing's clip_start) per animation id + speed bucket. A row needs
	// kApHumanMinSamples presses in a consistent cluster before it is
	// confirmed; confirmed rows feed DETECT as "human_timed" timing
	// (when_ms = delay + ap_lead_ms so the scheduled press lands at the
	// recorded reaction delay). Static calibrated rows still win.
	constexpr int kApHumanMinSamples = 3;
	constexpr int kApHumanToleranceMs = 120;
	constexpr int kApHumanMinDelayMs = 30;
	constexpr int kApHumanMaxDelayMs = 1800;
	bool g_ap_human_key_down{ false };
	bool g_ap_human_mode_active{ false };

	struct ap_human_row_t
	{
		std::string id{};
		int speed_bucket{ 0 };
		int delay_ms{ 0 };
		bool confirmed{ false };
		std::vector<int> samples{};
		deepwoken::anim_time_t entry{};
	};
	std::unordered_map<std::string, ap_human_row_t> g_ap_human{};

	const char* ap_human_path()
	{
		static const std::string path = ap_shared_path("autoparry-human.json");
		return path.c_str();
	}

	int ap_human_when_ms(const ap_human_row_t& row)
	{
		return (std::clamp)(row.delay_ms + settings::deepwoken::ap_lead_ms, 40, 4000);
	}

	void ap_human_rebuild_entry(ap_human_row_t& row)
	{
		const int when = ap_human_when_ms(row);
		deepwoken::anim_time_t e{};
		const deepwoken::anim_time_t* st = deepwoken::find_attack_anim(row.id);
		// Any static row keeps its hitbox/range metadata; only the wall time
		// is replaced by the recorded human reaction for this speed bucket.
		if (st != nullptr)
		{
			e = *st;
			e.id = row.id.c_str();
			e.label = "human_timed";
			e.delay_ms = static_cast<std::int16_t>((std::clamp)(when, 0, 32767));
			if (e.action_count == 0)
			{
				e.actions[0] = deepwoken::anim_action_entry_t{};
				e.actions[0].type = deepwoken::anim_action::parry;
				e.action_count = 1;
			}
			e.action = deepwoken::anim_action::parry;
			e.actions[0].when_ms = static_cast<std::int16_t>(e.delay_ms);
			e.action_count = 1;
			row.entry = e;
			return;
		}
		e.id = row.id.c_str();
		e.label = "human_timed";
		e.delay_ms = static_cast<std::int16_t>((std::clamp)(when, 0, 32767));
		e.range = 0;
		e.action = deepwoken::anim_action::parry;
		e.tag = deepwoken::timing_tag::undefined;
		e.min_distance = 0.f;
		e.actions[0].type = deepwoken::anim_action::parry;
		e.actions[0].when_ms = e.delay_ms;
		e.actions[0].hitbox_x = e.actions[0].hitbox_y = e.actions[0].hitbox_z = 0.f;
		e.actions[0].ihbc = true;
		e.action_count = 1;
		e.dp = true;
		row.entry = e;
	}

	const deepwoken::anim_time_t* ap_human_find(const std::string& id, float speed,
		float* out_speed = nullptr)
	{
		if (id.empty())
			return nullptr;
		const int bucket = ap_speed_bucket(speed);
		if (bucket == 0)
			return nullptr;
		for (int d = 0; d <= kApSpeedBucketTolerance; ++d)
		{
			for (int sign = 0; sign < (d == 0 ? 1 : 2); ++sign)
			{
				const int cand = sign == 0 ? bucket + d : bucket - d;
				const auto it = g_ap_human.find(id + "@" + std::to_string(cand));
				if (it != g_ap_human.end() && it->second.confirmed)
				{
					ap_human_rebuild_entry(it->second);
					if (out_speed)
						*out_speed = static_cast<float>(cand) / 100.f;
					return &it->second.entry;
				}
			}
		}
		return nullptr;
	}

	void ap_human_save()
	{
		std::string out = "{\n  \"version\": 1,\n  \"clock\": \"wall\",\n  \"rows\": [\n";
		bool first = true;
		for (const auto& kv : g_ap_human)
		{
			const ap_human_row_t& row = kv.second;
			if (row.id.empty() || row.samples.empty())
				continue;
			if (!first)
				out += ",\n";
			first = false;
			char speed_buf[16]{};
			std::snprintf(speed_buf, sizeof(speed_buf), "%.2f",
				static_cast<double>(row.speed_bucket) / 100.0);
			out += "    {\"id\":\"" + row.id + "\",\"speed\":" + speed_buf
				+ ",\"delay_ms\":" + std::to_string(row.delay_ms)
				+ ",\"samples\":" + std::to_string(row.samples.size())
				+ ",\"confirmed\":" + (row.confirmed ? "1" : "0") + ",\"obs\":[";
			for (std::size_t i = 0; i < row.samples.size(); ++i)
			{
				if (i)
					out += ",";
				out += std::to_string(row.samples[i]);
			}
			out += "],\"clock\":\"wall\"}";
		}
		out += "\n  ]\n}\n";
		ap_write_atomic(ap_human_path(), out);
	}

	void ap_human_load()
	{
		std::ifstream f(ap_human_path(), std::ios::binary);
		if (!f)
			return;
		std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
		if (s.empty() || s.size() > 262144)
			return;
		if (s.find("\"clock\": \"wall\"") == std::string::npos
			&& s.find("\"clock\":\"wall\"") == std::string::npos)
			return;
		int loaded = 0;
		std::size_t pos = 0;
		while (true)
		{
			const std::size_t idk = s.find("\"id\"", pos);
			if (idk == std::string::npos)
				break;
			const std::size_t icol = s.find(':', idk);
			if (icol == std::string::npos)
				break;
			const std::size_t q1 = s.find('"', icol + 1);
			const std::size_t q2 = q1 == std::string::npos ? q1 : s.find('"', q1 + 1);
			if (q1 == std::string::npos || q2 == std::string::npos)
				break;
			const std::string id = s.substr(q1 + 1, q2 - q1 - 1);
			const std::size_t obj_end_raw = s.find('}', q2);
			const std::size_t obj_end = obj_end_raw == std::string::npos ? s.size() : obj_end_raw;
			const std::string seg = s.substr(q2, obj_end - q2);
			pos = obj_end + 1;
			if (id.empty() || id.size() > 40 || id.find('"') != std::string::npos)
				continue;
			float speed = 0.56f;
			{
				const std::size_t sk = seg.find("\"speed\"");
				if (sk != std::string::npos)
				{
					const std::size_t col = seg.find(':', sk);
					if (col != std::string::npos)
						speed = static_cast<float>(std::atof(seg.c_str() + col + 1));
				}
			}
			int delay = 0;
			{
				const std::size_t dk = seg.find("\"delay_ms\"");
				if (dk != std::string::npos)
				{
					const std::size_t col = seg.find(':', dk);
					if (col != std::string::npos)
						delay = std::atoi(seg.c_str() + col + 1);
				}
			}
			if (delay < kApHumanMinDelayMs || delay > kApHumanMaxDelayMs)
				continue;
			if (ap_speed_bucket(speed) <= 0)
				continue;
			bool confirmed = true;
			{
				const std::size_t ck = seg.find("\"confirmed\"");
				if (ck != std::string::npos)
				{
					const std::size_t col = seg.find(':', ck);
					if (col != std::string::npos)
					{
						std::size_t vp = col + 1;
						while (vp < seg.size() && (seg[vp] == ' ' || seg[vp] == '\t'))
							++vp;
						if (vp < seg.size())
							confirmed = seg[vp] == '1' || seg[vp] == 't';
					}
				}
			}
			std::vector<int> obs;
			{
				const std::size_t ok = seg.find("\"obs\"");
				if (ok != std::string::npos)
				{
					const std::size_t lb = seg.find('[', ok);
					const std::size_t rb = lb == std::string::npos ? lb : seg.find(']', lb + 1);
					if (lb != std::string::npos && rb != std::string::npos)
					{
						std::size_t cur = lb + 1;
						while (cur < rb && obs.size() < static_cast<std::size_t>(kApCalibMaxSamples))
						{
							while (cur < rb && (seg[cur] == ' ' || seg[cur] == ','))
								++cur;
							if (cur >= rb)
								break;
							char* endp = nullptr;
							const long v = std::strtol(seg.c_str() + cur, &endp, 10);
							if (endp == seg.c_str() + cur)
								break;
							if (v >= kApHumanMinDelayMs && v <= kApHumanMaxDelayMs)
								obs.push_back(static_cast<int>(v));
							cur = static_cast<std::size_t>(endp - seg.c_str());
						}
					}
				}
			}
			const deepwoken::anim_time_t* st = deepwoken::find_attack_anim(id);
			if (st != nullptr && st->delay_ms >= 0
				&& (std::fabs)(speed - kApStaticRefSpeed) < 0.03f)
				continue; // static row wins only in its own speed bucket
			const std::string key = ap_learned_key(id, speed);
			if (g_ap_human.find(key) == g_ap_human.end()
				&& g_ap_human.size() >= kApCalibMaxRows)
				break;
			ap_human_row_t& row = g_ap_human[key];
			row.id = id;
			row.speed_bucket = ap_speed_bucket(speed);
			row.delay_ms = delay;
			row.confirmed = confirmed;
			if (!obs.empty())
				row.samples = obs;
			else
				row.samples.assign(static_cast<std::size_t>(kApHumanMinSamples), delay);
			ap_human_rebuild_entry(row);
			++loaded;
		}
		if (loaded > 0)
			ap_logf("HUMAN_LOAD rows=%d path=%s", loaded, ap_human_path());
	}

	int ap_human_best_cluster(const std::vector<int>& samples, int* out_center)
	{
		int best_count = 0;
		int best_center = 0;
		for (int c : samples)
		{
			int cnt = 0;
			for (int h : samples)
			{
				const int d = h > c ? h - c : c - h;
				if (d <= kApHumanToleranceMs)
					++cnt;
			}
			if (cnt > best_count || (cnt == best_count && c > best_center))
			{
				best_count = cnt;
				best_center = c;
			}
		}
		if (out_center)
			*out_center = best_center;
		return best_count;
	}

	void ap_human_record(const std::string& id, float speed, const std::string& enemy,
		std::uint64_t swing_id, int delay_ms)
	{
		const deepwoken::anim_time_t* st = deepwoken::find_attack_anim(id);
		// A static calibrated row only owns its reference speed. At any other
		// speed a manual press is valid data for that speed bucket.
		if (st != nullptr && st->delay_ms >= 0
			&& (std::fabs)(speed - kApStaticRefSpeed) < 0.03f)
		{
			ap_logf("HUMAN_PRESS swing#%llu enemy=%s id=%s speed=%.2f delay_ms=%d result=skipped_static (static calibrated row wins at ref speed)",
				static_cast<unsigned long long>(swing_id), enemy.c_str(), id.c_str(),
				static_cast<double>(speed), delay_ms);
			return;
		}
		if (delay_ms < kApHumanMinDelayMs || delay_ms > kApHumanMaxDelayMs)
		{
			ap_logf("HUMAN_PRESS swing#%llu enemy=%s id=%s speed=%.2f delay_ms=%d result=rejected_range (min=%d max=%d)",
				static_cast<unsigned long long>(swing_id), enemy.c_str(), id.c_str(),
				static_cast<double>(speed), delay_ms, kApHumanMinDelayMs, kApHumanMaxDelayMs);
			return;
		}
		const std::string key = ap_learned_key(id, speed);
		auto it = g_ap_human.find(key);
		if (it == g_ap_human.end() && g_ap_human.size() >= kApCalibMaxRows)
		{
			// Never evict a confirmed human timing. Only an unconfirmed pending
			// row may be dropped to make space for a new observation.
			bool evicted = false;
			for (auto pit = g_ap_human.begin(); pit != g_ap_human.end(); ++pit)
			{
				if (!pit->second.confirmed)
				{
					g_ap_human.erase(pit);
					evicted = true;
					break;
				}
			}
			if (!evicted)
			{
				ap_logf("HUMAN_PRESS swing#%llu enemy=%s id=%s speed=%.2f delay_ms=%d result=table_full (confirmed rows kept, max=%zu)",
					static_cast<unsigned long long>(swing_id), enemy.c_str(), id.c_str(),
					static_cast<double>(speed), delay_ms, kApCalibMaxRows);
				return;
			}
		}
		ap_human_row_t& row = g_ap_human[key];
		if (row.id.empty())
		{
			row.id = id;
			row.speed_bucket = ap_speed_bucket(speed);
		}
		row.samples.push_back(delay_ms);
		if (row.samples.size() > static_cast<std::size_t>(kApCalibMaxSamples))
			row.samples.erase(row.samples.begin());
		const char* result = "pending";
		int center = 0;
		const int best_count = ap_human_best_cluster(row.samples, &center);
		auto cluster_median = [&](int c) -> int
		{
			std::vector<int> cluster;
			for (int v : row.samples)
			{
				const int d = v > c ? v - c : c - v;
				if (d <= kApHumanToleranceMs)
					cluster.push_back(v);
			}
			return ap_calib_median(cluster);
		};
		if (!row.confirmed)
		{
			if (best_count >= kApHumanMinSamples)
			{
				row.delay_ms = cluster_median(center);
				row.confirmed = true;
				result = "confirmed";
			}
		}
		else
		{
			const int delta = delay_ms > row.delay_ms
				? delay_ms - row.delay_ms : row.delay_ms - delay_ms;
			if (delta <= kApHumanToleranceMs)
			{
				result = "accepted";
			}
			else
			{
				// Once confirmed, a human row is permanent: a later different
				// timing is a different variant, not a reason to overwrite the
				// recorded reaction that already worked.
				result = "outlier_ignored";
			}
		}
		ap_human_rebuild_entry(row);
		ap_human_save();
		ap_logf("HUMAN_PRESS swing#%llu enemy=%s id=%s speed=%.2f delay_ms=%d samples=%zu confirmed=%d row_delay_ms=%d when_ms=%d result=%s",
			static_cast<unsigned long long>(swing_id), enemy.c_str(), id.c_str(),
			static_cast<double>(speed), delay_ms, row.samples.size(),
			row.confirmed ? 1 : 0, row.delay_ms, ap_human_when_ms(row), result);
	}

	// A recorded manual press is only valid if the swing was actually
	// defended: the attempt must resolve clean. Damage attributed to the
	// same swing discards the pending press instead of teaching a bad delay.
	struct ap_human_pending_t
	{
		std::uint64_t swing_id{ 0 };
		std::uint64_t expire_ms{ 0 };
		std::string id{};
		std::string enemy{};
		float speed{ 1.f };
		int delay_ms{ 0 };
	};
	std::vector<ap_human_pending_t> g_ap_human_pending{};

	void ap_human_commit(std::uint64_t swing_id)
	{
		for (auto it = g_ap_human_pending.begin(); it != g_ap_human_pending.end();)
		{
			if (it->swing_id != swing_id)
			{
				++it;
				continue;
			}
			ap_human_record(it->id, it->speed, it->enemy, it->swing_id, it->delay_ms);
			it = g_ap_human_pending.erase(it);
		}
	}

	void ap_human_discard(std::uint64_t swing_id)
	{
		for (auto it = g_ap_human_pending.begin(); it != g_ap_human_pending.end();)
		{
			if (it->swing_id == swing_id)
			{
				ap_logf("HUMAN_PRESS swing#%llu id=%s speed=%.2f delay_ms=%d result=discarded_damage (swing was not defended)",
					static_cast<unsigned long long>(it->swing_id), it->id.c_str(),
					static_cast<double>(it->speed), it->delay_ms);
				it = g_ap_human_pending.erase(it);
			}
			else
			{
				++it;
			}
		}
	}

	void ap_human_pending_tick(std::uint64_t now)
	{
		for (auto it = g_ap_human_pending.begin(); it != g_ap_human_pending.end();)
		{
			if (now > it->expire_ms)
			{
				ap_logf("HUMAN_PRESS swing#%llu id=%s speed=%.2f delay_ms=%d result=expired (no clean resolution)",
					static_cast<unsigned long long>(it->swing_id), it->id.c_str(),
					static_cast<double>(it->speed), it->delay_ms);
				it = g_ap_human_pending.erase(it);
			}
			else
			{
				++it;
			}
		}
		if (g_ap_human_pending.size() > 32)
			g_ap_human_pending.erase(g_ap_human_pending.begin(),
				g_ap_human_pending.begin() + (g_ap_human_pending.size() - 32));
	}

	void ap_human_poll()
	{
		const int parry_vk = settings::deepwoken::parry_key > 0
			? settings::deepwoken::parry_key : 'F';
		if (!settings::deepwoken::ap_human_timing)
		{
			g_ap_human_mode_active = false;
			g_ap_human_key_down = false;
			g_ap_human_pending.clear();
			return;
		}
		const SHORT ks = GetAsyncKeyState(parry_vk);
		const bool down = (ks & 0x8000) != 0;
		const bool pressed_since = (ks & 0x0001) != 0;
		if (!g_ap_human_mode_active)
		{
			// First poll after enabling: swallow the current key state so a
			// key already held before the mode turned on is not a press.
			g_ap_human_mode_active = true;
			g_ap_human_key_down = down;
			return;
		}
		const bool edge = (down || pressed_since) && !g_ap_human_key_down;
		g_ap_human_key_down = down;
		if (!edge)
			return;
		const std::uint64_t press_now = now_ms();
		int best = -1;
		std::uint64_t best_clip = 0;
		for (std::size_t i = 0; i < g_ap_watches.size(); ++i)
		{
			const ap_watch_t& w = g_ap_watches[i];
			if (w.human_recorded || w.id.empty() || w.clip_start > press_now)
				continue;
			const std::uint64_t age = press_now - w.clip_start;
			if (age < 25 || age > static_cast<std::uint64_t>(kApHumanMaxDelayMs + 200))
				continue;
			if (best < 0 || w.clip_start >= best_clip)
			{
				best = static_cast<int>(i);
				best_clip = w.clip_start;
			}
		}
		if (best < 0)
		{
			ap_logf("HUMAN_PRESS key=%s result=ignored_no_active_swing", ap_vk_label(parry_vk).c_str());
			return;
		}
		ap_watch_t& w = g_ap_watches[static_cast<std::size_t>(best)];
		w.human_recorded = true;
		const int delay_ms = static_cast<int>(press_now - w.clip_start);
		ap_human_pending_t p{};
		p.swing_id = w.swing_id;
		p.expire_ms = (std::max)(w.expire_ms, press_now + 1500) + 400;
		p.id = w.id;
		p.enemy = w.enemy;
		p.speed = w.speed;
		p.delay_ms = delay_ms;
		g_ap_human_pending.push_back(p);
		// Manual presses need their own attempt: outcome resolution (clean =>
		// commit sample, damage => discard) only runs on tracked attempts.
		// release_ms=0 + manual=true keeps the executor from sending key-ups
		// on the player's own held key.
		ap_attempt_note(w.swing_id, press_now, w.hit_ms, 0, w.enemy_addr,
			w.id, w.speed, true);
		ap_logf("HUMAN_PENDING swing#%llu enemy=%s id=%s speed=%.2f delay_ms=%d (waits for clean resolution)",
			static_cast<unsigned long long>(w.swing_id), w.enemy.c_str(), w.id.c_str(),
			static_cast<double>(w.speed), delay_ms);
	}

	void ap_calibration_observe(const ap_watch_t& w, std::uint64_t now,
		std::int64_t measured_when_ms, const char* src, bool contested = false)
	{
		// Record every attributed non-chip impact for every attack before any
		// learning/authority gate can skip it. These observations persist and
		// seed the learned table on the next launch.
		ap_obs_record(w.id, w.speed, static_cast<int>(measured_when_ms));
		// Only table-absent clips are learnable. Uncalibrated (-1) truth rows
		// stay telemetry-only by invariant.
		// Only table-absent clips ("no_table_entry") and static rows whose
		// delay is still unmeasured ("no_calibrated_timing", delay -1) are
		// learnable. A static calibrated row is never learned over.
		const bool table_absent = w.rejected == "no_table_entry";
		const bool table_uncal = w.rejected == "no_calibrated_timing";
		// Learnable: table-absent, uncalibrated static rows, and calibrated
		// runtime-learned rows (which may re-center on a new consistent
		// cluster, e.g. a windup at a new speed bucket). Static calibrated
		// rows are authoritative and returned before any row is touched.
		if (!w.calibrated && !table_absent && !table_uncal)
			return;
		if (w.id.empty() || measured_when_ms < kApCalibMinWhenMs
			|| measured_when_ms > kApCalibMaxWhenMs)
			return;
		const deepwoken::anim_time_t* st_row = deepwoken::find_attack_anim(w.id);
		// Static calibrated rows are authoritative only at their reference
		// speed. A real impact at another speed bucket may seed that bucket.
		if (st_row != nullptr && st_row->delay_ms >= 0
			&& (std::fabs)(w.speed - kApStaticRefSpeed) < 0.03f)
			return;
		if (w.first_seen_elapsed_ms > kApCalibMaxFirstSeenMs)
		{
			ap_logf("CALIB_SAMPLE swing#%llu id=%s when_ms=%lld src=%s first_seen=%dms skipped=late_join (max=%dms)",
				static_cast<unsigned long long>(w.swing_id), w.id.c_str(),
				static_cast<long long>(measured_when_ms), src,
				w.first_seen_elapsed_ms, kApCalibMaxFirstSeenMs);
			return;
		}
		if (contested)
		{
			ap_logf("CALIB_SAMPLE swing#%llu id=%s when_ms=%lld src=%s skipped=contested_impacts (second candidate within %dms)",
				static_cast<unsigned long long>(w.swing_id), w.id.c_str(),
				static_cast<long long>(measured_when_ms), src, kApCalibContestMs);
			return;
		}
		if (ap_calib_ambiguous(w))
		{
			ap_logf("CALIB_SAMPLE swing#%llu id=%s when_ms=%lld src=%s skipped=overlap",
				static_cast<unsigned long long>(w.swing_id), w.id.c_str(),
				static_cast<long long>(measured_when_ms), src);
			return;
		}
		const std::string key = ap_learned_key(w.id, w.speed);
		const auto existing_row = g_ap_learned.find(key);
		if (existing_row == g_ap_learned.end() && g_ap_learned.size() >= kApCalibMaxRows)
		{
			ap_logf("CALIB_SAMPLE swing#%llu id=%s when_ms=%lld src=%s skipped=table_full (max=%zu)",
				static_cast<unsigned long long>(w.swing_id), w.id.c_str(),
				static_cast<long long>(measured_when_ms), src, kApCalibMaxRows);
			return;
		}
		ap_learned_row_t& row = g_ap_learned[key];
		if (row.id.empty())
		{
			row.id = w.id;
			row.speed_bucket = ap_speed_bucket(w.speed);
			row.label = st_row != nullptr && st_row->label ? st_row->label : "runtime_learned";
		}
		const int when = static_cast<int>(measured_when_ms);
		if (row.confirmed)
		{
			const int delta = when > row.when_ms ? when - row.when_ms : row.when_ms - when;
			// A trusted row already defends. A disagreeing impact is a real
			// second variant (crit/windup), not a correction: remember it as
			// a candidate and leave the working timing untouched.
			if (ap_learned_trusted(row) && delta > kApRowAgreeMs)
			{
				if (row.alt_when_ms == 0
					|| (row.alt_when_ms > when ? row.alt_when_ms - when : when - row.alt_when_ms) > kApRowAgreeMs)
				{
					row.alt_when_ms = when;
					row.alt_count = 1;
					row.alt_clean = 0;
				}
				else
				{
					const int n = row.alt_count + 1;
					row.alt_when_ms = (row.alt_when_ms * row.alt_count + when) / n;
					row.alt_count = n;
				}
				ap_learned_save();
				ap_logf("CALIB_SAMPLE swing#%llu id=%s when_ms=%d src=%s confirmed=1 trusted=1 result=variant_recorded row_when_ms=%d alt_ms=%d alt_count=%d (trusted timing kept)",
					static_cast<unsigned long long>(w.swing_id), w.id.c_str(), when, src,
					row.when_ms, row.alt_when_ms, row.alt_count);
				return;
			}
			// Keep recent samples even when they disagree with the stored row:
			// a consistent new cluster (e.g. speed bucket misidentified) must be
			// able to re-center a confirmed row instead of being ignored forever.
			row.samples.push_back(when);
			if (row.samples.size() > static_cast<std::size_t>(kApCalibMaxSamples))
				row.samples.erase(row.samples.begin());
			const char* result = "accepted";
			if (delta <= kApCalibToleranceMs)
			{
				ap_calib_note_accepted(when);
			}
			else
			{
				result = "outlier_ignored";
				int best_count = 0, best_center = 0;
				for (int center : row.samples)
				{
					int count = 0;
					for (int s : row.samples)
					{
						const int d = s > center ? s - center : center - s;
						if (d <= kApCalibToleranceMs)
							++count;
					}
					if (count > best_count)
					{
						best_count = count;
						best_center = center;
					}
				}
				const int center_delta = best_center > row.when_ms ? best_center - row.when_ms : row.when_ms - best_center;
				if (best_count >= kApCalibMinSamples && center_delta > kApCalibToleranceMs)
				{
					std::vector<int> cluster;
					for (int s : row.samples)
					{
						const int d = s > best_center ? s - best_center : best_center - s;
						if (d <= kApCalibToleranceMs)
							cluster.push_back(s);
					}
					row.when_ms = ap_calib_median(cluster);
					row.samples = cluster;
					ap_learned_rebuild_entry(row);
					ap_learned_save();
					ap_calib_note_accepted(when);
					result = "recentered";
				}
				// Persist the observation even before the cluster reaches
				// min samples so a windup correction survives a restart.
				ap_learned_save();
			}
			ap_logf("CALIB_SAMPLE swing#%llu id=%s when_ms=%d src=%s confirmed=1 row_when_ms=%d delta=%d result=%s prior_ms=%d",
				static_cast<unsigned long long>(w.swing_id), w.id.c_str(), when, src,
				row.when_ms, delta, result, g_ap_prior_when_ms);
			return;
		}

		row.samples.push_back(when);
		if (row.samples.size() > static_cast<std::size_t>(kApCalibMaxSamples))
			row.samples.erase(row.samples.begin());
		row.when_ms = when;
		ap_calib_note_accepted(when);

		int best_count = 0;
		int best_center = 0;
		for (int center : row.samples)
		{
			int count = 0;
			for (int s : row.samples)
			{
				const int d = s > center ? s - center : center - s;
				if (d <= kApCalibToleranceMs)
					++count;
			}
			if (count > best_count)
			{
				best_count = count;
				best_center = center;
			}
		}
		if (best_count >= kApCalibMinSamples)
		{
			std::vector<int> cluster;
			for (int s : row.samples)
			{
				const int d = s > best_center ? s - best_center : best_center - s;
				if (d <= kApCalibToleranceMs)
					cluster.push_back(s);
			}
			const int lo = *std::min_element(cluster.begin(), cluster.end());
			const int hi = *std::max_element(cluster.begin(), cluster.end());
			row.when_ms = ap_calib_median(cluster);
			row.confirmed = true;
			ap_learned_rebuild_entry(row);
			ap_learned_save();
			ap_logf("CALIB id=%s label=%s speed=%.2f when_ms=%d samples=%zu cluster=%zu spread_ms=%d tolerance_ms=%d src=%s action=Parry confirmed=1 prior_ms=%d (runtime row learned; parry scheduling enabled)",
				row.id.c_str(), row.label.c_str(),
				static_cast<double>(row.speed_bucket) / 100.0,
				row.when_ms, row.samples.size(),
				cluster.size(), hi - lo, kApCalibToleranceMs, src, g_ap_prior_when_ms);
		}
		else
		{
			// Pending observations are saved so the same windup does not
			// have to be re-observed from scratch after every restart.
			ap_learned_save();
			ap_logf("CALIB_SAMPLE swing#%llu id=%s when_ms=%d src=%s samples=%zu best_cluster=%d/%d tolerance_ms=%d result=collecting prior_ms=%d",
				static_cast<unsigned long long>(w.swing_id), w.id.c_str(), when, src,
				row.samples.size(), best_count, kApCalibMinSamples, kApCalibToleranceMs,
				g_ap_prior_when_ms);
		}
	}

	void ap_health_tick(std::uint64_t now)
	{
		const std::uint64_t poll_gap = (g_ap_last_health_poll_ms && now > g_ap_last_health_poll_ms)
			? now - g_ap_last_health_poll_ms : 0;
		g_ap_last_health_poll_ms = now;
		const float hp = ap_read_local_health();
		if (hp < 0.f)
			return;

		if (g_ap_last_health < 0.f)
		{
			g_ap_last_health = hp;
		}
		else if (hp + 0.05f < g_ap_last_health)
		{
			g_ap_last_damage_ms = now;
			int pick = -1, second = -1;
			std::int64_t best_score = (std::numeric_limits<std::int64_t>::max)();
			std::int64_t second_score = (std::numeric_limits<std::int64_t>::max)();
			for (std::size_t i = 0; i < g_ap_watches.size(); ++i)
			{
				const ap_watch_t& w = g_ap_watches[i];
				if (now > w.expire_ms)
					continue;
				// A watch is stale the moment its owner starts a newer swing:
				// the damage that lands later belongs to the newer animation
				// (or another enemy), never to this old one. Without this a
				// long-lived watch in a multi-enemy fight steals the next hit
				// and writes a bogus 1500-2100ms sample into calibration.
				if (w.enemy_addr != 0)
				{
					const auto eit = g_ap_enemies.find(w.enemy_addr);
					if (eit != g_ap_enemies.end()
						&& eit->second.last_swing_seq != 0
						&& eit->second.last_swing_seq != w.swing_id
						&& eit->second.last_swing_clip_start > w.clip_start)
						continue;
				}
				std::int64_t score = 0;
				if (w.calibrated)
				{
					const std::uint64_t due = w.due_ms ? w.due_ms
						: w.clip_start + static_cast<std::uint64_t>(
							(std::max)(0, w.expected_when_ms));
					// Only attribute a drop to a calibrated swing when it lands
					// near that swing's scheduled hit time. Previously any
					// calibrated watch beat every uncalibrated one by score,
					// so an unknown clip's hit got credited to the next known
					// swing that had just started.
					const std::int64_t dev = static_cast<std::int64_t>(now)
						- static_cast<std::int64_t>(due);
					// A pressed swing whose damage lands far later than its
					// scheduled due is a windup/lead-in clip. Attribute it anyway
					// (penalised so any on-time watch wins) so the late wall hit
					// feeds calibration and persists instead of vanishing as an
					// orphan. Normal scheduling stays gated on 3 consistent hits.
					const bool late_windup = (w.pressed && dev > 350 && dev <= 1400)
						|| (!w.pressed && dev > 350 && dev <= 700);
					if (dev < -150 || (dev > 350 && !late_windup))
						continue;
					score = (dev >= 0 ? dev : -dev) + (late_windup ? 400 : 0);
				}
				else
				{
					// Uncalibrated clips have no per-row due. Once real samples
					// exist, rank each pending swing by how close its age is to
					// the measured hit delay (prior), so a dummy swarm credits
					// the swing that actually landed instead of the newest one.
					const std::int64_t since = static_cast<std::int64_t>(now)
						- static_cast<std::int64_t>(w.clip_start);
					if (since < 40 || since > 2500)
						continue;
					if (g_ap_prior_when_ms > 0)
					{
						const std::int64_t d = since - static_cast<std::int64_t>(g_ap_prior_when_ms);
						score = (d >= 0 ? d : -d) + 100;
					}
					else
					{
						score = since + 300;
					}
				}
				if (score < best_score)
				{
					second_score = best_score;
					second = pick;
					best_score = score;
					pick = static_cast<int>(i);
				}
				else if (score < second_score)
				{
					second_score = score;
					second = static_cast<int>(i);
				}
			}

			const double drop = static_cast<double>(hp) - static_cast<double>(g_ap_last_health);
			// Burn/bleed ticks land inside a parry watch window every ~400ms.
			// They are not the swing's impact: the watch stays pending for the
			// real hit, and a tick can never mark the attempt failed / lock
			// parry for 1.2s or feed a bogus calibration sample.
			const bool chip_drop = drop > -kApChipDamageHp;
			if (pick >= 0)
			{
				const ap_watch_t w = g_ap_watches[static_cast<std::size_t>(pick)];
				const std::int64_t at_clip = now >= w.clip_start
					? static_cast<std::int64_t>(now - w.clip_start) : 0;
				// Calibration and judgement always use wall-clock clip time
				// (now - clip_start), corrected for half the poll interval.
				// The track playhead (TimePosition / Speed) runs at roughly
				// half wall speed on live live clips and must never feed timing.
				std::int64_t measured_when = at_clip;
				const char* measured_src = "wall";
				const std::int64_t since_due = static_cast<std::int64_t>(now)
					- static_cast<std::int64_t>(w.due_ms);
				const std::int64_t since_press = w.pressed
					? static_cast<std::int64_t>(now) - static_cast<std::int64_t>(w.press_ms)
					: 0;
				// The drop happened somewhere inside (prev_poll, now]. Every
				// measured_when is sampled at `now` (wall and playhead both keep
				// advancing after the hit), so it overshoots by up to one poll.
				// Subtract half the observed poll gap as the midpoint estimate.
				int poll_corr = static_cast<int>((poll_gap / 2)
					> static_cast<std::uint64_t>(kApCalibMaxPollCorrectionMs)
					? kApCalibMaxPollCorrectionMs : poll_gap / 2);
				if (measured_when - poll_corr < 1)
					poll_corr = static_cast<int>(measured_when > 0 ? measured_when - 1 : 0);
				measured_when -= poll_corr;
				const bool contested = second >= 0
					&& second_score - best_score <= kApCalibContestMs;
				ap_logf("IMPACT swing#%llu enemy=%s id=%s label=%s calibrated=%d hp=%.1f->%.1f delta=%.1f at_clip_ms=%lld measured_when_ms=%lld measured_src=%s poll_gap_ms=%llu poll_corr_ms=%d contested=%d prior_ms=%d since_due_ms=%lld pressed=%d since_press_ms=%lld chip=%d rejected=%s",
					static_cast<unsigned long long>(w.swing_id),
					w.enemy.c_str(), w.id.c_str(), w.label.c_str(),
					w.calibrated ? 1 : 0,
					static_cast<double>(g_ap_last_health), static_cast<double>(hp), drop,
					static_cast<long long>(at_clip), static_cast<long long>(measured_when),
					measured_src,
					static_cast<unsigned long long>(poll_gap), poll_corr,
					contested ? 1 : 0, g_ap_prior_when_ms,
					static_cast<long long>(since_due),
					w.pressed ? 1 : 0, static_cast<long long>(since_press),
					chip_drop ? 1 : 0,
					w.rejected.empty() ? "-" : w.rejected.c_str());
				if (!chip_drop)
				{
					// Store the wall at_clip hit position; the poll-corrected midpoint
					// under-reads the real hit by ~poll/2 and schedules presses early.
					ap_calibration_observe(w, now, at_clip, measured_src, contested);
					const std::int64_t resolve_ms = (std::clamp)(
						settings::deepwoken::ap_attempt_resolve_ms, 40, 600);
					const bool late_attr = static_cast<std::int64_t>(now)
						> static_cast<std::int64_t>(w.hit_ms) + resolve_ms;
					ap_attempt_note_damage(w.swing_id, now, late_attr);
					ap_human_discard(w.swing_id);
					ap_learned_note_result(w.id, w.speed, false, static_cast<int>(at_clip));
					g_ap_damaged_swings.push_back(w.swing_id);
					g_ap_watches.erase(g_ap_watches.begin() + pick);
				}
			}
			else
			{
				ap_logf("IMPACT orphan hp=%.1f->%.1f delta=%.1f (no active detected swing)",
					static_cast<double>(g_ap_last_health), static_cast<double>(hp), drop);
			}
			++g_ap_sum_impacts;
		}
		g_ap_last_health = hp;

		for (auto it = g_ap_watches.begin(); it != g_ap_watches.end();)
		{
			if (now > it->expire_ms)
			{
				ap_logf("RESULT swing#%llu enemy=%s id=%s label=%s calibrated=%d outcome=%s hp=%.1f elapsed_ms=%llu pressed=%d since_press_ms=%lld since_due_ms=%lld rejected=%s",
					static_cast<unsigned long long>(it->swing_id),
					it->enemy.c_str(), it->id.c_str(), it->label.c_str(),
					it->calibrated ? 1 : 0,
					it->calibrated ? (it->pressed ? "no_damage_within_window" : "rejected_no_press")
						: "no_hit_observed",
					static_cast<double>(hp),
					static_cast<unsigned long long>(now - it->clip_start),
					it->pressed ? 1 : 0,
					it->pressed ? static_cast<long long>(now - it->press_ms) : -1LL,
					static_cast<long long>(now) - static_cast<long long>(it->due_ms),
					it->rejected.empty() ? "-" : it->rejected.c_str());
				it = g_ap_watches.erase(it);
			}
			else
			{
				++it;
			}
		}
	}

	// --- local animation watch after a key send ---------------------------
	struct ap_local_watch_t
	{
		bool active{ false };
		std::uint64_t press_ms{ 0 };
		std::uint64_t until_ms{ 0 };
		std::uint64_t swing_id{ 0 };
		bool stance_logged{ false }; // LOCALSTANCE already logged for this press
		std::unordered_map<std::uint64_t, std::string> seen{};
	};

	ap_local_watch_t g_ap_local_watch{};

	void ap_local_watch_arm(std::uint64_t now, std::uint64_t swing_id)
	{
		g_ap_local_watch.active = true;
		g_ap_local_watch.press_ms = now;
		g_ap_local_watch.until_ms = now + 450;
		g_ap_local_watch.swing_id = swing_id;
		g_ap_local_watch.stance_logged = false;
		g_ap_local_watch.seen.clear();
	}

	bool g_ap_block_held{ false };
	void ap_send_scancode_key_state(int vk, bool down);

	void ap_local_watch_tick(std::uint64_t now)
	{
		if (!g_ap_local_watch.active)
			return;
		if (now > g_ap_local_watch.until_ms)
		{
			ap_logf("LOCALANIM_RESULT swing#%llu tracks_seen=%zu window_ms=450",
				static_cast<unsigned long long>(g_ap_local_watch.swing_id),
				g_ap_local_watch.seen.size());
			g_ap_local_watch.active = false;
			return;
		}
		if (!game::local_character.address)
			return;
		const std::vector<active_anim_t> anims = read_active_animations(game::local_character);
		for (const active_anim_t& a : anims)
		{
			if (a.looped)
				continue;
			const auto it = g_ap_local_watch.seen.find(a.track);
			const bool changed = it != g_ap_local_watch.seen.end() && it->second != a.id;
			if (it == g_ap_local_watch.seen.end() || changed)
			{
				g_ap_local_watch.seen[a.track] = a.id;
				const deepwoken::anim_time_t* entry = deepwoken::find_attack_anim(a.id);
				ap_logf("LOCALANIM swing#%llu since_press=%llums event=%s track=0x%llx id=%s label=%s time=%.3f speed=%.3f playing=%d looped=0 keyF=%d block_held=%d",
					static_cast<unsigned long long>(g_ap_local_watch.swing_id),
					static_cast<unsigned long long>(now - g_ap_local_watch.press_ms),
					changed ? "changed" : "new",
					static_cast<unsigned long long>(a.track),
					a.id.empty() ? "(empty)" : a.id.c_str(),
					entry ? entry->label : "(unknown)",
					static_cast<double>(a.time), static_cast<double>(a.speed),
					a.playing ? 1 : 0,
					(GetAsyncKeyState(settings::deepwoken::parry_key > 0 ? settings::deepwoken::parry_key : 'F') & 0x8000) ? 1 : 0,
					g_ap_block_held ? 1 : 0);
				// Telemetry only. The game registers the parry press ~60-80ms
				// after SendInput, which shows up here as a new local stance
				// track near time 0 at speed ~1.0-1.1. The release is driven
				// from the press itself by ap_attempt_tick (short tap, a few
				// ms after key-down), so the key is never held through the
				// game's hold-for-block window and no release is sent from
				// this watch. A second track at speed >= 1.8 starting inside
				// the same window is logged as BLOCKSTANCE for diagnosis.
				const std::uint64_t since_press = now - g_ap_local_watch.press_ms;
				if (!g_ap_local_watch.stance_logged
					&& a.speed >= 0.85f && a.speed <= 1.25f
					&& a.time <= 0.06f && since_press >= 20 && since_press <= 160)
				{
					g_ap_local_watch.stance_logged = true;
					ap_logf("LOCALSTANCE swing#%llu since_press=%llums id=%s time=%.3f speed=%.3f release=short_tap",
						static_cast<unsigned long long>(g_ap_local_watch.swing_id),
						static_cast<unsigned long long>(since_press),
						a.id.empty() ? "(empty)" : a.id.c_str(),
						static_cast<double>(a.time), static_cast<double>(a.speed));
				}
				else if (a.speed >= 1.8f && a.time <= 0.08f
					&& since_press >= 20 && since_press <= 320)
				{
					ap_logf("BLOCKSTANCE swing#%llu since_press=%llums id=%s time=%.3f speed=%.3f",
						static_cast<unsigned long long>(g_ap_local_watch.swing_id),
						static_cast<unsigned long long>(since_press),
						a.id.empty() ? "(empty)" : a.id.c_str(),
						static_cast<double>(a.time), static_cast<double>(a.speed));
				}
			}
		}
	}

	// --- live Defender executor -------------------------------------------
	// Tasks fire at absolute due times on the ~8ms worker loop. At fire time
	// we revalidate (input allowed, still facing/in-range/alive) then send:
	//   Parry -> tap parry key (recorded for the 1.2s CD / 0.3s chain model)
	//   Parry on cooldown -> Dodge (enabled) / Vent / Block hold
	//   Dodge / Forced Full Dodge -> tap dodge key
	//   Start Block -> hold block key for ap_block_hold_ms, End Block releases
	//   Jump -> Space tap. Vent -> G tap.
	// Spatial hitbox model (from APC-Rewrite truth Timing/Action fields):
	//   box center = enemy root CFrame * CFrame.new(0, 0, (fhb ? -Z/2 : 0) + hso)
	//   (fhb shifts the box forward by half its depth; hso is +backwards/-forwards)
	//   and the box overlaps the local character body box (SAT).
	// Prediction extrapolates the enemy root by its linear velocity for
	// pfht + one-way latency (APC Defender.fsecs / HitboxOptions.extrapolate).
	struct ap_hitbox_spec_t
	{
		bool valid{ false };
		bool ignore{ false };
		float size_x{ 0.f };
		float size_y{ 0.f };
		float size_z{ 0.f };
		float local_z_offset{ 0.f }; // Roblox local +Z is backwards
	};

	ap_hitbox_spec_t ap_resolve_hitbox(const deepwoken::anim_time_t& entry,
		const deepwoken::anim_action_entry_t& act)
	{
		ap_hitbox_spec_t spec{};
		spec.ignore = act.ihbc;
		float x = act.hitbox_x, y = act.hitbox_y, z = act.hitbox_z;
		if (entry.duih || (x <= 0.f && y <= 0.f && z <= 0.f))
		{
			x = entry.hitbox_x;
			y = entry.hitbox_y;
			z = entry.hitbox_z;
		}
		if (!(x > 0.f) || !(y > 0.f) || !(z > 0.f))
			return spec;
		spec.valid = true;
		spec.size_x = x;
		spec.size_y = y;
		spec.size_z = z;
		float lz = 0.f;
		if (entry.fhb)
			lz -= z * 0.5f;
		lz += entry.hso;
		spec.local_z_offset = lz;
		return spec;
	}

	// Separating-axis test between the local character's axis-aligned body box
	// and the enemy attack's oriented hitbox box (APC Defender.hitbox creates
	// exactly this box from the attacker CFrame, fhb forward shift, hso offset
	// and size, then checks overlap against the local character). `margin`
	// expands the test slightly so sampling/rotation jitter does not cause a
	// false "not in hitbox" skip. out_margin is the smallest axis overlap
	// (positive when intersecting, negative when separated).
	bool ap_hitbox_overlaps_local(const deepwoken::snapshot_t& s, const math::vector3& enemy_pos,
		const math::matrix3& enemy_rot, const ap_hitbox_spec_t& spec, float margin,
		float* out_dist, float* out_margin)
	{
		if (!spec.valid)
			return true; // no spatial data -> do not block the press
		math::vector3 local_center = s.local_position;
		float a_half[3] = { 1.15f, 2.4f, 1.15f };
		if (s.local_bounds.valid)
		{
			local_center.x = (s.local_bounds.min.x + s.local_bounds.max.x) * 0.5f;
			local_center.y = (s.local_bounds.min.y + s.local_bounds.max.y) * 0.5f;
			local_center.z = (s.local_bounds.min.z + s.local_bounds.max.z) * 0.5f;
			a_half[0] = (std::max)(0.6f, (s.local_bounds.max.x - s.local_bounds.min.x) * 0.5f);
			a_half[1] = (std::max)(0.6f, (s.local_bounds.max.y - s.local_bounds.min.y) * 0.5f);
			a_half[2] = (std::max)(0.6f, (s.local_bounds.max.z - s.local_bounds.min.z) * 0.5f);
		}
		const math::vector3 local_off{ 0.f, 0.f, spec.local_z_offset };
		const math::vector3 shifted = enemy_rot * local_off;
		const math::vector3 box_center{
			enemy_pos.x + shifted.x, enemy_pos.y + shifted.y, enemy_pos.z + shifted.z };
		const float b_half[3] = { spec.size_x * 0.5f, spec.size_y * 0.5f, spec.size_z * 0.5f };
		const math::vector3 a_axis[3] = { { 1.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }, { 0.f, 0.f, 1.f } };
		const math::vector3 b_axis[3] = {
			{ enemy_rot.m[0][0], enemy_rot.m[1][0], enemy_rot.m[2][0] },
			{ enemy_rot.m[0][1], enemy_rot.m[1][1], enemy_rot.m[2][1] },
			{ enemy_rot.m[0][2], enemy_rot.m[1][2], enemy_rot.m[2][2] },
		};
		const math::vector3 d{
			box_center.x - local_center.x,
			box_center.y - local_center.y,
			box_center.z - local_center.z };
		auto dot = [](const math::vector3& a, const math::vector3& b)
		{
			return a.x * b.x + a.y * b.y + a.z * b.z;
		};
		float min_overlap = 1.0e9f;
		auto test_axis = [&](const math::vector3& raw) -> bool
		{
			const float len2 = dot(raw, raw);
			if (len2 < 1.0e-6f)
				return true; // parallel axes: covered by the face axes
			const float inv = 1.0f / std::sqrtf(len2);
			const math::vector3 L{ raw.x * inv, raw.y * inv, raw.z * inv };
			float ra = 0.f, rb = 0.f;
			for (int i = 0; i < 3; ++i)
			{
				ra += std::fabs(dot(a_axis[i], L)) * a_half[i];
				rb += std::fabs(dot(b_axis[i], L)) * b_half[i];
			}
			const float overlap = ra + rb + margin - std::fabs(dot(d, L));
			if (overlap < min_overlap)
				min_overlap = overlap;
			return overlap >= 0.f;
		};
		bool separated = false;
		for (int i = 0; i < 3 && !separated; ++i)
			if (!test_axis(a_axis[i]))
				separated = true;
		for (int i = 0; i < 3 && !separated; ++i)
			if (!test_axis(b_axis[i]))
				separated = true;
		for (int i = 0; i < 3 && !separated; ++i)
		{
			for (int j = 0; j < 3 && !separated; ++j)
			{
				const math::vector3 cross{
					a_axis[i].y * b_axis[j].z - a_axis[i].z * b_axis[j].y,
					a_axis[i].z * b_axis[j].x - a_axis[i].x * b_axis[j].z,
					a_axis[i].x * b_axis[j].y - a_axis[i].y * b_axis[j].x };
				if (!test_axis(cross))
					separated = true;
			}
		}
		if (out_dist)
			*out_dist = std::sqrtf(dot(d, d));
		if (out_margin)
			*out_margin = min_overlap;
		return !separated;
	}

	// --- hitbox debug overlay store -------------------------------------
	// Observer thread writes a box per caught swing at DETECT; render thread
	// projects and draws it while ap_debug_hitbox is on. Box geometry is
	// only computed when the truth row + action carry a usable hitbox
	// (uncalibrated rows with a static table entry still draw their box;
	// table-absent clips draw an anchor marker only — their hitbox is unknown).
	struct ap_dbg_box_t
	{
		math::vector3 center{};
		math::matrix3 rot{};
		math::vector3 half{};
		std::string enemy{};
		std::string id{};
		std::string label{};
		std::uint64_t born_ms{ 0 };
		std::uint64_t expire_ms{ 0 };
		std::uint64_t clip_start{ 0 };
		std::uint64_t enemy_addr{ 0 };
		float local_z_offset{ 0.f };
		int when_ms{ 0 };
		bool has_box{ false };
		bool calibrated{ false };
		bool known{ false };
	};
	std::mutex g_ap_dbg_mtx{};
	std::vector<ap_dbg_box_t> g_ap_dbg_boxes{};
	std::uint64_t g_ap_dbg_clear_gen{ 0 };

	void ap_debug_prune(std::uint64_t now)
	{
		std::lock_guard<std::mutex> lk(g_ap_dbg_mtx);
		g_ap_dbg_boxes.erase(
			std::remove_if(g_ap_dbg_boxes.begin(), g_ap_dbg_boxes.end(),
				[now](const ap_dbg_box_t& b) { return b.expire_ms <= now; }),
			g_ap_dbg_boxes.end());
		if (g_ap_dbg_boxes.size() > 48)
			g_ap_dbg_boxes.erase(g_ap_dbg_boxes.begin(),
				g_ap_dbg_boxes.end() - 48);
	}

	void ap_debug_emit(const deepwoken::entity_t& e, const active_anim_t& a,
		const deepwoken::anim_time_t* entry, bool calibrated, const char* label,
		std::uint64_t clip_start, std::uint64_t read_now)
	{
		if (!settings::deepwoken::ap_debug_hitbox)
			return;
		ap_dbg_box_t b{};
		b.enemy = e.name;
		b.id = a.id;
		b.label = label ? label : "";
		b.born_ms = read_now;
		b.clip_start = clip_start;
		b.calibrated = calibrated;
		b.expire_ms = read_now + 1800;
		b.enemy_addr = e.instance.address;
		if (entry)
		{
			b.known = true;
			const deepwoken::anim_action_entry_t act = deepwoken::timing_action_at(*entry, 0);
			b.when_ms = calibrated ? static_cast<int>(act.when_ms) : 0;
			const ap_hitbox_spec_t spec = ap_resolve_hitbox(*entry, act);
			if (spec.valid)
			{
				const math::vector3 shifted = e.rotation
					* math::vector3{ 0.f, 0.f, spec.local_z_offset };
				b.center = { e.position.x + shifted.x, e.position.y + shifted.y,
					e.position.z + shifted.z };
				b.rot = e.rotation;
				b.local_z_offset = spec.local_z_offset;
				b.half = { spec.size_x * 0.5f, spec.size_y * 0.5f, spec.size_z * 0.5f };
				b.has_box = true;
			}
		}
		if (!b.has_box)
		{
			// No hitbox on the row: mark the root position so the swing is
			// still visible on screen as a small diamond.
			b.center = e.position;
			b.half = { 0.35f, 0.35f, 0.35f };
			b.rot = math::matrix3::identity();
		}
		{
			std::lock_guard<std::mutex> lk(g_ap_dbg_mtx);
			g_ap_dbg_boxes.erase(
				std::remove_if(g_ap_dbg_boxes.begin(), g_ap_dbg_boxes.end(),
					[read_now](const ap_dbg_box_t& x) { return x.expire_ms <= read_now; }),
				g_ap_dbg_boxes.end());
			g_ap_dbg_boxes.push_back(std::move(b));
			if (g_ap_dbg_boxes.size() > 48)
				g_ap_dbg_boxes.erase(g_ap_dbg_boxes.begin());
		}
	}

	struct ap_task_t
	{
		std::uint64_t swing_id{ 0 };
		std::uint64_t due{ 0 };
		std::uint64_t hit_ms{ 0 };
		std::uint64_t enemy{ 0 };
		std::string enemy_name{};
		std::string anim_id{};
		deepwoken::anim_action type{ deepwoken::anim_action::unknown };
		std::uint64_t clip_start{ 0 };
		int when_ms{ 0 };
		std::uint64_t track{ 0 };
		std::uint64_t animator{ 0 };
		float speed{ 1.f };
		std::uint64_t scheduled_at{ 0 };
		// Hitbox gate fields (resolved at schedule time from the truth row).
		ap_hitbox_spec_t hitbox{};
		bool duih{ false };
		bool predict{ false }; // APC spredict: !duih && !dp
		float predict_s{ 0.f };
	};

	std::vector<ap_task_t> g_ap_tasks{};
	std::uint64_t g_ap_last_parry_ms{ 0 };
	std::uint64_t g_ap_last_dodge_ms{ 0 };
	std::uint64_t g_ap_last_vent_ms{ 0 };
	std::uint64_t g_ap_block_until{ 0 };
	int g_ap_fallback_dodges{ 0 }; // consecutive roll-cancel fallbacks since the last parry press

	struct ap_hold_t
	{
		int vk{ 0 };
		std::uint64_t release_at{ 0 };
	};
	std::vector<ap_hold_t> g_ap_holds{};

	// Roll cancel (DodgeOptions.rollCancel): after the roll starts, the script
	// fires a ClientFeint effect. Externally the feint is M2 (right mouse),
	// tapped after ap_roll_cancel_delay_ms. One pending cancel at a time;
	// a second roll before the first cancel completes replaces it.
	struct ap_roll_cancel_t
	{
		bool pending{ false };
		bool mouse_down{ false };
		std::uint64_t cancel_at{ 0 };
		std::uint64_t release_at{ 0 };
		std::uint64_t swing_id{ 0 };
		int delay_ms{ 0 };
	};
	ap_roll_cancel_t g_ap_roll_cancel{};

	bool ap_send_mouse_right(bool down)
	{
		INPUT in{};
		in.type = INPUT_MOUSE;
		in.mi.dwFlags = down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP;
		return SendInput(1, &in, sizeof(INPUT)) == 1;
	}

	void ap_schedule_roll_cancel(std::uint64_t swing_id, std::uint64_t now)
	{
		if (!settings::deepwoken::ap_roll_cancel)
			return;
		if (g_ap_roll_cancel.mouse_down)
			ap_send_mouse_right(false);
		const int delay = (std::clamp)(settings::deepwoken::ap_roll_cancel_delay_ms, 20, 400);
		g_ap_roll_cancel.pending = true;
		g_ap_roll_cancel.mouse_down = false;
		g_ap_roll_cancel.cancel_at = now + static_cast<std::uint64_t>(delay);
		g_ap_roll_cancel.release_at = 0;
		g_ap_roll_cancel.swing_id = swing_id;
		g_ap_roll_cancel.delay_ms = delay;
	}

	// Deepwoken parry cooldown, tracked per press. Each parry tap creates an
	// attempt with its own expected hit time. Only damage attributed to that
	// same swing (ap_health_tick -> ap_attempt_note_damage) marks the press
	// failed and locks parry for ap_parry_fail_lock_ms from the press. A clean
	// parry never locks parry: the next swing is parried as usual. The press
	// gap alone prevents a double tap on the same swing.
	// Unrelated swings landing nearby never poison this lock.
	void ap_attempt_note(std::uint64_t swing_id, std::uint64_t press_ms, std::uint64_t hit_ms,
		std::uint64_t release_ms, std::uint64_t enemy,
		const std::string& id, float speed, bool manual)
	{
		g_ap_last_parry_press_ms = press_ms;
		for (auto it = g_ap_attempts.begin(); it != g_ap_attempts.end();)
		{
			if (it->swing_id == swing_id)
				it = g_ap_attempts.erase(it);
			else
				++it;
		}
		ap_attempt_t a{};
		a.swing_id = swing_id;
		a.press_ms = press_ms;
		a.hit_ms = hit_ms > press_ms ? hit_ms : press_ms;
		a.enemy = enemy;
		a.id = id;
		a.speed = speed;
		a.manual = manual;
		a.release_ms = release_ms > press_ms ? release_ms : press_ms;
		g_ap_attempts.push_back(a);
		if (g_ap_attempts.size() > 16)
			g_ap_attempts.erase(g_ap_attempts.begin());
	}

	void ap_attempt_note_damage(std::uint64_t swing_id, std::uint64_t at_ms, bool allow_late)
	{
		for (ap_attempt_t& a : g_ap_attempts)
		{
			if (a.swing_id != swing_id || a.hit)
				continue;
			const std::uint64_t resolve = static_cast<std::uint64_t>(
				(std::clamp)(settings::deepwoken::ap_attempt_resolve_ms, 40, 600));
			const std::uint64_t tail = a.hit_ms + resolve;
			if (at_ms + 40 < a.press_ms || (!allow_late && at_ms > tail))
				continue;
			a.hit = true;
			// The game's whiff cooldown starts when the server processes the
			// parry press, not when the local key went down; anchoring it to
			// the observed damage time keeps the next parry from firing a few
			// ms before the game lets it (which cascaded into more failures).
			const std::uint64_t lock = static_cast<std::uint64_t>(
				(std::clamp)(settings::deepwoken::ap_parry_fail_lock_ms, 300, 3000));
			const std::uint64_t fail_ready = at_ms + lock;
			if (g_ap_parry_ready_at < fail_ready)
				g_ap_parry_ready_at = fail_ready;
			ap_logf("ATTEMPT swing#%llu result=failed press_ms=%llu hit_ms=%llu damage_ms=%llu parry_ready_in=%lldms",
				static_cast<unsigned long long>(a.swing_id),
				static_cast<unsigned long long>(a.press_ms),
				static_cast<unsigned long long>(a.hit_ms),
				static_cast<unsigned long long>(at_ms),
				static_cast<long long>(g_ap_parry_ready_at) - static_cast<long long>(at_ms));
			return;
		}
	}

	void ap_attempt_tick(std::uint64_t now)
	{
		const std::uint64_t resolve = static_cast<std::uint64_t>(
			(std::clamp)(settings::deepwoken::ap_attempt_resolve_ms, 40, 600));
		const int parry_vk = settings::deepwoken::parry_key > 0
			? settings::deepwoken::parry_key : 'F';
		for (auto it = g_ap_attempts.begin(); it != g_ap_attempts.end();)
		{
			// One-time input: the parry tap is a short press. The key-up is
			// sent a few ms after the SendInput timestamp (never at the hit
			// time). Holding F across the lead is what made the game
			// transition the parry stance into the held block stance; a
			// tap that is up before the next frame starts a parry only.
			// The hold timer in ap_tap_key_async is erased here on release.
			if (!it->manual && !it->released && it->release_ms && now >= it->release_ms)
			{
				it->released = true;
				for (auto hit = g_ap_holds.begin(); hit != g_ap_holds.end();)
				{
					if (hit->vk == parry_vk)
						hit = g_ap_holds.erase(hit);
					else
						++hit;
				}
				ap_send_key_state(parry_vk, false);
				const bool async_f = (GetAsyncKeyState(parry_vk) & 0x8000) != 0;
				ap_logf("KEYUP swing#%llu vk=%s at=%llums hit_ms=%llums since_press=%lldms since_hit=%lldms async=%d holds=%zu block_held=%d",
					static_cast<unsigned long long>(it->swing_id),
					ap_vk_label(parry_vk).c_str(),
					static_cast<unsigned long long>(now),
					static_cast<unsigned long long>(it->hit_ms),
					static_cast<long long>(now) - static_cast<long long>(it->press_ms),
					static_cast<long long>(now) - static_cast<long long>(it->hit_ms),
					async_f ? 1 : 0, g_ap_holds.size(), g_ap_block_held ? 1 : 0);
			}
			if (it->hit && now > it->press_ms + 5000)
			{
				it = g_ap_attempts.erase(it);
				continue;
			}
			if (!it->hit && now > it->hit_ms + resolve)
			{
				// Do not declare a clean parry while this swing's damage watch
				// is still alive: a windup/mis-scheduled hit can land later
				// than the predicted hit + resolve window and must still be
				// recorded as a failed attempt (and lock parry) instead of
				// being silently logged clean before the damage arrives.
				bool watch_alive = false;
				for (const ap_watch_t& w : g_ap_watches)
				{
					if (w.swing_id == it->swing_id && now <= w.expire_ms)
					{
						watch_alive = true;
						break;
					}
				}
				if (watch_alive)
				{
					++it;
					continue;
				}
				// Clean parry: parry stays ready for the next swing. Only a
				// failed parry (damage attributed) locks it.
				g_ap_parry_ready_at = 0;
				g_ap_fallback_dodges = 0;
				// A manual press that actually defended this swing is now a
				// valid human-timing sample; a learned row earns trust.
				ap_human_commit(it->swing_id);
				ap_learned_note_result(it->id, it->speed, true);
				ap_logf("ATTEMPT swing#%llu result=clean press_ms=%llu hit_ms=%llu parry_ready_in=%lldms",
					static_cast<unsigned long long>(it->swing_id),
					static_cast<unsigned long long>(it->press_ms),
					static_cast<unsigned long long>(it->hit_ms),
					0LL);
				it = g_ap_attempts.erase(it);
			}
			else
			{
				++it;
			}
		}
	}

	// Parried enemies replay a short (~0.857-speed) recoil animation right
	// around the clean parry hit. It is not an attack, but pressing the parry
	// key on it wastes the game's real parry cooldown and the next genuine
	// swing lands (looks like a double F press on one enemy swing). A clip
	// whose clip_start sits within +/-guard of the expected hit of a pending
	// clean attempt against the same enemy at recoil speed is dropped.
	bool ap_post_parry_reaction(std::uint64_t enemy, float speed, std::uint64_t clip_start)
	{
		const int guard = (std::clamp)(settings::deepwoken::ap_post_parry_guard_ms, 0, 400);
		if (guard <= 0 || enemy == 0 || !(speed >= 0.80f && speed <= 0.92f))
			return false;
		const std::int64_t guard_ms = static_cast<std::int64_t>(guard);
		for (const ap_attempt_t& a : g_ap_attempts)
		{
			if (a.hit || a.enemy != enemy || a.hit_ms == 0)
				continue;
			const std::int64_t gap = static_cast<std::int64_t>(clip_start)
				- static_cast<std::int64_t>(a.hit_ms);
			if (gap >= -guard_ms && gap <= guard_ms)
				return true;
		}
		return false;
	}

	bool ap_parry_on_cooldown(std::uint64_t now)
	{
		return g_ap_parry_ready_at != 0 && now < g_ap_parry_ready_at;
	}

	bool ap_dodge_ready(std::uint64_t now)
	{
		if (g_ap_last_dodge_ms == 0 || now < g_ap_last_dodge_ms)
			return true;
		const std::uint64_t cd = static_cast<std::uint64_t>(
			(std::clamp)(settings::deepwoken::ap_dodge_cooldown_ms, 0, 5000));
		return now - g_ap_last_dodge_ms >= cd;
	}

	bool ap_vent_ready(std::uint64_t now)
	{
		if (g_ap_last_vent_ms == 0 || now < g_ap_last_vent_ms)
			return true;
		const std::uint64_t cd = static_cast<std::uint64_t>(
			(std::clamp)(settings::deepwoken::ap_vent_cooldown_ms, 0, 60000));
		return now - g_ap_last_vent_ms >= cd;
	}

	// Local combat state read from the character (mirrors the reference
	// StateListener gates): Tempo >= 40 to vent, BreakMeter ratio <= 0.6 to
	// block. ValueBase numbers are either int32 (IntValue / constrained
	// value) or double (NumberValue) at Offsets::Misc::Value; both readings
	// are validated against plausible ranges before use. Anything unreadable
	// fails open so a layout change can never silently disable a fallback.
	struct ap_local_state_t
	{
		std::uint64_t character{ 0 };
		std::uint64_t refresh_ms{ 0 };
		std::uint64_t tempo_node{ 0 };
		std::uint64_t break_node{ 0 };
		std::uint64_t read_ms{ 0 };
		bool tempo_valid{ false };
		float tempo{ -1.f };
		bool break_valid{ false };
		float break_value{ 0.f };
		float break_max{ 0.f };
		float break_ratio{ 0.f };
		std::string break_layout{ "none" };
		std::string last_log{};
		std::uint64_t last_probe_node{ 0 };
	};
	ap_local_state_t g_ap_local_state{};

	double ap_read_value_number(std::uint64_t node, bool* valid)
	{
		*valid = false;
		if (!node)
			return 0.0;
		const double as_double = memory->read<double>(node + Offsets::Misc::Value);
		const int as_int = memory->read<int>(node + Offsets::Misc::Value);
		if (std::isfinite(as_double))
		{
			const double a = std::fabs(as_double);
			if (a == 0.0 || (a >= 1.0e-6 && a < 1.0e9))
			{
				*valid = true;
				return as_double;
			}
		}
		if (as_int >= -1000000 && as_int <= 1000000)
		{
			*valid = true;
			return static_cast<double>(as_int);
		}
		return 0.0;
	}

	void ap_read_local_state(std::uint64_t now)
	{
		ap_local_state_t& st = g_ap_local_state;
		const std::uint64_t ch = game::local_character.address;
		if (!ch)
		{
			st = ap_local_state_t{};
			return;
		}
		if (st.character != ch || now < st.refresh_ms || now - st.refresh_ms > 2000)
		{
			st.character = ch;
			st.refresh_ms = now;
			const rbx::instance_t tempo = game::local_character.find_first_child("Tempo");
			const rbx::instance_t brk = game::local_character.find_first_child("BreakMeter");
			st.tempo_node = tempo.address;
			st.break_node = brk.address;
			st.last_log.clear();
			std::string kids;
			for (const rbx::instance_t& c : game::local_character.get_children())
			{
				if (kids.size() > 600)
				{
					kids += "...";
					break;
				}
				kids += c.get_name();
				kids += "[";
				kids += c.get_class_name();
				kids += "];";
			}
			ap_logf("LOCALCHILDREN char=0x%llx count=%zu list=%s",
				static_cast<unsigned long long>(ch),
				game::local_character.get_children().size(),
				kids.empty() ? "(none)" : kids.c_str());
		}
		if (st.read_ms && now >= st.read_ms && now - st.read_ms < 50)
			return;
		st.read_ms = now;

		st.tempo_valid = false;
		st.tempo = -1.f;
		if (st.tempo_node)
		{
			bool ok = false;
			const double v = ap_read_value_number(st.tempo_node, &ok);
			if (ok && std::isfinite(v) && v >= -1.0 && v <= 100000.0)
			{
				st.tempo_valid = true;
				st.tempo = static_cast<float>(v);
			}
		}

		st.break_valid = false;
		st.break_value = 0.f;
		st.break_max = 0.f;
		st.break_ratio = 0.f;
		st.break_layout = st.break_node ? "unreadable" : "missing";
		if (st.break_node)
		{
			const std::uint64_t n = st.break_node;
			// IntConstrainedValue-style: Value int32, Min int32, Max int32.
			const int vi = memory->read<int>(n + Offsets::Misc::Value);
			const int mini = memory->read<int>(n + Offsets::Misc::Value + 4);
			const int maxi = memory->read<int>(n + Offsets::Misc::Value + 8);
			// NumberValue-style: Value double, Min double, Max double.
			const double vd = memory->read<double>(n + Offsets::Misc::Value);
			const double mind = memory->read<double>(n + Offsets::Misc::Value + 8);
			const double maxd = memory->read<double>(n + Offsets::Misc::Value + 16);

			const bool int_ok = maxi >= 1 && maxi <= 1000000 && vi >= 0
				&& vi <= maxi + maxi / 20 && mini >= 0 && mini <= maxi;
			const bool double_ok = std::isfinite(vd) && std::isfinite(mind) && std::isfinite(maxd)
				&& maxd >= 1.0 && maxd <= 1000000.0 && mind >= 0.0 && mind <= maxd
				&& vd >= 0.0 && vd <= maxd * 1.05;

			if (int_ok)
			{
				st.break_layout = "int";
				st.break_value = static_cast<float>(vi);
				st.break_max = static_cast<float>(maxi);
				st.break_ratio = (std::clamp)(static_cast<float>(vi) / static_cast<float>(maxi), 0.f, 1.f);
				st.break_valid = true;
			}
			else if (double_ok)
			{
				st.break_layout = "double";
				st.break_value = static_cast<float>(vd);
				st.break_max = static_cast<float>(maxd);
				st.break_ratio = (std::clamp)(static_cast<float>(vd / maxd), 0.f, 1.f);
				st.break_valid = true;
			}
			else
			{
				// Layout probe: one dump per node so the MaxValue slot can be
				// identified from a live run (the fallback gate stays open).
				if (st.last_probe_node != n)
				{
					st.last_probe_node = n;
					std::string kids;
					for (const rbx::instance_t& c : rbx::instance_t(n).get_children())
					{
						kids += c.get_name();
						kids += ";";
					}
					ap_logf("BREAKRAW node=0x%llx vi=%d maxi=%d vd=%.4f w90=%016llx wa0=%016llx wa8=%016llx wb0=%016llx wb8=%016llx children=%s",
						static_cast<unsigned long long>(n), vi, maxi, vd,
						static_cast<unsigned long long>(memory->read<std::uint64_t>(n + 0x90)),
						static_cast<unsigned long long>(memory->read<std::uint64_t>(n + 0xa0)),
						static_cast<unsigned long long>(memory->read<std::uint64_t>(n + 0xa8)),
						static_cast<unsigned long long>(memory->read<std::uint64_t>(n + 0xb0)),
						static_cast<unsigned long long>(memory->read<std::uint64_t>(n + 0xb8)),
						kids.empty() ? "(none)" : kids.c_str());
				}
			}
		}

		char buf[256];
		std::snprintf(buf, sizeof(buf),
			"LOCALSTATE tempo_valid=%d tempo=%.0f break_valid=%d layout=%s break=%.1f max=%.1f ratio=%.2f",
			st.tempo_valid ? 1 : 0, static_cast<double>(st.tempo),
			st.break_valid ? 1 : 0, st.break_layout.c_str(),
			static_cast<double>(st.break_value), static_cast<double>(st.break_max),
			static_cast<double>(st.break_ratio));
		if (st.last_log != buf)
		{
			st.last_log = buf;
			ap_logf("%s", buf);
		}
	}

	bool ap_state_vent_ok()
	{
		if (!settings::deepwoken::ap_use_state_checks)
			return true;
		const ap_local_state_t& st = g_ap_local_state;
		if (!st.tempo_valid)
			return true;
		const float min_tempo = static_cast<float>(
			(std::clamp)(settings::deepwoken::ap_vent_min_tempo, 0, 1000));
		return st.tempo >= min_tempo;
	}

	bool ap_state_block_ok()
	{
		if (!settings::deepwoken::ap_use_state_checks)
			return true;
		const ap_local_state_t& st = g_ap_local_state;
		if (!st.break_valid)
			return true;
		const float max_ratio = (std::clamp)(settings::deepwoken::ap_block_max_break_ratio, 0.f, 1.f);
		return st.break_ratio <= max_ratio;
	}

	std::uint64_t ap_next_due_ms()
	{
		std::uint64_t best = 0;
		for (const ap_task_t& t : g_ap_tasks)
			if (best == 0 || t.due < best)
				best = t.due;
		for (const ap_attempt_t& a : g_ap_attempts)
			if (!a.released && a.release_ms && (best == 0 || a.release_ms < best))
				best = a.release_ms;
		return best;
	}

	void ap_release_block_key()
	{
		if (g_ap_block_held)
		{
			g_ap_block_held = false;
			const int vk = settings::deepwoken::block_key > 0 ? settings::deepwoken::block_key : 'F';
			INPUT up{};
			up.type = INPUT_KEYBOARD;
			up.ki.wVk = static_cast<WORD>(vk);
			up.ki.wScan = static_cast<WORD>(MapVirtualKeyW(static_cast<UINT>(vk), MAPVK_VK_TO_VSC));
			up.ki.dwFlags = (up.ki.wScan ? KEYEVENTF_SCANCODE : 0) | KEYEVENTF_KEYUP;
			SendInput(1, &up, sizeof(INPUT));
		}
	}

	bool ap_send_key_state(int vk, bool down);
	void ap_send_scancode_key_state(int vk, bool down);
	bool ap_press_block_key()
	{
		bool sent = false;
		const int vk = settings::deepwoken::block_key > 0 ? settings::deepwoken::block_key : 'F';
		if (g_ap_block_held)
		{
			sent = true; // key is already down; extending the hold is the press
		}
		else
		{
			// Drop any pending tap hold on the same key so the game receives a
			// fresh key-down edge instead of an already-held key.
			for (auto it = g_ap_holds.begin(); it != g_ap_holds.end();)
			{
				if (it->vk == vk)
				{
					ap_send_key_state(vk, false);
					it = g_ap_holds.erase(it);
				}
				else
				{
					++it;
				}
			}
			g_ap_block_held = true;
			sent = ap_send_key_state(vk, true);
		}
		g_ap_block_until = now_ms() + static_cast<std::uint64_t>(
			(std::max)(50, settings::deepwoken::ap_block_hold_ms));
		return sent;
	}

	// Scan-code flavoured key event. Some input handlers only translate the
	// scan-code form, so a release is always sent in both flavours: the VK
	// event is what the game sees first, the scan-code event is the one that
	// survives when the VK pair is dropped.
	void ap_send_scancode_key_state(int vk, bool down)
	{
		const WORD scan = static_cast<WORD>(
			MapVirtualKeyW(static_cast<UINT>(vk), MAPVK_VK_TO_VSC));
		if (!scan)
			return;
		INPUT in{};
		in.type = INPUT_KEYBOARD;
		in.ki.wScan = scan;
		in.ki.dwFlags = static_cast<DWORD>(KEYEVENTF_SCANCODE
			| (down ? 0 : KEYEVENTF_KEYUP));
		SendInput(1, &in, sizeof(INPUT));
	}

	bool ap_send_key_state(int vk, bool down)
	{
		INPUT in{};
		in.type = INPUT_KEYBOARD;
		in.ki.wVk = static_cast<WORD>(vk);
		in.ki.wScan = static_cast<WORD>(MapVirtualKeyW(static_cast<UINT>(vk), MAPVK_VK_TO_VSC));
		in.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
		const bool ok = SendInput(1, &in, sizeof(INPUT)) == 1;
		bool async_down = (GetAsyncKeyState(vk) & 0x8000) != 0;
		if (!down)
		{
			// The game latched its block stance after a clean parry while
			// GetAsyncKeyState already read "up": a VK-only release is not
			// always translated by the game's input handler. Send the
			// scan-code release as well, then re-check.
			ap_send_scancode_key_state(vk, false);
			async_down = (GetAsyncKeyState(vk) & 0x8000) != 0;
		}
		if (!down && async_down)
		{
			SendInput(1, &in, sizeof(INPUT));
			ap_send_scancode_key_state(vk, false);
			async_down = (GetAsyncKeyState(vk) & 0x8000) != 0;
		}
		ap_logf("KEY %s vk=%s ok=%d async=%d block_held=%d holds=%zu",
			down ? "DOWN" : "UP", ap_vk_label(vk).c_str(), ok ? 1 : 0,
			async_down ? 1 : 0, g_ap_block_held ? 1 : 0, g_ap_holds.size());
		return ok;
	}

	// Non-blocking tap: key-down now, key-up from the worker tick. tap_vk
	// slept 14-30ms per send inside the dispatch loop, which delayed every
	// task due behind it. If the same key is still held by the block fallback
	// or a previous hold, release it first so the game sees a fresh key-down.
	bool ap_tap_key_async(int vk)
	{
		const int block_vk = settings::deepwoken::block_key > 0
			? settings::deepwoken::block_key : 'F';
		if (g_ap_block_held && vk == block_vk)
			ap_release_block_key();
		for (auto it = g_ap_holds.begin(); it != g_ap_holds.end();)
		{
			if (it->vk == vk)
			{
				ap_send_key_state(vk, false);
				it = g_ap_holds.erase(it);
			}
			else
			{
				++it;
			}
		}
		const bool sent = ap_send_key_state(vk, true);
		if (sent)
		{
			// Non-parry taps keep a normal press length; the parry tap override
			// below must not shorten unrelated keys.
			const int base = (std::max)(50, (std::clamp)(settings::deepwoken::ap_tap_hold_ms, 5, 400));
			const int parry_vk_cfg = settings::deepwoken::parry_key > 0
				? settings::deepwoken::parry_key : 'F';
			const int dodge_vk_cfg = settings::deepwoken::dodge_key_setting > 0
				? settings::deepwoken::dodge_key_setting : 'Q';
			const int roll_delay = (std::clamp)(settings::deepwoken::ap_roll_cancel_delay_ms, 20, 400);
			int hold_base = base;
			if (vk == parry_vk_cfg)
			{
				// One-time tap: the attempt timer releases the key `tap_hold`
				// ms after the actual press (ap_attempt_tick erases this hold
				// entry). Hold F for the whole 1.2s hit lead and the game
				// flips the parry stance into the held block stance.
				hold_base = (std::clamp)(settings::deepwoken::ap_tap_hold_ms, 1, 40);
			}
			else if (vk == dodge_vk_cfg)
			{
				// Reference SimulateInput holds Q ~0.1s; when roll cancel is on
				// the key must stay down past the M2 feint so the cancel lands
				// while the roll is still active.
				const int dodge_hold = (std::clamp)(settings::deepwoken::ap_dodge_hold_ms, 20, 400);
				hold_base = settings::deepwoken::ap_roll_cancel
					? (std::max)(dodge_hold, (std::min)(roll_delay + 50, 400))
					: dodge_hold;
			}
			else if (vk == 'G')
			{
				hold_base = (std::clamp)(settings::deepwoken::ap_vent_hold_ms, 20, 400);
			}
			const int jit = (std::clamp)(settings::deepwoken::ap_tap_jitter_ms, 0, 50);
			const int jitter = jit > 0 ? random_int(-jit, jit) : 0;
			const int hold = (std::max)(5, hold_base + jitter);
			g_ap_holds.push_back({ vk, now_ms() + static_cast<std::uint64_t>(hold) });
		}
		return sent;
	}

	void ap_holds_tick(std::uint64_t now)
	{
		for (auto it = g_ap_holds.begin(); it != g_ap_holds.end();)
		{
			if (now >= it->release_at)
			{
				ap_send_key_state(it->vk, false);
				it = g_ap_holds.erase(it);
			}
			else
			{
				++it;
			}
		}
		if (g_ap_roll_cancel.pending && now >= g_ap_roll_cancel.cancel_at)
		{
			const bool sent = ap_send_mouse_right(true);
			g_ap_roll_cancel.pending = false;
			g_ap_roll_cancel.mouse_down = sent;
			const int hold = (std::clamp)(settings::deepwoken::ap_roll_cancel_hold_ms, 10, 200);
			g_ap_roll_cancel.release_at = now + static_cast<std::uint64_t>(hold);
			ap_logf("EXEC swing#%llu action=RollCancel key=M2 sent=%d delay=%dms hold=%dms",
				static_cast<unsigned long long>(g_ap_roll_cancel.swing_id),
				sent ? 1 : 0, g_ap_roll_cancel.delay_ms, hold);
		}
		if (g_ap_roll_cancel.mouse_down && g_ap_roll_cancel.release_at
			&& now >= g_ap_roll_cancel.release_at)
		{
			ap_send_mouse_right(false);
			g_ap_roll_cancel.mouse_down = false;
			g_ap_roll_cancel.release_at = 0;
		}
	}

	void ap_holds_release_all()
	{
		for (const ap_hold_t& h : g_ap_holds)
			ap_send_key_state(h.vk, false);
		g_ap_holds.clear();
		if (g_ap_roll_cancel.pending || g_ap_roll_cancel.mouse_down)
		{
			ap_send_mouse_right(false);
			g_ap_roll_cancel.pending = false;
			g_ap_roll_cancel.mouse_down = false;
			g_ap_roll_cancel.release_at = 0;
		}
	}

	bool ap_execute_task(const ap_task_t& task, const deepwoken::snapshot_t& s)
	{
		const std::uint64_t now = now_ms();
		const deepwoken::entity_t* target = nullptr;
		for (const deepwoken::entity_t& e : s.mobs)
		{
			if (e.instance.address == task.enemy)
			{
				target = &e;
				break;
			}
		}
		if (!target || target->health <= 0.f || target->knocked)
		{
			++g_ap_sum_skip;
			ap_logf("SKIP swing#%llu action=%s enemy=%s reason=target_gone_or_dead",
				static_cast<unsigned long long>(task.swing_id), ap_action_name(task.type),
				task.enemy_name.c_str());
			return true;
		}
		if (!input_allowed())
		{
			++g_ap_sum_skip;
			ap_logf("SKIP swing#%llu action=%s enemy=%s reason=input_blocked menu=%d focused=%d",
				static_cast<unsigned long long>(task.swing_id), ap_action_name(task.type),
				task.enemy_name.c_str(), Menu::m_bMenuVisible ? 1 : 0, focused() ? 1 : 0);
			return true;
		}
		if (target->distance > settings::deepwoken::auto_parry_range)
		{
			++g_ap_sum_skip;
			ap_logf("SKIP swing#%llu action=%s enemy=%s reason=out_of_range d=%.1f",
				static_cast<unsigned long long>(task.swing_id), ap_action_name(task.type),
				task.enemy_name.c_str(), static_cast<double>(target->distance));
			return true;
		}

		// Track liveness: a canceled/interrupted swing leaves the Animator's
		// active-track list before its table `when` (the node is unlinked when
		// the track stops). Pressing for it wastes the parry and starts a 1.2s
		// whiff cooldown that blocks the next real attack. The list membership
		// is the authoritative "still playing" signal (IsPlaying@0xa40 is NOT
		// a boolean; it read 0x90 even for stopped tracks).
		if (task.track)
		{
			const bool looped = memory->read<bool>(
				task.track + Offsets::AnimationTrack::Looped);
			const float tpos = memory->read<float>(
				task.track + Offsets::AnimationTrack::TimePosition);
			const bool listed = task.animator
				? track_live_for_task(task.animator, task.track) : true;
			// Speed reads 0.000 mid-clip on live attack tracks; not a liveness
			// signal. List membership + looped + playhead only.
			if (!listed || looped || !std::isfinite(tpos) || tpos < -0.01f)
			{
				++g_ap_sum_skip;
				ap_logf("SKIP swing#%llu action=%s enemy=%s reason=track_inactive listed=%d looped=%d time=%.3f",
					static_cast<unsigned long long>(task.swing_id), ap_action_name(task.type),
					task.enemy_name.c_str(), listed ? 1 : 0, looped ? 1 : 0,
					static_cast<double>(tpos));
				return true;
			}
		}

		// --- spatial hitbox gate (APC AnimatorDefender.valid / Defender.hitbox) ---
		// Runs at the scheduled action time with freshly read enemy/local root
		// transforms. Mirrors APC's hitbox check:
		//   1. hitbox at the attacker's CURRENT CFrame vs local character
		//   2. if that misses and prediction is allowed: hitbox at attacker CFrame
		//      extrapolated by pfht + one-way latency vs local character
		// duih timings keep waiting until the hitbox actually overlaps (bounded).
		if (task.type != deepwoken::anim_action::end_block && !task.hitbox.ignore)
		{
			math::vector3 enemy_pos = target->position;
			math::vector3 enemy_vel = target->velocity;
			bool enemy_vel_ok = target->velocity_valid;
			math::matrix3 enemy_rot = target->rotation;
			bool enemy_rot_ok = target->rotation_valid;
			const rbx::instance_t thrp = target->instance.find_first_child("HumanoidRootPart");
			primitive_data_t tprim{};
			if (thrp.address && read_primitive(thrp, tprim))
			{
				enemy_pos = tprim.position;
				const math::matrix3 r = memory->read<math::matrix3>(
					tprim.primitive + Offsets::Primitive::Rotation);
				bool fin = true;
				for (int ri = 0; ri < 3; ++ri)
					for (int ci = 0; ci < 3; ++ci)
						if (!std::isfinite(r.m[ri][ci]))
							fin = false;
				if (fin)
				{
					enemy_rot = r;
					enemy_rot_ok = true;
				}
				const math::vector3 ev = memory->read<math::vector3>(
					tprim.primitive + Offsets::Primitive::AssemblyLinearVelocity);
				if (std::isfinite(ev.x) && std::isfinite(ev.y) && std::isfinite(ev.z)
					&& std::fabs(ev.x) < 2000.f && std::fabs(ev.y) < 2000.f
					&& std::fabs(ev.z) < 2000.f)
				{
					enemy_vel = ev;
					enemy_vel_ok = true;
				}
			}
			deepwoken::snapshot_t live = s;
			if (game::local_character.address)
			{
				const rbx::instance_t lhrp = game::local_character.find_first_child("HumanoidRootPart");
				primitive_data_t lprim{};
				if (lhrp.address && read_primitive(lhrp, lprim))
				{
					live.local_position = lprim.position;
					live.local_bounds = stable_character_box(game::local_character, lprim.position, lprim.size);
					const math::vector3 vel = memory->read<math::vector3>(
						lprim.primitive + Offsets::Primitive::AssemblyLinearVelocity);
					if (std::isfinite(vel.x) && std::isfinite(vel.y) && std::isfinite(vel.z)
						&& std::fabs(vel.x) < 2000.f && std::fabs(vel.y) < 2000.f && std::fabs(vel.z) < 2000.f)
					{
						live.local_velocity = vel;
						live.local_velocity_valid = true;
					}
				}
			}
			if (!task.hitbox.valid || !enemy_rot_ok)
			{
				ap_logf("HITBOX swing#%llu action=%s valid=%d rot=%d cur=1 pred=0 overlap=1 (no spatial data; pressing) d=%.2f",
					static_cast<unsigned long long>(task.swing_id), ap_action_name(task.type),
					task.hitbox.valid ? 1 : 0, enemy_rot_ok ? 1 : 0,
					static_cast<double>(enemy_pos.distance(live.local_position)));
			}
			else
			{
				const float margin = task.duih ? 0.25f : 0.35f;
				float cur_dist = 0.f, cur_margin = 0.f;
				const bool cur = ap_hitbox_overlaps_local(live, enemy_pos, enemy_rot,
					task.hitbox, margin, &cur_dist, &cur_margin);
				bool pred = false;
				float pred_margin = 0.f;
				math::vector3 enemy_pred = enemy_pos;
				if (!cur && task.predict && enemy_vel_ok && task.predict_s > 0.f)
				{
					enemy_pred.x += enemy_vel.x * task.predict_s;
					enemy_pred.y += enemy_vel.y * task.predict_s;
					enemy_pred.z += enemy_vel.z * task.predict_s;
					float pred_dist = 0.f;
					pred = ap_hitbox_overlaps_local(live, enemy_pred, enemy_rot,
						task.hitbox, margin, &pred_dist, &pred_margin);
				}
				const bool overlap = cur || pred;
				static std::uint64_t last_duih_log = 0;
				const bool log_hitbox = !task.duih || overlap || now - last_duih_log >= 200;
				if (task.duih)
					last_duih_log = now;
				if (log_hitbox)
				ap_logf("HITBOX swing#%llu action=%s cur=%d pred=%d overlap=%d margin=%.2f pred_margin=%.2f box=%.0fx%.0fx%.0f zoff=%.1f predict=%d pred_ms=%.0f enemy=(%.1f,%.1f,%.1f) enemy_pred=(%.1f,%.1f,%.1f) evel=(%.1f,%.1f,%.1f) local=(%.1f,%.1f,%.1f) lvel=(%.1f,%.1f,%.1f) duih=%d d=%.2f",
					static_cast<unsigned long long>(task.swing_id), ap_action_name(task.type),
					cur ? 1 : 0, pred ? 1 : 0, overlap ? 1 : 0,
					static_cast<double>(cur_margin), static_cast<double>(pred_margin),
					static_cast<double>(task.hitbox.size_x), static_cast<double>(task.hitbox.size_y),
					static_cast<double>(task.hitbox.size_z), static_cast<double>(task.hitbox.local_z_offset),
					task.predict ? 1 : 0, static_cast<double>(task.predict_s * 1000.f),
					static_cast<double>(enemy_pos.x), static_cast<double>(enemy_pos.y), static_cast<double>(enemy_pos.z),
					static_cast<double>(enemy_pred.x), static_cast<double>(enemy_pred.y), static_cast<double>(enemy_pred.z),
					static_cast<double>(enemy_vel.x), static_cast<double>(enemy_vel.y), static_cast<double>(enemy_vel.z),
					static_cast<double>(live.local_position.x), static_cast<double>(live.local_position.y), static_cast<double>(live.local_position.z),
					static_cast<double>(live.local_velocity.x), static_cast<double>(live.local_velocity.y), static_cast<double>(live.local_velocity.z),
					task.duih ? 1 : 0, static_cast<double>(cur_dist));
				if (!overlap)
				{
					if (task.duih)
					{
						const std::uint64_t wait_limit = task.due + 2200;
						if (now < wait_limit)
							return false; // keep waiting for the hitbox to reach us
						++g_ap_sum_skip;
						ap_logf("SKIP swing#%llu action=%s enemy=%s reason=duih_timeout waited=%llums",
							static_cast<unsigned long long>(task.swing_id), ap_action_name(task.type),
							task.enemy_name.c_str(),
							static_cast<unsigned long long>(now > task.due ? now - task.due : 0));
						return true;
					}
					++g_ap_sum_skip;
					ap_logf("SKIP swing#%llu action=%s enemy=%s reason=not_in_hitbox margin=%.2f late=%llums",
						static_cast<unsigned long long>(task.swing_id), ap_action_name(task.type),
						task.enemy_name.c_str(), static_cast<double>(cur_margin),
						static_cast<unsigned long long>(now > task.due ? now - task.due : 0));
					return true;
				}
			}
		}

		++g_ap_sum_exec;
		const int parry_vk = settings::deepwoken::parry_key > 0 ? settings::deepwoken::parry_key : 'F';
		const int dodge_vk = settings::deepwoken::dodge_key_setting > 0 ? settings::deepwoken::dodge_key_setting : 'Q';
		const int block_vk = settings::deepwoken::block_key > 0 ? settings::deepwoken::block_key : 'F';
		const unsigned long long late_ms = static_cast<unsigned long long>(
			now > task.due ? now - task.due : 0);
		const double hp_now = static_cast<double>(ap_read_local_health());

		switch (task.type)
		{
		case deepwoken::anim_action::parry:
		{
			// Fallback chain mirrors AnimatorDefender.parry (no per-row pbfb /
			// ndfb flags in the current truth rows, so the generic chain applies):
			//   Parry -> Dodge -> Vent -> Block -> give up.
			// Each candidate is gated by its own toggle AND its own cooldown so
			// the chain never re-picks a fallback that cannot fire yet.
			const bool press_gap = g_ap_last_parry_press_ms != 0
				&& now >= g_ap_last_parry_press_ms
				&& now - g_ap_last_parry_press_ms < static_cast<std::uint64_t>(
					(std::clamp)(settings::deepwoken::ap_press_gap_ms, 0, 500));
			const bool parry_cd = ap_parry_on_cooldown(now) || press_gap;
			if (!parry_cd)
			{
				const bool sent = ap_tap_key_async(parry_vk);
				// The press timestamp is taken after SendInput returns: a slow
				// SendInput (input queue stall) used to leave the attempt
				// holding the pre-send time, so the release fired too early
				// and telemetry reported a lead the game never saw.
				const std::uint64_t press_now = now_ms();
				// True tap: the key-up goes out ~10ms after the key-down, so
				// both reach the game before it can treat F as held and slide
				// the character into block. The stance-release path is no
				// longer used: it fired ~65ms after press (too late).
				const int tap_hold = (std::clamp)(settings::deepwoken::ap_tap_hold_ms, 1, 40);
				if (sent)
				{
					g_ap_last_parry_ms = press_now;
					g_ap_fallback_dodges = 0;
					ap_attempt_note(task.swing_id, press_now, task.hit_ms,
						press_now + static_cast<std::uint64_t>(tap_hold), task.enemy,
						task.anim_id, task.speed);
					++g_ap_sum_inputs;
					ap_watch_mark_pressed(task.swing_id, press_now);
					ap_local_watch_arm(press_now, task.swing_id);
				}
				ap_logf("EXEC swing#%llu action=Parry key=%s sent=%d late=%llums send_ms=%llums due=%llums now=%llums hold=%dms enemy=%s id=%s hp=%.1f",
					static_cast<unsigned long long>(task.swing_id),
					ap_vk_label(parry_vk).c_str(), sent ? 1 : 0, late_ms,
					static_cast<unsigned long long>(press_now - now),
					static_cast<unsigned long long>(task.due),
					static_cast<unsigned long long>(now),
					tap_hold,
					task.enemy_name.c_str(), task.anim_id.c_str(), hp_now);
				if (sent)
					break;
				// SendInput failed: fall through to the fallback chain instead
				// of dropping the swing with no defence at all.
			}

			// Fallback priority: parry is always primary; only when parry is
			// unavailable does the chain run. Roll-cancel dodge stays the
			// preferred fallback for every swing it is ready on (roll again
			// rather than block), then block, then vent last.
			//   Parry -> Dodge(roll cancel) -> Dodge again when ready
			//         -> Block (BreakMeter <= 0.6) -> Vent (Tempo >= 40).
			const bool dodge_ready = ap_dodge_ready(now);
			const bool vent_ready = ap_vent_ready(now);
			const bool vent_state = ap_state_vent_ok();
			const bool block_state = ap_state_block_ok();
			const int max_dodge_fallbacks = (std::clamp)(
				settings::deepwoken::ap_fallback_dodge_attempts, 1, 5);
			const bool dodge_ok = settings::deepwoken::ap_fallback_dodge && dodge_ready
				&& g_ap_fallback_dodges < max_dodge_fallbacks;
			const bool vent_ok = settings::deepwoken::ap_fallback_vent && vent_ready && vent_state;
			const bool block_ok = settings::deepwoken::ap_fallback_block && block_state;
			const char* why = dodge_ok ? "parry_cooldown"
				: (block_ok ? (dodge_ready ? "parry_cooldown_dodge_retries_spent" : "parry_cooldown_dodge_cd")
					: (vent_ok ? "parry_cooldown_dodge_block_unavailable" : "parry_cooldown_no_fallback"));
			char gates[200]{};
			std::snprintf(gates, sizeof(gates), "dodge=%s(%d/%d) vent=%s block=%s tempo=%.0f break=%.2f",
				!settings::deepwoken::ap_fallback_dodge ? "off" : (dodge_ready ? "ok" : "cd"),
				g_ap_fallback_dodges, max_dodge_fallbacks,
				!settings::deepwoken::ap_fallback_vent ? "off" : (!vent_ready ? "cd" : (vent_state ? "ok" : "tempo")),
				!settings::deepwoken::ap_fallback_block ? "off" : (block_state ? "ok" : "break"),
				static_cast<double>(g_ap_local_state.tempo),
				static_cast<double>(g_ap_local_state.break_ratio));

			if (dodge_ok)
			{
				const bool sent = ap_tap_key_async(dodge_vk);
				if (sent)
				{
					g_ap_last_dodge_ms = now;
					++g_ap_fallback_dodges;
					++g_ap_sum_inputs;
					ap_watch_mark_pressed(task.swing_id, now);
					ap_local_watch_arm(now, task.swing_id);
					if (settings::deepwoken::ap_roll_cancel)
						ap_schedule_roll_cancel(task.swing_id, now);
				}
				ap_logf("EXEC swing#%llu action=Parry->Dodge key=%s sent=%d rollcancel=%d late=%llums due=%llums now=%llums enemy=%s id=%s reason=%s gates=%s",
					static_cast<unsigned long long>(task.swing_id),
					ap_vk_label(dodge_vk).c_str(), sent ? 1 : 0,
					settings::deepwoken::ap_roll_cancel ? 1 : 0, late_ms,
					static_cast<unsigned long long>(task.due),
					static_cast<unsigned long long>(now),
					task.enemy_name.c_str(), task.anim_id.c_str(), why, gates);
			}
			else if (block_ok)
			{
				const bool sent = ap_press_block_key();
				++g_ap_sum_inputs;
				if (sent)
				{
					ap_watch_mark_pressed(task.swing_id, now);
					ap_local_watch_arm(now, task.swing_id);
				}
				ap_logf("EXEC swing#%llu action=Parry->Block key=%s sent=%d hold=%dms late=%llums due=%llums now=%llums enemy=%s id=%s reason=%s gates=%s",
					static_cast<unsigned long long>(task.swing_id),
					ap_vk_label(block_vk).c_str(), sent ? 1 : 0,
					settings::deepwoken::ap_block_hold_ms, late_ms,
					static_cast<unsigned long long>(task.due),
					static_cast<unsigned long long>(now),
					task.enemy_name.c_str(), task.anim_id.c_str(), why, gates);
			}
			else if (vent_ok)
			{
				const bool sent = ap_tap_key_async('G');
				if (sent)
				{
					g_ap_last_vent_ms = now;
					++g_ap_sum_inputs;
					ap_watch_mark_pressed(task.swing_id, now);
					ap_local_watch_arm(now, task.swing_id);
				}
				ap_logf("EXEC swing#%llu action=Parry->Vent key=G sent=%d late=%llums due=%llums now=%llums enemy=%s id=%s reason=%s gates=%s",
					static_cast<unsigned long long>(task.swing_id),
					sent ? 1 : 0, late_ms,
					static_cast<unsigned long long>(task.due),
					static_cast<unsigned long long>(now),
					task.enemy_name.c_str(), task.anim_id.c_str(), why, gates);
			}
			else
			{
				ap_logf("EXEC swing#%llu action=Parry sent=0 reason=parry_cooldown no_fallback enemy=%s id=%s late=%llums gates=%s",
					static_cast<unsigned long long>(task.swing_id),
					task.enemy_name.c_str(), task.anim_id.c_str(), late_ms, gates);
			}
			break;
		}

		case deepwoken::anim_action::dodge:
		case deepwoken::anim_action::forced_full_dodge:
		{
			// Unblockable/grab clip: dodge is the primary. If the roll is not
			// ready (or SendInput fails), follow the reference queued handler:
			// Vent (Tempo >= 40) if enabled, else Block (BreakMeter <= 0.6)
			// if enabled, else log the skip.
			const bool dodge_ready = ap_dodge_ready(now);
			const bool vent_ready = ap_vent_ready(now);
			const bool vent_state = ap_state_vent_ok();
			const bool block_state = ap_state_block_ok();
			const bool vent_ok = settings::deepwoken::ap_fallback_vent && vent_ready && vent_state;
			const bool block_ok = settings::deepwoken::ap_fallback_block && block_state;
			char gates[160]{};
			std::snprintf(gates, sizeof(gates), "dodge=%s vent=%s block=%s tempo=%.0f break=%.2f",
				dodge_ready ? "ok" : "cd",
				!settings::deepwoken::ap_fallback_vent ? "off" : (!vent_ready ? "cd" : (vent_state ? "ok" : "tempo")),
				!settings::deepwoken::ap_fallback_block ? "off" : (block_state ? "ok" : "break"),
				static_cast<double>(g_ap_local_state.tempo),
				static_cast<double>(g_ap_local_state.break_ratio));

			if (dodge_ready)
			{
				const bool sent = ap_tap_key_async(dodge_vk);
				const bool roll_cancel = task.type == deepwoken::anim_action::dodge
					&& settings::deepwoken::ap_roll_cancel;
				if (sent)
				{
					g_ap_last_dodge_ms = now;
					++g_ap_sum_inputs;
					ap_watch_mark_pressed(task.swing_id, now);
					ap_local_watch_arm(now, task.swing_id);
					if (roll_cancel)
						ap_schedule_roll_cancel(task.swing_id, now);
				}
				ap_logf("EXEC swing#%llu action=%s key=%s sent=%d rollcancel=%d late=%llums due=%llums now=%llums enemy=%s id=%s gates=%s",
					static_cast<unsigned long long>(task.swing_id), ap_action_name(task.type),
					ap_vk_label(dodge_vk).c_str(), sent ? 1 : 0,
					roll_cancel ? 1 : 0, late_ms,
					static_cast<unsigned long long>(task.due),
					static_cast<unsigned long long>(now),
					task.enemy_name.c_str(), task.anim_id.c_str(), gates);
				if (sent)
					break;
				// SendInput failed: fall through to Vent/Block.
			}
			// Reached when the roll is on cooldown or SendInput failed.
			// Fallback order: Block (BreakMeter <= 0.6) -> Vent (Tempo >= 40).
			if (block_ok)
			{
				const bool sent = ap_press_block_key();
				++g_ap_sum_inputs;
				if (sent)
				{
					ap_watch_mark_pressed(task.swing_id, now);
					ap_local_watch_arm(now, task.swing_id);
				}
				ap_logf("EXEC swing#%llu action=%s->Block key=%s sent=%d hold=%dms late=%llums due=%llums now=%llums enemy=%s id=%s reason=dodge_cooldown gates=%s",
					static_cast<unsigned long long>(task.swing_id), ap_action_name(task.type),
					ap_vk_label(block_vk).c_str(), sent ? 1 : 0,
					settings::deepwoken::ap_block_hold_ms, late_ms,
					static_cast<unsigned long long>(task.due),
					static_cast<unsigned long long>(now),
					task.enemy_name.c_str(), task.anim_id.c_str(), gates);
			}
			else if (vent_ok)
			{
				const bool sent = ap_tap_key_async('G');
				if (sent)
				{
					g_ap_last_vent_ms = now;
					++g_ap_sum_inputs;
					ap_watch_mark_pressed(task.swing_id, now);
					ap_local_watch_arm(now, task.swing_id);
				}
				ap_logf("EXEC swing#%llu action=%s->Vent key=G sent=%d late=%llums due=%llums now=%llums enemy=%s id=%s reason=dodge_cooldown gates=%s",
					static_cast<unsigned long long>(task.swing_id), ap_action_name(task.type),
					sent ? 1 : 0, late_ms,
					static_cast<unsigned long long>(task.due),
					static_cast<unsigned long long>(now),
					task.enemy_name.c_str(), task.anim_id.c_str(), gates);
			}
			else
			{
				ap_logf("EXEC swing#%llu action=%s sent=0 reason=dodge_cooldown no_fallback enemy=%s id=%s late=%llums gates=%s",
					static_cast<unsigned long long>(task.swing_id), ap_action_name(task.type),
					task.enemy_name.c_str(), task.anim_id.c_str(), late_ms, gates);
			}
			break;
		}

		case deepwoken::anim_action::start_block:
		{
			const bool sent = ap_press_block_key();
			++g_ap_sum_inputs;
			if (sent)
				{
					ap_watch_mark_pressed(task.swing_id, now);
					ap_local_watch_arm(now, task.swing_id);
				}
			ap_logf("EXEC swing#%llu action=Start Block key=%s sent=%d hold=%dms late=%llums due=%llums now=%llums enemy=%s id=%s",
				static_cast<unsigned long long>(task.swing_id),
				ap_vk_label(block_vk).c_str(), sent ? 1 : 0,
				settings::deepwoken::ap_block_hold_ms, late_ms,
				static_cast<unsigned long long>(task.due),
				static_cast<unsigned long long>(now),
				task.enemy_name.c_str(), task.anim_id.c_str());
			break;
		}

		case deepwoken::anim_action::end_block:
			ap_release_block_key();
			ap_logf("EXEC swing#%llu action=End Block key=%s sent=1 late=%llums due=%llums now=%llums enemy=%s id=%s",
				static_cast<unsigned long long>(task.swing_id),
				ap_vk_label(block_vk).c_str(), late_ms,
				static_cast<unsigned long long>(task.due),
				static_cast<unsigned long long>(now),
				task.enemy_name.c_str(), task.anim_id.c_str());
			break;

		case deepwoken::anim_action::jump:
		{
			const bool sent = ap_tap_key_async(VK_SPACE);
			++g_ap_sum_inputs;
			if (sent)
				{
					ap_watch_mark_pressed(task.swing_id, now);
					ap_local_watch_arm(now, task.swing_id);
				}
			ap_logf("EXEC swing#%llu action=Jump key=SPACE sent=%d late=%llums due=%llums now=%llums enemy=%s id=%s",
				static_cast<unsigned long long>(task.swing_id), sent ? 1 : 0, late_ms,
				static_cast<unsigned long long>(task.due),
				static_cast<unsigned long long>(now),
				task.enemy_name.c_str(), task.anim_id.c_str());
			break;
		}

		case deepwoken::anim_action::vent:
		{
			if (!ap_vent_ready(now))
			{
				ap_logf("EXEC swing#%llu action=Vent sent=0 reason=vent_cooldown enemy=%s id=%s late=%llums",
					static_cast<unsigned long long>(task.swing_id),
					task.enemy_name.c_str(), task.anim_id.c_str(), late_ms);
				break;
			}
			if (!ap_state_vent_ok())
			{
				ap_logf("EXEC swing#%llu action=Vent sent=0 reason=tempo_low tempo=%.0f min=%d enemy=%s id=%s late=%llums",
					static_cast<unsigned long long>(task.swing_id),
					static_cast<double>(g_ap_local_state.tempo),
					settings::deepwoken::ap_vent_min_tempo,
					task.enemy_name.c_str(), task.anim_id.c_str(), late_ms);
				break;
			}
			const bool sent = ap_tap_key_async('G');
			if (sent)
			{
				g_ap_last_vent_ms = now;
				++g_ap_sum_inputs;
				ap_watch_mark_pressed(task.swing_id, now);
				ap_local_watch_arm(now, task.swing_id);
			}
			ap_logf("EXEC swing#%llu action=Vent key=G sent=%d late=%llums due=%llums now=%llums enemy=%s id=%s",
				static_cast<unsigned long long>(task.swing_id), sent ? 1 : 0, late_ms,
				static_cast<unsigned long long>(task.due),
				static_cast<unsigned long long>(now),
				task.enemy_name.c_str(), task.anim_id.c_str());
			break;
		}

		default:
			ap_logf("EXEC swing#%llu action=%s sent=0 unsupported enemy=%s id=%s",
				static_cast<unsigned long long>(task.swing_id),
				ap_action_name(task.type), task.enemy_name.c_str(), task.anim_id.c_str());
			break;
		}
		return true;
	}

	void ap_dispatch_tasks(const deepwoken::snapshot_t& s)
	{
		const std::uint64_t now = now_ms();
		if (!settings::deepwoken::auto_parry)
		{
			// Turning Auto Parry off must also cancel queued presses/block.
			if (!g_ap_tasks.empty())
				g_ap_tasks.clear();
			if (g_ap_block_held)
				ap_release_block_key();
			ap_holds_release_all();
			g_ap_watches.clear();
			g_ap_attempts.clear();
			g_ap_parry_ready_at = 0;
			g_ap_last_parry_press_ms = 0;
			g_ap_fallback_dodges = 0;
			g_ap_local_state = ap_local_state_t{};
			g_ap_last_health = -1.f;
			g_ap_local_watch.active = false;
			g_ap_human_key_down = false;
			g_ap_human_mode_active = false;
			g_ap_human_pending.clear();
			return;
		}

		// Outcome/health telemetry runs on the fast worker loop even while
		// the observer is paused by the menu/focus gate.
		ap_health_tick(now);
		ap_attempt_tick(now);
		ap_local_watch_tick(now);
		ap_read_local_state(now);

		if (settings::deepwoken::ap_human_timing && !g_ap_tasks.empty())
			g_ap_tasks.clear();

		if (g_ap_block_held && now >= g_ap_block_until)
			ap_release_block_key();
		ap_holds_tick(now);

		for (auto it = g_ap_tasks.begin(); it != g_ap_tasks.end();)
		{
			// The swing already delivered its damage (watch consumed). Any
			// queued press for it is stale and must not fire after the hit.
			if (!g_ap_damaged_swings.empty())
			{
				bool damaged = false;
				for (const std::uint64_t dsw : g_ap_damaged_swings)
				{
					if (dsw == it->swing_id)
					{
						damaged = true;
						break;
					}
				}
				if (damaged)
				{
					++g_ap_sum_skip;
					ap_logf("SKIP swing#%llu action=%s enemy=%s reason=damage_already_landed",
						static_cast<unsigned long long>(it->swing_id),
						ap_action_name(it->type), it->enemy_name.c_str());
					it = g_ap_tasks.erase(it);
					continue;
				}
			}
			// A swing canceled by our own hit (Deepwoken cancels the enemy's
			// attack: the animation stops and the track leaves the Animator)
			// must never reach a press. Check liveness on every tick before
			// due, not only at dispatch time, so a canceled swing is dropped
			// the moment its track dies.
			if (it->track && it->animator)
			{
				const bool looped = memory->read<bool>(
					it->track + Offsets::AnimationTrack::Looped);
				const float tpos = memory->read<float>(
					it->track + Offsets::AnimationTrack::TimePosition);
				const bool listed = track_live_for_task(it->animator, it->track);
				// Speed is NOT a liveness signal: live attack tracks read 0.000
				// mid-clip (seen on every swing at tpos 0.159). Only list
				// membership, looped, and a valid playhead decide.
				if (!listed || looped || !std::isfinite(tpos) || tpos < -0.01f)
				{
					++g_ap_sum_skip;
					ap_logf("SKIP swing#%llu action=%s enemy=%s reason=swing_canceled listed=%d looped=%d tpos=%.3f late=%llums",
						static_cast<unsigned long long>(it->swing_id),
						ap_action_name(it->type), it->enemy_name.c_str(),
						listed ? 1 : 0, looped ? 1 : 0, static_cast<double>(tpos),
						static_cast<unsigned long long>(now > it->due ? now - it->due : 0));
					it = g_ap_tasks.erase(it);
					continue;
				}
			}
			if (now >= it->due)
			{
				// Precision gate: a press that missed its window is not
				// replayed late. Stale tasks are dropped instead of mashing
				// the key after the swing already resolved.
				const std::uint64_t max_late = static_cast<std::uint64_t>(
					(std::clamp)(settings::deepwoken::ap_max_late_ms, 5, 300));
				if (!it->duih && now > it->due + max_late)
				{
					++g_ap_sum_skip;
					ap_logf("SKIP swing#%llu action=%s enemy=%s reason=stale_late late=%llums max=%llums",
						static_cast<unsigned long long>(it->swing_id),
						ap_action_name(it->type), it->enemy_name.c_str(),
						static_cast<unsigned long long>(now - it->due),
						static_cast<unsigned long long>(max_late));
					it = g_ap_tasks.erase(it);
					continue;
				}
				if (!input_allowed())
				{
					++g_ap_sum_skip;
					ap_logf("SKIP swing#%llu action=%s enemy=%s reason=input_blocked_at_due menu=%d focused=%d late=%llums",
						static_cast<unsigned long long>(it->swing_id),
						ap_action_name(it->type), it->enemy_name.c_str(),
						Menu::m_bMenuVisible ? 1 : 0, focused() ? 1 : 0,
						static_cast<unsigned long long>(now > it->due ? now - it->due : 0));
				}
				else
				{
					const bool consumed = ap_execute_task(*it, s);
					if (!consumed)
					{
						++it; // duih: hitbox not reached yet, keep waiting
						continue;
					}
				}
				it = g_ap_tasks.erase(it);
			}
			else
			{
				++it;
			}
		}
		g_ap_damaged_swings.clear();
		if (g_ap_tasks.size() > 32)
			g_ap_tasks.clear();
	}

	void autoparry_observer_tick()
	{
		if (!settings::deepwoken::auto_parry)
			return;

		const std::uint64_t now = now_ms();
		static bool learned_loaded = false;
		if (!learned_loaded)
		{
			learned_loaded = true;
			ap_learned_load();
			ap_obs_load();
			ap_human_load();
		}
		const int poll_ms = (std::clamp)(settings::deepwoken::auto_parry_poll_ms, 1, 20);
		if (now < g_ap_next_poll)
			return;
		g_ap_next_poll = now + static_cast<std::uint64_t>(poll_ms);

		if (!deepwoken::active())
			return;

		if (!input_allowed())
		{
			ap_log_throttled("ap-gate-input", 2000,
				"GATE input_blocked menu=%d focused=%d (observer paused: close menu and focus Roblox to detect/schedule)",
				Menu::m_bMenuVisible ? 1 : 0, focused() ? 1 : 0);
			return;
		}

		const deepwoken::snapshot_t s = deepwoken::snapshot();
		if (!s.local_valid)
			return;
		++g_ap_sum_polls;

		const int max_targets = (std::clamp)(settings::deepwoken::auto_parry_max_targets, 1, 8);
		const float global_range = settings::deepwoken::auto_parry_range;
		const float facing_dot = settings::deepwoken::auto_parry_facing_dot;
		const int parry_vk = settings::deepwoken::parry_key > 0 ? settings::deepwoken::parry_key : 'F';
		const int dodge_vk = settings::deepwoken::dodge_key_setting > 0 ? settings::deepwoken::dodge_key_setting : 'Q';

		std::unordered_set<std::uint64_t> seen_enemies;
		int examined = 0;
		int tracks_now = 0;
		int dbg_humanoid = 0, dbg_dead = 0, dbg_knocked = 0, dbg_far = 0;

		for (const deepwoken::entity_t& e : s.mobs)
		{
			if (examined >= max_targets)
				break;
			if (!e.has_humanoid) { ++dbg_humanoid; continue; }
			if (e.health <= 0.f) { ++dbg_dead; continue; }
			if (e.knocked) { ++dbg_knocked; continue; }
			if (e.distance <= 0.1f || e.distance > global_range) { ++dbg_far; continue; }
			const bool facing_ok = facing_target(s.local_position, e.position, facing_dot);
			if (!facing_ok)
			{
				ap_log_throttled("ap-facing", 5000,
					"GATE facing enemy=%s d=%.1f dot<%.2f (still observing tracks, scheduling rejected)",
					e.name.c_str(), static_cast<double>(e.distance),
					static_cast<double>(facing_dot));
			}

			++examined;
			++g_ap_sum_targets;
			seen_enemies.insert(e.instance.address);
			ap_enemy_state_t& st = g_ap_enemies[e.instance.address];
			st.name = e.name;

			const std::vector<active_anim_t> anims = read_active_animations(e.instance);
			// Track memory can take >100ms when discovery is scanning fields.
			// Using the tick-start timestamp for clip_start inflated the
			// apparent hit delay by exactly that scan time, making a 533ms
			// table entry look like a 689ms hit and firing late. Timestamp
			// the read itself and use it for every derived deadline.
			const std::uint64_t read_now = now_ms();
			st.last_refresh_ms = read_now;
			tracks_now += static_cast<int>(anims.size());
			g_dbg_tracks_last_tick += static_cast<int>(anims.size());
			std::unordered_set<std::uint64_t> current_tracks;
			current_tracks.reserve(anims.size());

			for (const active_anim_t& a : anims)
			{
				if (a.id.empty())
					continue;
				current_tracks.insert(a.track);
				ap_track_state_t& ts = st.tracks[a.track];
				const bool reappeared = ts.miss_polls > 0;
				ts.miss_polls = 0;

				const bool is_new = ts.id.empty();
				const bool changed = !is_new && ts.id != a.id;
				// A pooled AnimationTrack reused after a one-poll gap, after
				// it stopped (playing 0 -> 1), or whose playhead rewound is a
				// NEW swing. Previously only a strict playhead decrease
				// counted, so a reused track observed mid-clip (time >= old)
				// never produced DETECT/SCHEDULE and its hit landed as an
				// unattributed IMPACT orphan.
				const bool reset = !is_new && !changed
					&& (reappeared
						|| (!ts.last_playing && a.playing)
						|| a.time + 0.001f < ts.last_time);
				ts.last_seen_ms = read_now;
				ts.last_playing = a.playing;

				const deepwoken::anim_time_t* entry = deepwoken::find_attack_anim(a.id);
				bool matched_by_learned = false;
				bool matched_by_human = false;
				float row_speed = kApStaticRefSpeed;
				// A static row is only authoritative at the speed it was measured
				// at (kApStaticRefSpeed). At other speeds its wall time does not
				// follow the generic scale model (some moves hit far later), so
				// an exact-speed learned/human row may override the scaled static
				// value. With no such row the static row still schedules.
				const bool static_at_ref = entry != nullptr
					&& deepwoken::timing_is_calibrated(*entry)
					&& (std::fabs)(a.speed - kApStaticRefSpeed) < 0.03f;
				if (entry == nullptr || !deepwoken::timing_is_calibrated(*entry)
					|| !static_at_ref)
				{
					float human_speed = kApStaticRefSpeed;
					const deepwoken::anim_time_t* he = nullptr;
					// Human rows are a training aid. A learned row that has
					// already defended repeatedly outranks them.
					if (!ap_learned_is_trusted(a.id, a.speed))
						he = ap_human_find(a.id, a.speed, &human_speed);
					if (he != nullptr)
					{
						entry = he;
						matched_by_human = true;
						row_speed = human_speed;
					}
					else
					{
						float learned_speed = kApStaticRefSpeed;
						if (const deepwoken::anim_time_t* le = ap_learned_find(a.id, a.speed, &learned_speed))
						{
							entry = le;
							matched_by_learned = true;
							row_speed = learned_speed;
						}
					}
				}
				const bool matched_by_name = !matched_by_learned && !matched_by_human
					&& (entry == nullptr || !deepwoken::timing_is_calibrated(*entry))
					&& !a.name.empty()
					&& (entry = deepwoken::find_attack_anim_by_name(a.name)) != nullptr;
				const bool calibrated = entry != nullptr && deepwoken::timing_is_calibrated(*entry);

				if (is_new || changed)
				{
					ap_logf("TRACK event=%s enemy=%s d=%.1f track=0x%llx id=%s name=%s time=%.3f speed=%.3f playing=%d looped=%d src=0x%llx known=%d calibrated=%d",
						changed ? "changed" : "appear",
						e.name.c_str(), static_cast<double>(e.distance),
						static_cast<unsigned long long>(a.track),
						a.id.c_str(), a.name.empty() ? "(empty)" : a.name.c_str(),
						static_cast<double>(a.time), static_cast<double>(a.speed),
						a.playing ? 1 : 0, a.looped ? 1 : 0,
						static_cast<unsigned long long>(a.source_off),
						entry ? 1 : 0, calibrated ? 1 : 0);
				}

				// Looped tracks are locomotion/idle clips, not attack swings.
				// They are still tracked so a pooled track changing ID or
				// resetting can be noticed, but they never schedule a press.
				if (a.looped)
				{
					if (is_new || changed)
					{
						ap_log_throttled("looped-" + a.id, 5000,
							"IGNORE looped enemy=%s id=%s time=%.3f speed=%.3f src=0x%llx (locomotion, not an attack)",
							e.name.c_str(), a.id.c_str(), static_cast<double>(a.time),
							static_cast<double>(a.speed),
							static_cast<unsigned long long>(a.source_off));
					}
					ts.id = a.id;
					ts.last_time = a.time;
					ts.swing_start_ms = 0;
					ts.swing_logged = false;
					ts.oneshot_rejected = false;
					continue;
				}

				float speed = a.speed;
				if (!std::isfinite(speed) || speed <= 0.05f || speed > 20.f)
					speed = 1.f;
				float playhead = a.time;
				if (!std::isfinite(playhead) || playhead < 0.f)
					playhead = 0.f;
				const std::uint64_t elapsed_ms = static_cast<std::uint64_t>(
					static_cast<double>(playhead) / static_cast<double>(speed) * 1000.0);

				const bool is_start = is_new || changed || reset;
				if (!is_start)
				{
					// Continuation of a swing already announced. For unknown
					// or uncalibrated clips, sample playhead progression so
					// its real hit delay can be measured from IMPACT.
					if (!calibrated && ts.swing_logged && ts.swing_start_ms != 0
						&& read_now - ts.swing_start_ms <= 900)
					{
						const bool advanced = ts.last_progress_time < 0.f
							|| playhead - ts.last_progress_time >= 0.03f;
						const bool clock_ok = read_now - ts.last_progress_ms >= 45;
						if (advanced && clock_ok)
						{
							ts.last_progress_time = playhead;
							ts.last_progress_ms = read_now;
							ap_logf("PROGRESS swing#%llu enemy=%s id=%s label=%s time=%.3f speed=%.3f elapsed=%llums track=0x%llx",
								static_cast<unsigned long long>(ts.swing_id),
								e.name.c_str(), a.id.c_str(),
								entry ? entry->label : "(unknown)",
								static_cast<double>(playhead), static_cast<double>(speed),
								static_cast<unsigned long long>(read_now >= ts.swing_start_ms
									? read_now - ts.swing_start_ms : 0),
								static_cast<unsigned long long>(a.track));
						}
					}
					ts.last_time = playhead;
					continue;
				}

				const std::uint64_t swing_id = ++g_ap_swing_seq;
				// clip_start stays anchored to wall read_now (pipeline invariant).
				// The playhead only refines clip_start when the swing was joined
				// mid-animation, never when it starts fresh at elapsed 0.
				const std::uint64_t clip_start = read_now >= elapsed_ms
					? read_now - elapsed_ms : read_now;
				const float hp0 = ap_read_local_health();
				++g_ap_dbg_swings;
				if (elapsed_ms > g_ap_dbg_first_seen_max_ms)
					g_ap_dbg_first_seen_max_ms = elapsed_ms;

				const char* label = entry ? entry->label : "(none)";
				const std::int64_t dup_clip_gap = static_cast<std::int64_t>(clip_start)
					- static_cast<std::int64_t>(st.last_swing_clip_start);
				const bool duplicate_swing = !st.last_swing_id.empty()
					&& st.last_swing_id == a.id
					&& st.last_swing_ms != 0
					&& read_now >= st.last_swing_ms
					&& read_now - st.last_swing_ms <= 700
					&& dup_clip_gap >= -150 && dup_clip_gap <= 150;
				if (duplicate_swing)
				{
					// A transient scanner miss (>=2 polls) makes the same track
					// look new again mid-clip. Reattach it to the announced swing
					// instead of scheduling a second parry press.
					ts.id = a.id;
					ts.last_time = playhead;
					ts.last_seen_ms = read_now;
					ts.swing_id = st.last_swing_seq;
					ts.swing_start_ms = st.last_swing_clip_start;
					ts.last_progress_ms = read_now;
					ts.last_progress_time = playhead;
					ts.swing_logged = true;
					ts.oneshot_rejected = true;
					++g_ap_sum_rejected;
					ap_logf("SKIP swing#%llu reason=duplicate_swing id=%s label=%s speed=%.3f clip_start=%llums prior_clip_start=%llums (same swing already announced; no key press)",
						static_cast<unsigned long long>(st.last_swing_seq), a.id.c_str(), label,
						static_cast<double>(speed),
						static_cast<unsigned long long>(clip_start),
						static_cast<unsigned long long>(st.last_swing_clip_start));
					continue;
				}
				st.last_swing_id = a.id;
				st.last_swing_seq = swing_id;
				st.last_swing_clip_start = clip_start;
				st.last_swing_ms = read_now;
				const char* reason = is_new ? "new-track"
					: (changed ? "id-change"
						: (reappeared ? "reappeared" : ((!ts.last_playing && a.playing) ? "resumed" : "playhead-reset")));
				ap_logf("DETECT swing#%llu enemy=%s d=%.1f id=%s name=%s label=%s matched_by=%s calibrated=%d reason=%s time=%.3f speed=%.3f playing=%d looped=0 facing=%d elapsed=%llums clip_start=%llums track=0x%llx src=0x%llx hp=%.1f",
					static_cast<unsigned long long>(swing_id),
					e.name.c_str(), static_cast<double>(e.distance), a.id.c_str(),
					a.name.empty() ? "(empty)" : a.name.c_str(), label,
					matched_by_name ? "name" : (matched_by_human ? "human" : (matched_by_learned ? "learned" : (entry ? "id" : "none"))),
					calibrated ? 1 : 0, reason, static_cast<double>(playhead),
					static_cast<double>(speed), a.playing ? 1 : 0, facing_ok ? 1 : 0,
					static_cast<unsigned long long>(elapsed_ms),
					static_cast<unsigned long long>(clip_start),
					static_cast<unsigned long long>(a.track),
					static_cast<unsigned long long>(a.source_off), static_cast<double>(hp0));

				ts.id = a.id;
				ts.last_time = playhead;
				ts.last_seen_ms = read_now;
				ts.swing_id = swing_id;
				ts.swing_start_ms = clip_start;
				ts.last_progress_ms = read_now;
				ts.last_progress_time = playhead;
				ts.swing_logged = true;
				ts.oneshot_rejected = false;

				ap_debug_emit(e, a, entry, calibrated, label, clip_start, read_now);

				if (ap_post_parry_reaction(e.instance.address, speed, clip_start))
				{
					++g_ap_sum_rejected;
					ts.oneshot_rejected = true;
					ap_logf("SKIP swing#%llu reason=post_parry_reaction id=%s label=%s speed=%.3f clip_start=%llums (parried recoil clip; no key press)",
						static_cast<unsigned long long>(swing_id), a.id.c_str(), label,
						static_cast<double>(speed),
						static_cast<unsigned long long>(clip_start));
					continue;
				}

				if (!entry)
				{
					++g_ap_sum_unknown;
					ts.oneshot_rejected = true;
					ap_logf("REJECT swing#%llu reason=no_table_entry id=%s (measuring PROGRESS + IMPACT only; no key press)",
						static_cast<unsigned long long>(swing_id), a.id.c_str());
					ap_watch_add(swing_id, clip_start, read_now, 0, false, e.name, a.id, label,
						e.instance.address, a.track, speed, static_cast<int>(elapsed_ms), "no_table_entry");
					continue;
				}
				if (!calibrated)
				{
					++g_ap_sum_uncalibrated;
					ts.oneshot_rejected = true;
					ap_logf("REJECT swing#%llu reason=no_calibrated_timing id=%s label=%s (measuring PROGRESS + IMPACT only; no key press)",
						static_cast<unsigned long long>(swing_id), a.id.c_str(), label);
					ap_watch_add(swing_id, clip_start, read_now, 0, false, e.name, a.id, label,
						e.instance.address, a.track, speed, static_cast<int>(elapsed_ms), "no_calibrated_timing");
					continue;
				}

				if (!facing_ok)
				{
					++g_ap_sum_rejected;
					ap_logf("REJECT swing#%llu reason=facing id=%s label=%s d=%.1f need_dot=%.2f",
						static_cast<unsigned long long>(swing_id), a.id.c_str(), label,
						static_cast<double>(e.distance), static_cast<double>(facing_dot));
					ap_watch_add(swing_id, clip_start, read_now,
						static_cast<int>(entry->delay_ms), true, e.name, a.id, label,
						e.instance.address, a.track, speed, static_cast<int>(elapsed_ms), "facing");
					continue;
				}
				if (e.distance < entry->min_distance)
				{
					++g_ap_sum_rejected;
					ap_logf("REJECT swing#%llu reason=too_close id=%s label=%s d=%.1f min=%.1f",
						static_cast<unsigned long long>(swing_id), a.id.c_str(), label,
						static_cast<double>(e.distance), static_cast<double>(entry->min_distance));
					ap_watch_add(swing_id, clip_start, read_now,
						static_cast<int>(entry->delay_ms), true, e.name, a.id, label,
						e.instance.address, a.track, speed, static_cast<int>(elapsed_ms), "too_close");
					continue;
				}
				if (entry->range > 0 && e.distance > static_cast<float>(entry->range))
				{
					++g_ap_sum_rejected;
					ap_logf("REJECT swing#%llu reason=too_far id=%s label=%s d=%.1f max=%d",
						static_cast<unsigned long long>(swing_id), a.id.c_str(), label,
						static_cast<double>(e.distance), static_cast<int>(entry->range));
					ap_watch_add(swing_id, clip_start, read_now,
						static_cast<int>(entry->delay_ms), true, e.name, a.id, label,
						e.instance.address, a.track, speed, static_cast<int>(elapsed_ms), "too_far");
					continue;
				}

				++g_ap_sum_known;
				const std::uint8_t action_count = deepwoken::timing_action_count(*entry);
				int first_when_ms = 0;
				std::uint64_t first_due_ms = 0;
				for (std::uint8_t ai = 0; ai < action_count; ++ai)
				{
					const deepwoken::anim_action_entry_t act = deepwoken::timing_action_at(*entry, ai);
					// Wall impact time scales with enemy attack speed; the row's
					// when_ms is normalised to the live track speed (learned rows
					// were measured at row_speed, static rows at kApStaticRefSpeed).
					// Per-animation windup: some clips hold a lead-in pose before
					// the strike, so the row's when lands early. Seed offsets live in
					// anim_windup.hpp; learned rows already include their own
					// measured lead-in and are excluded from the static table.
					const bool windup_eligible = !matched_by_learned && !matched_by_human && !matched_by_name;
					const int windup_ms = windup_eligible
						? deepwoken::find_anim_windup_ms(a.id, speed) : 0;
					const int scaled_when = (std::clamp)(
						ap_scale_when_ms(static_cast<int>(act.when_ms), row_speed, speed)
							+ windup_ms + settings::deepwoken::ap_windup_ms,
						40, 4000);
					if (ai == 0)
						first_when_ms = scaled_when;
					const int jitter = settings::deepwoken::auto_parry_jitter_ms > 0
						? random_int(-settings::deepwoken::auto_parry_jitter_ms,
							settings::deepwoken::auto_parry_jitter_ms) : 0;
					const std::int64_t due_signed = static_cast<std::int64_t>(clip_start)
						+ static_cast<std::int64_t>(scaled_when)
						+ static_cast<std::int64_t>(settings::deepwoken::auto_parry_bias_ms)
						+ static_cast<std::int64_t>(jitter)
						- static_cast<std::int64_t>(settings::deepwoken::ap_latency_ms * 0.5f)
						- static_cast<std::int64_t>(settings::deepwoken::ap_lead_ms);
					const std::uint64_t due = due_signed > 0
						? static_cast<std::uint64_t>(due_signed) : clip_start;
					if (ai == 0)
						first_due_ms = due;

					ap_task_t task{};
					task.swing_id = swing_id;
					task.due = due;
					task.hit_ms = clip_start + static_cast<std::uint64_t>(
						(std::max)(0, scaled_when));
					task.enemy = e.instance.address;
					task.enemy_name = e.name;
					task.anim_id = a.id;
					task.type = act.type;
					task.clip_start = clip_start;
					task.when_ms = scaled_when;
					task.track = a.track;
					task.animator = find_animator_for_model(e.instance);
					task.speed = speed;
					task.scheduled_at = read_now;
					task.hitbox = ap_resolve_hitbox(*entry, act);
					task.duih = entry->duih;
					task.predict = !entry->duih && !entry->dp;
					task.predict_s = (std::max)(0.f, entry->pfht)
						+ (std::max)(0.f, settings::deepwoken::ap_latency_ms * 0.5f) / 1000.f;
					if (settings::deepwoken::ap_human_timing)
					{
						ap_logf("HUMAN_MODE swing#%llu action=%s when=%dms due=%llums enemy=%s id=%s (auto press paused; recording human parry)",
							static_cast<unsigned long long>(swing_id), ap_action_name(act.type),
							scaled_when, static_cast<unsigned long long>(due),
							e.name.c_str(), a.id.c_str());
						continue;
					}
					// One press per swing per action type: never queue the same
					// action twice for one clip (multi-action rows can repeat a
					// parry beat; a second press on the same swing is spam).
					bool duplicate_task = false;
					for (const ap_task_t& queued : g_ap_tasks)
					{
						if (queued.swing_id == swing_id && queued.type == act.type)
						{
							duplicate_task = true;
							break;
						}
					}
					if (duplicate_task)
						continue;
					++g_ap_sum_tasks;
					g_ap_tasks.push_back(std::move(task));

					const std::string key_hint = ap_action_key_hint(act.type, parry_vk, dodge_vk);
					const long long late_at_plan = due <= read_now
						? static_cast<long long>(read_now - due) : 0;
					const bool cooldown_note = act.type == deepwoken::anim_action::parry
						&& ap_parry_on_cooldown(read_now);
					ap_logf("SCHEDULE swing#%llu action=%s when=%dms windup=%+dms speed=%.2f due=%llums now=%llums late_at_plan=%lldms first_seen_elapsed=%llums clip_start=%llums jitter=%dms key=%s cooldown_at_plan=%d hb_valid=%d hb_ignore=%d box=%.0fx%.0fx%.0f zoff=%.1f fhb=%d hso=%.1f duih=%d predict_ms=%.0f enemy=%s id=%s",
						static_cast<unsigned long long>(swing_id), ap_action_name(act.type),
						scaled_when, windup_ms, static_cast<double>(speed),
						static_cast<unsigned long long>(due), static_cast<unsigned long long>(read_now),
						late_at_plan, static_cast<unsigned long long>(elapsed_ms),
						static_cast<unsigned long long>(clip_start), jitter,
						key_hint.c_str(), cooldown_note ? 1 : 0,
						task.hitbox.valid ? 1 : 0, task.hitbox.ignore ? 1 : 0,
						static_cast<double>(task.hitbox.size_x),
						static_cast<double>(task.hitbox.size_y),
						static_cast<double>(task.hitbox.size_z),
						static_cast<double>(task.hitbox.local_z_offset),
						entry->fhb ? 1 : 0, static_cast<double>(entry->hso),
						entry->duih ? 1 : 0,
						static_cast<double>(task.predict_s * 1000.f),
						e.name.c_str(), a.id.c_str());
				}
				ap_watch_add(swing_id, clip_start, read_now, first_when_ms, true,
					e.name, a.id, label,
					e.instance.address, a.track, speed, static_cast<int>(elapsed_ms),
					nullptr, first_due_ms);
			}

			for (auto it = st.tracks.begin(); it != st.tracks.end();)
			{
				if (current_tracks.find(it->first) != current_tracks.end())
				{
					++it;
					continue;
				}
				++it->second.miss_polls;
				if (it->second.miss_polls >= 2)
				{
					if (examined == 1)
					{
						ap_logf("TRACK event=disappear enemy=%s track=0x%llx id=%s last_time=%.3f",
							e.name.c_str(), static_cast<unsigned long long>(it->first),
							it->second.id.empty() ? "(empty)" : it->second.id.c_str(),
							static_cast<double>(it->second.last_time));
					}
					it = st.tracks.erase(it);
				}
				else
				{
					++it;
				}
			}
		}
		g_ap_tracks_now = tracks_now;
		ap_human_poll();
		ap_human_pending_tick(now);

		if (examined == 0 && !s.mobs.empty())
		{
			const deepwoken::entity_t& e0 = s.mobs.front();
			ap_log_throttled("obs-zero", 2000,
				"TARGETS0 mobs=%zu humanoid_rej=%d dead_rej=%d knocked_rej=%d far_rej=%d first=%s d=%.1f humanoid=%d hp=%.1f knocked=%d local=(%.1f,%.1f,%.1f) mob_pos=(%.1f,%.1f,%.1f) range=%.1f",
				s.mobs.size(), dbg_humanoid, dbg_dead, dbg_knocked, dbg_far,
				e0.name.c_str(), static_cast<double>(e0.distance), e0.has_humanoid ? 1 : 0,
				static_cast<double>(e0.health), e0.knocked ? 1 : 0,
				static_cast<double>(s.local_position.x), static_cast<double>(s.local_position.y), static_cast<double>(s.local_position.z),
				static_cast<double>(e0.position.x), static_cast<double>(e0.position.y), static_cast<double>(e0.position.z),
				static_cast<double>(global_range));
		}

		if (now - g_ap_last_summary_ms >= 5000)
		{
			g_ap_last_summary_ms = now;
			ap_logf("SUMMARY polls=%llu targets=%llu tracks=%d swings=%llu unknown=%llu uncalibrated=%llu scheduled=%llu reject_gate=%llu tasks=%llu exec=%llu skip=%llu inputs=%llu impacts=%llu max_first_seen=%llums pending_tasks=%zu watches=%zu learned=%zu prior_ms=%d",
				static_cast<unsigned long long>(g_ap_sum_polls),
				static_cast<unsigned long long>(g_ap_sum_targets),
				g_ap_tracks_now,
				static_cast<unsigned long long>(g_ap_dbg_swings),
				static_cast<unsigned long long>(g_ap_sum_unknown),
				static_cast<unsigned long long>(g_ap_sum_uncalibrated),
				static_cast<unsigned long long>(g_ap_sum_known),
				static_cast<unsigned long long>(g_ap_sum_rejected),
				static_cast<unsigned long long>(g_ap_sum_tasks),
				static_cast<unsigned long long>(g_ap_sum_exec),
				static_cast<unsigned long long>(g_ap_sum_skip),
				static_cast<unsigned long long>(g_ap_sum_inputs),
				static_cast<unsigned long long>(g_ap_sum_impacts),
				static_cast<unsigned long long>(g_ap_dbg_first_seen_max_ms),
				g_ap_tasks.size(), g_ap_watches.size(),
				g_ap_learned.size(), g_ap_prior_when_ms);
			g_ap_sum_polls = 0;
			g_ap_sum_targets = 0;
			g_ap_sum_unknown = 0;
			g_ap_sum_uncalibrated = 0;
			g_ap_sum_known = 0;
			g_ap_sum_rejected = 0;
			g_ap_sum_tasks = 0;
			g_ap_sum_exec = 0;
			g_ap_sum_skip = 0;
			g_ap_sum_inputs = 0;
			g_ap_sum_impacts = 0;
			g_ap_dbg_swings = 0;
			g_ap_dbg_first_seen_max_ms = 0;
		}

		// Prune enemies no longer near us.
		for (auto it = g_ap_enemies.begin(); it != g_ap_enemies.end();)
		{
			if (seen_enemies.find(it->first) == seen_enemies.end() && now - it->second.last_refresh_ms > 3000)
				it = g_ap_enemies.erase(it);
			else
				++it;
		}
		if (g_ap_enemies.size() > 64)
			g_ap_enemies.clear();
	}


	bool scan_workspace(deepwoken::snapshot_t& s)
	{
		s = {};
		s.sequence = now_ms();

		if (!game::workspace.address)
			return false;

		s.local_valid = local_state(s.local_position, s.local_health, s.local_max_health);
		if (s.local_valid && game::local_character.address)
		{
			const rbx::instance_t lhrp = game::local_character.find_first_child("HumanoidRootPart");
			primitive_data_t lprim{};
			if (lhrp.address && read_primitive(lhrp, lprim))
			{
				s.local_bounds = stable_character_box(game::local_character, lprim.position, lprim.size);
				const math::vector3 vel = memory->read<math::vector3>(
					lprim.primitive + Offsets::Primitive::AssemblyLinearVelocity);
				if (std::isfinite(vel.x) && std::isfinite(vel.y) && std::isfinite(vel.z)
					&& std::fabs(vel.x) < 2000.f && std::fabs(vel.y) < 2000.f && std::fabs(vel.z) < 2000.f)
				{
					s.local_velocity = vel;
					s.local_velocity_valid = true;
				}
			}
		}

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
				bool rotation_finite = true;
				for (int ri = 0; ri < 3; ++ri)
					for (int ci = 0; ci < 3; ++ci)
						if (!std::isfinite(rotation.m[ri][ci]))
							rotation_finite = false;
				if (rotation_finite && entity.facing_valid)
				{
					entity.rotation = rotation;
					entity.rotation_valid = true;
				}
				entity.bounds = stable_character_box(child, primitive.position, primitive.size);
				{
					const math::vector3 vel = memory->read<math::vector3>(
						primitive.primitive + Offsets::Primitive::AssemblyLinearVelocity);
					if (std::isfinite(vel.x) && std::isfinite(vel.y) && std::isfinite(vel.z)
						&& std::fabs(vel.x) < 2000.f && std::fabs(vel.y) < 2000.f
						&& std::fabs(vel.z) < 2000.f)
					{
						entity.velocity = vel;
						entity.velocity_valid = true;
					}
				}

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
		if (!settings::deepwoken::auto_parry && !settings::deepwoken::auto_assassinate)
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
		// autoparry observer is driven from run() every iteration (see below)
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
				static bool was_auto_parry_debug = false;
				if (settings::deepwoken::auto_parry_debug && !was_auto_parry_debug)
				{
					ap_logf("enabled auto_parry=%d assassinate=%d anim_container_off=0x%llx",
						settings::deepwoken::auto_parry ? 1 : 0,
						settings::deepwoken::auto_assassinate ? 1 : 0,
						static_cast<unsigned long long>(Offsets::Animator::ActiveAnimations));
				}
				was_auto_parry_debug = settings::deepwoken::auto_parry_debug;
			}

			// Heartbeat (auto_parry_debug only, every 5s): proves the loop is alive
			// and shows pipeline counts even when no cue ever fires. Placed at
			// loop top so it reports last-completed scan/tick state even if
			// this iteration's scan throws (the catch below logs that too).
			{
				static std::uint64_t last_heartbeat = 0;
				const std::uint64_t hb_now = now_ms();
				if (settings::deepwoken::auto_parry_debug && hb_now - last_heartbeat >= 5000)
				{
					last_heartbeat = hb_now;
					ap_logf("heartbeat local_valid=%d input_allowed=%d menu=%d mobs=%zu chests=%zu campfires=%zu live_children=%d tracks_window=%d zero_track_enemies_window=%d no_animator_window=%d container=persisted=0x%llx discovered=0x%llx discovery_done=%d discovery_attempts=%d discovery_best=%zu animator_cache=%zu animator_discoveries=%d last_scan=%llums workspace=0x%llx",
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
			// Run BEFORE the observer too: an observer tick can spend tens of
			// ms on discovery, and an already-due parry must never wait behind
			// that scan.
			process_pending();
			ap_dispatch_tasks(deepwoken::snapshot());
			autoparry_observer_tick();
			ap_dispatch_tasks(deepwoken::snapshot());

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
					ap_log_throttled("scan-failed", 5000,
						"scan_workspace failed workspace=0x%llx",
						static_cast<unsigned long long>(game::workspace.address));
				}
				last_scan_ms = now_ms() - scan_started;

				// Reaction-relevant modes scan tighter: detection latency is
				// bounded by the scan period, and many table delays are
				// 250-400ms. The playhead subtraction in the cue tick removes
				// already-elapsed clip time, but a tick that runs after the
				// clip (or its hit) has passed cannot recover it.
				const bool reaction_relevant = settings::deepwoken::auto_parry;
				next_scan = now + (reaction_relevant
					? random_int(25, 45)
					: random_int(85, 125));
			}

			{
				// Wake up 1ms before a due press instead of sleeping the full
				// 8ms loop period; dispatch jitter was 10-60ms live.
				int nap = 8;
				const std::uint64_t next_due = ap_next_due_ms();
				if (next_due != 0 && next_due <= now_ms() + 25)
					nap = 1;
				sleep_ms(nap);
			}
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
					ap_logf("worker exception type=%s what=%s (loop continues)",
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
					ap_logf("worker unknown exception (loop continues)");
				}
				mouse_left_up();
				mouse_right_up();
				sleep_ms(50);
			}
		}
	}



	// Combat-page sections (auto-parry observer + auto assassination).
	// Split out of the old tabbed draw_menu() for the flat UI (Phase F);
	// control bodies are verbatim, only the subtab wrapper was removed.
	namespace
	{
		// 12 edges of an axis-aligned corner list indexed by bits (x,y,z).
		constexpr int kApBoxEdges[12][2] = {
			{ 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 },
			{ 0, 2 }, { 1, 3 }, { 4, 6 }, { 5, 7 },
			{ 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };

		ImU32 ap_dbg_alpha(ImU32 c, float a)
		{
			if (a < 0.f) a = 0.f;
			if (a > 1.f) a = 1.f;
			return (c & 0x00FFFFFFu) | (static_cast<ImU32>(a * 255.f) << 24);
		}

		bool ap_dbg_project_box(const math::vector3& center,
			const math::matrix3& rot, const math::vector3& half,
			const math::vector2& dims, const math::matrix4& view, ImVec2 out[8])
		{
			const math::vector3 ax[3] = {
				{ rot.m[0][0], rot.m[1][0], rot.m[2][0] },
				{ rot.m[0][1], rot.m[1][1], rot.m[2][1] },
				{ rot.m[0][2], rot.m[1][2], rot.m[2][2] } };
			for (int i = 0; i < 8; ++i)
			{
				const float sx = (i & 1) ? 1.f : -1.f;
				const float sy = (i & 2) ? 1.f : -1.f;
				const float sz = (i & 4) ? 1.f : -1.f;
				const math::vector3 w{
					center.x + ax[0].x * sx * half.x + ax[1].x * sy * half.y + ax[2].x * sz * half.z,
					center.y + ax[0].y * sx * half.x + ax[1].y * sy * half.y + ax[2].y * sz * half.z,
					center.z + ax[0].z * sx * half.x + ax[1].z * sy * half.y + ax[2].z * sz * half.z };
				math::vector2 sc{};
				if (!game::visengine.world_to_screen(w, sc, dims, view))
					return false;
				out[i] = ImVec2(sc.x, sc.y);
			}
			return true;
		}
	}

	void draw_hitbox_overlay()
	{
		if (!settings::deepwoken::ap_debug_hitbox)
			return;
		if (!active())
			return;

		const std::uint64_t now = now_ms();
		std::vector<ap_dbg_box_t> boxes;
		{
			std::lock_guard<std::mutex> lk(g_ap_dbg_mtx);
			boxes = g_ap_dbg_boxes;
		}
		if (boxes.empty())
			return;

		const math::vector2 dims = game::visengine.get_dimensions();
		if (dims.x <= 1.f || dims.y <= 1.f)
			return;
		const math::matrix4 view = game::visengine.get_viewmatrix();
		ImDrawList* draw = ImGui::GetBackgroundDrawList();

		const deepwoken::snapshot_t s = snapshot();

		// Part-style hitbox: filled translucent faces + bright edges.
		// Green = the hitbox currently overlaps the local body box (in range,
		// the SAT gate would pass); red = out of range.
		const ImU32 col_in = IM_COL32(60, 230, 90, 255);
		const ImU32 col_out = IM_COL32(240, 60, 60, 255);
		const ImU32 col_body = IM_COL32(240, 240, 240, 170);
		constexpr int kFaces[6][4] = {
			{ 0, 2, 6, 4 }, { 1, 3, 7, 5 },
			{ 0, 1, 5, 4 }, { 2, 3, 7, 6 },
			{ 0, 1, 3, 2 }, { 4, 5, 7, 6 } };

		for (const ap_dbg_box_t& b : boxes)
		{
			if (b.expire_ms <= now)
				continue;
			const std::uint64_t left = b.expire_ms - now;
			const float a = left < 300
				? static_cast<float>(left) / 300.f : 1.f;

			// Follow the live enemy root when it is still in the snapshot so
			// the box stays glued to the dummy/player as it moves.
			const deepwoken::entity_t* live = nullptr;
			if (b.enemy_addr)
			{
				for (const deepwoken::entity_t& e : s.mobs)
				{
					if (e.instance.address == b.enemy_addr)
					{
						live = &e;
						break;
					}
				}
			}
			math::vector3 center = b.center;
			math::matrix3 rot = b.rot;
			if (live)
			{
				const math::vector3 off{ 0.f, 0.f, b.local_z_offset };
				const math::vector3 shifted = live->rotation * off;
				center = { live->position.x + shifted.x, live->position.y + shifted.y,
					live->position.z + shifted.z };
				rot = live->rotation;
			}

			bool in_range = false;
			float dist = 0.f, margin = 0.f;
			if (b.has_box && s.local_valid)
			{
				ap_hitbox_spec_t spec{};
				spec.valid = true;
				spec.size_x = b.half.x * 2.f;
				spec.size_y = b.half.y * 2.f;
				spec.size_z = b.half.z * 2.f;
				spec.local_z_offset = b.local_z_offset;
				const math::vector3 root_pos = live ? live->position : b.center;
				in_range = ap_hitbox_overlaps_local(s, root_pos, rot, spec,
					0.f, &dist, &margin);
			}
			else
			{
				const math::vector3 root_pos = live ? live->position : b.center;
				dist = root_pos.distance(s.local_position);
				in_range = s.local_valid
					&& dist <= settings::deepwoken::auto_parry_range;
			}

			const ImU32 base = in_range ? col_in : col_out;
			const ImU32 col = ap_dbg_alpha(base, a);
			const ImU32 fill = ap_dbg_alpha(base, a * 0.22f);

			ImVec2 pts[8];
			if (!ap_dbg_project_box(center, rot, b.half, dims, view, pts))
				continue;
			if (b.has_box)
			{
				for (const auto& f : kFaces)
					draw->AddQuadFilled(pts[f[0]], pts[f[1]], pts[f[2]], pts[f[3]], fill);
			}
			for (const auto& ed : kApBoxEdges)
				draw->AddLine(pts[ed[0]], pts[ed[1]], col, 2.0f);

			int top = 0;
			for (int i = 1; i < 8; ++i)
				if (pts[i].y < pts[top].y)
					top = i;
			char text[224];
			if (b.has_box && b.when_ms > 0)
				snprintf(text, sizeof(text), "%s [%s] @%dms  %s d=%.1f",
					b.id.c_str(), b.label.c_str(), b.when_ms,
					in_range ? "IN RANGE" : "OUT OF RANGE", static_cast<double>(dist));
			else
				snprintf(text, sizeof(text), "%s [%s]%s  %s d=%.1f",
					b.id.c_str(), b.label.c_str(),
					b.has_box ? " hitbox-only" : " no-hitbox",
					in_range ? "IN RANGE" : "OUT OF RANGE", static_cast<double>(dist));
			const float lx = pts[top].x;
			const float ly = pts[top].y - 16.f;
			draw->AddText(ImVec2(lx + 1.f, ly + 1.f),
				IM_COL32(0, 0, 0, static_cast<int>(a * 220.f)), text);
			draw->AddText(ImVec2(lx, ly), col, text);
		}

		// Local body box projected the same way (the box the SAT gate tests).
		if (s.local_valid && s.local_bounds.valid)
		{
			const math::vector3 mn = s.local_bounds.min;
			const math::vector3 mx = s.local_bounds.max;
			const math::vector3 center{
				(mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f, (mn.z + mx.z) * 0.5f };
			const math::vector3 half{
				(mx.x - mn.x) * 0.5f, (mx.y - mn.y) * 0.5f, (mx.z - mn.z) * 0.5f };
			ImVec2 pts[8];
			if (ap_dbg_project_box(center, math::matrix3::identity(), half,
				dims, view, pts))
			{
				for (const auto& ed : kApBoxEdges)
					draw->AddLine(pts[ed[0]], pts[ed[1]], col_body, 1.0f);
			}
		}
	}

	void draw_combat_menu()
	{
		ImGui::TextDisabled("External combat - reads Workspace.Live, sends input only");
		ImGui::Separator();

		ImGui::TextDisabled("Auto parry (reference Defender model: Timing actions -> validated tasks)");
		ImAdd::CheckBox("Auto Parry", &settings::deepwoken::auto_parry);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Reads nearby enemy AnimationTracks, matches the attack to the truth.txt timing table, then sends the bound parry/block/dodge key at clip_start + when (latency-compensated). Unknown or uncalibrated attacks are measured but never guessed.");
		if (settings::deepwoken::auto_parry)
		{
			ImGui::TextDisabled("Live pressing is active - keep Roblox focused and this menu closed while fighting");
			keybind::keybind_selector("Parry Key", &settings::deepwoken::parry_key);
			keybind::keybind_selector("Block Key", &settings::deepwoken::block_key);
			keybind::keybind_selector("Dodge Key", &settings::deepwoken::dodge_key_setting);
			ImAdd::SliderFloat("AP Range", &settings::deepwoken::auto_parry_range, 3.f, 30.f, "%.0f");
			ImAdd::SliderInt("AP Timing Bias", &settings::deepwoken::auto_parry_bias_ms, -250, 400, "%d ms");
			ImAdd::SliderInt("AP Jitter", &settings::deepwoken::auto_parry_jitter_ms, 0, 100, "%d ms");
			ImAdd::SliderFloat("AP Facing Dot", &settings::deepwoken::auto_parry_facing_dot, 0.0f, 1.0f, "%.2f");
			ImAdd::SliderInt("AP Poll Ms", &settings::deepwoken::auto_parry_poll_ms, 1, 20, "%d ms");
			ImAdd::SliderInt("AP Max Targets", &settings::deepwoken::auto_parry_max_targets, 1, 8, "%d");
			ImAdd::SliderInt("AP Punishable Ms", &settings::deepwoken::auto_parry_punishable_ms, 0, 3000, "%d ms");
			ImAdd::SliderInt("AP After Ms", &settings::deepwoken::auto_parry_after_ms, 0, 3000, "%d ms");
			ImAdd::CheckBox("AP Repeat Parry (rpue)", &settings::deepwoken::auto_parry_repeat);
			ImAdd::CheckBox("Fallback Block", &settings::deepwoken::ap_fallback_block);
			ImAdd::CheckBox("Fallback Dodge", &settings::deepwoken::ap_fallback_dodge);
			ImAdd::SliderInt("Fallback Dodge Tries", &settings::deepwoken::ap_fallback_dodge_attempts, 1, 5, "%d");
			ImAdd::CheckBox("Fallback Vent", &settings::deepwoken::ap_fallback_vent);
			ImAdd::CheckBox("State Checks (Tempo/Break)", &settings::deepwoken::ap_use_state_checks);
			ImAdd::SliderInt("Vent Min Tempo", &settings::deepwoken::ap_vent_min_tempo, 0, 200, "%d");
			ImAdd::SliderFloat("Block Max Break", &settings::deepwoken::ap_block_max_break_ratio, 0.0f, 1.0f, "%.2f");
			ImAdd::CheckBox("Roll Cancel (M2)", &settings::deepwoken::ap_roll_cancel);
			ImAdd::SliderInt("Roll Cancel Ms", &settings::deepwoken::ap_roll_cancel_delay_ms, 20, 400, "%d ms");
			ImAdd::SliderInt("Roll Cancel Hold Ms", &settings::deepwoken::ap_roll_cancel_hold_ms, 10, 200, "%d ms");
			ImAdd::SliderInt("Block Hold Ms", &settings::deepwoken::ap_block_hold_ms, 50, 1500, "%d ms");
			ImAdd::SliderInt("Tap Hold Ms", &settings::deepwoken::ap_tap_hold_ms, 1, 40, "%d ms");
			ImAdd::SliderInt("Dodge Hold Ms", &settings::deepwoken::ap_dodge_hold_ms, 20, 400, "%d ms");
			ImAdd::SliderInt("Vent Hold Ms", &settings::deepwoken::ap_vent_hold_ms, 20, 400, "%d ms");
			ImAdd::SliderInt("Tap Jitter Ms", &settings::deepwoken::ap_tap_jitter_ms, 0, 50, "%d ms");
			ImAdd::SliderInt("Max Late Ms", &settings::deepwoken::ap_max_late_ms, 5, 300, "%d ms");
			ImAdd::SliderInt("Press Gap Ms", &settings::deepwoken::ap_press_gap_ms, 0, 500, "%d ms");
			ImAdd::SliderInt("Attempt Resolve Ms", &settings::deepwoken::ap_attempt_resolve_ms, 40, 600, "%d ms");
			ImAdd::SliderInt("Parry CD Ms", &settings::deepwoken::ap_parry_cd_ms, 0, 1000, "%d ms");
			ImAdd::SliderInt("Parry Fail Lock Ms", &settings::deepwoken::ap_parry_fail_lock_ms, 300, 3000, "%d ms");
			ImAdd::SliderInt("Dodge CD Ms", &settings::deepwoken::ap_dodge_cooldown_ms, 0, 3000, "%d ms");
			ImAdd::SliderInt("Vent CD Ms", &settings::deepwoken::ap_vent_cooldown_ms, 0, 20000, "%d ms");
			ImAdd::SliderFloat("Latency Ms", &settings::deepwoken::ap_latency_ms, 0.0f, 300.0f, "%.0f");
			ImAdd::SliderInt("AP Lead Ms", &settings::deepwoken::ap_lead_ms, 0, 250, "%d ms");
			ImAdd::SliderInt("AP Windup Ms", &settings::deepwoken::ap_windup_ms, -200, 600, "%d ms");
			ImAdd::CheckBox("Human Timing Mode", &settings::deepwoken::ap_human_timing);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Optional manual training mode. Auto pressing pauses while this is on: parry attacks yourself with the Parry Key and NIGHTFALL records your press delay from each enemy swing's clip_start per attack id + speed. Three consistent presses confirm a row (saved to autoparry-human.json) and Auto Parry schedules that attack from the recorded human reaction timing. Static calibrated rows still win.");
			ImAdd::SliderInt("Post-Parry Guard Ms", &settings::deepwoken::ap_post_parry_guard_ms, 0, 300, "%d ms");
		}

		ImAdd::CheckBox("Auto Parry Debug Log", &settings::deepwoken::auto_parry_debug);
		ImGui::SameLine();
		ImGui::TextDisabled("(?)");
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Writes one end-to-end trace to deepwoken-autoparry.log next to NIGHTFALL.exe: TRACK, DETECT, REJECT, SCHEDULE, EXEC (SendInput result + key), LOCALANIM, IMPACT (measured health-drop timing), RESULT and SUMMARY. Leave enabled while calibrating.");

		ImAdd::CheckBox("Show Hitboxes", &settings::deepwoken::ap_debug_hitbox);
		ImGui::SameLine();
		ImGui::TextDisabled("(?)");
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Draws every caught attack hitbox like a body part: filled faces + edges, green when the hitbox currently overlaps your body box (in range, gate passes) and red when it does not (out of range). Colour follows the enemy live, label shows anim id, name, expected when_ms, state and distance. White box = your own body box.");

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

}
