#pragma once

// Per-animation windup (lead-in) offsets.
//
// Some attacks hold a windup pose before their active frames, so the row's
// action `when_ms` lands well before the real damage tick. The static table
// (anim_times.hpp) cannot express that: its values are measured from the same
// clip source at a nominal speed and scaled through the generic
// ap_scale_when_ms wall model. This table adds the missing windup, in
// milliseconds, to the scheduled `when` for the listed animation ids inside
// the measured playback-speed band (speed * 100, inclusive).
//
// Every seed row below is a live wall-clock measurement from
// deepwoken-pary.log (date 2026-12-20): median at_clip_ms of the attributed
// IMPACT minus the scaled model output at that speed (base = 105ms +
// (when - 105) * 0.56 / speed, with the extra-lead clamp from
// ap_scale_when_ms). Bands with no seed row fall through to the plain model
// and runtime calibration (ap_calibration_observe / learned JSON) keeps
// measuring. A learned row always wins over this table.

#include <cstdint>
#include <string>

namespace deepwoken
{
    struct anim_windup_t
    {
        const char* id;
        const char* label;
        int bucket_min;   // speed * 100 inclusive
        int bucket_max;   // speed * 100 inclusive
        int windup_ms;    // added to the scaled when_ms
        const char* source;
    };

    inline const anim_windup_t kAttackWindups[] = {
        // Mantra / critical windups: the clip holds before the strike.
        { "5953326460", "RisingFlameWindup", 65, 85, 180, "live_impact" },
        { "5963021481", "PhoenixSlam", 65, 85, 185, "live_impact" },
        { "117640869373208", "HITLERCRITFLAME", 60, 78, 115, "live_impact" },
        { "78527715560798", "Flameleapp", 92, 110, 350, "live_impact" },
        // Generic weapon M1s (WeaponTest/sword modules in the reference):
        // the 1.0-speed clips run a full charge before the hit.
        { "5067090007", "1_GenericGreatAxe2", 65, 92, 120, "live_impact" },
        { "5067105317", "1_GenericGreatAxe3", 65, 90, 95, "live_impact" },
        { "5064195992", "1_GenericGreatAxe1", 92, 105, 530, "live_impact" },
        { "5064195992", "1_GenericGreatAxe1", 106, 130, 380, "live_impact" },
        { "7600160919", "1_GenericSword1", 92, 110, 280, "live_impact" },
    };

    inline int find_anim_windup_ms(const std::string& id, float speed)
    {
        if (id.empty() || !(speed > 0.05f) || speed > 4.f)
            return 0;
        const int bucket = static_cast<int>(speed * 100.f + 0.5f);
        // Scan ids arrive as "rbxassetid://<digits>"; the table stores bare
        // digits. Compare the numeric tail so the windup actually applies.
        const std::size_t slash = id.rfind("//");
        const std::string numeric_id = slash == std::string::npos ? id : id.substr(slash + 2);
        int total = 0;
        for (const anim_windup_t& w : kAttackWindups)
        {
            if (numeric_id != w.id)
                continue;
            if (bucket < w.bucket_min || bucket > w.bucket_max)
                continue;
            // Sum would double-apply if bands ever overlapped; the seeds are
            // disjoint per id, so the first match is authoritative.
            total = w.windup_ms;
            break;
        }
        return total;
    }
}
