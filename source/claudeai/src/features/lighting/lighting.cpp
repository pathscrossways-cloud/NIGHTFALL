#include "lighting.h"

#include <game/game.h>
#include <memory/memory.h>
#include <Offsets/Offsets.hpp>
#include <sdk/math/math.h>
#include <settings.h>

#include <cstdint>
#include <cmath>
#include <vector>
#include <thread>
#include <chrono>

// World lighting controls ported from Palantir's NoFog / FullBright options:
//   * NoFog: FogStart = FogEnd = 9e9 on Lighting, Atmosphere Density/Haze/Glare = 0.
//   * FullBright: Ambient/OutdoorAmbient = round(level*25.5)/255 gray,
//     Brightness = level, ExposureCompensation = level * 0.15 (level 0..10).
// Deepwoken's WorldClient tweens Lighting continuously, so both features
// re-apply on every tick (Palantir enforces with GetPropertyChangedSignal)
// and restore the captured originals when switched off.

namespace
{
	constexpr float kFogFar = 9.0e9f;
	constexpr int kMaxAtmospheres = 4;

	struct atmosphere_t
	{
		std::uint64_t address{ 0 };
		float density{ 0.f };
		float glare{ 0.f };
		float haze{ 0.f };
	};

	struct saved_t
	{
		std::uint64_t lighting{ 0 };
		bool valid{ false };
		float fog_start{ 0.f };
		float fog_end{ 0.f };
		math::vector3 fog_color{};
		math::vector3 ambient{};
		math::vector3 outdoor_ambient{};
		float brightness{ 0.f };
		float exposure{ 0.f };
		atmosphere_t atmospheres[kMaxAtmospheres]{};
		int atmosphere_count{ 0 };
	};

	saved_t g_saved{};
	bool g_fog_applied{ false };
	bool g_fullbright_applied{ false };

	inline bool approx(float a, float b, float eps = 0.0001f)
	{
		return std::fabs(a - b) <= eps;
	}

	inline bool approx3(const math::vector3& a, const math::vector3& b, float eps = 0.0001f)
	{
		return approx(a.x, b.x, eps) && approx(a.y, b.y, eps) && approx(a.z, b.z, eps);
	}

	float clamped_level()
	{
		float level = settings::lighting::fullbright_level;
		if (!std::isfinite(level))
			level = 5.f;
		if (level < 0.f)
			level = 0.f;
		if (level > 10.f)
			level = 10.f;
		return level;
	}

	math::vector3 fullbright_color()
	{
		// Palantir: math.floor(level * 25.5 + 0.5) -> Color3.fromRGB(v, v, v).
		const float level = clamped_level();
		const float byte = std::floor(level * 25.5f + 0.5f);
		const float v = byte / 255.f;
		return { v, v, v };
	}

	void capture(std::uint64_t lighting)
	{
		g_saved = saved_t{};
		g_saved.lighting = lighting;

		g_saved.fog_start = memory->read<float>(lighting + Offsets::Lighting::FogStart);
		g_saved.fog_end = memory->read<float>(lighting + Offsets::Lighting::FogEnd);
		g_saved.fog_color = memory->read<math::vector3>(lighting + Offsets::Lighting::FogColor);
		g_saved.ambient = memory->read<math::vector3>(lighting + Offsets::Lighting::Ambient);
		g_saved.outdoor_ambient = memory->read<math::vector3>(lighting + Offsets::Lighting::OutdoorAmbient);
		g_saved.brightness = memory->read<float>(lighting + Offsets::Lighting::Brightness);
		g_saved.exposure = memory->read<float>(lighting + Offsets::Lighting::ExposureCompensation);

		try
		{
			const std::vector<rbx::instance_t> children = rbx::instance_t(lighting).get_children();
			for (const rbx::instance_t& child : children)
			{
				if (!child.address || g_saved.atmosphere_count >= kMaxAtmospheres)
					continue;
				if (child.get_class_name() != "Atmosphere")
					continue;

				atmosphere_t& a = g_saved.atmospheres[g_saved.atmosphere_count++];
				a.address = child.address;
				a.density = memory->read<float>(child.address + Offsets::Atmosphere::Density);
				a.glare = memory->read<float>(child.address + Offsets::Atmosphere::Glare);
				a.haze = memory->read<float>(child.address + Offsets::Atmosphere::Haze);
			}
		}
		catch (...) {}

		g_saved.valid = true;
	}

	void restore(const saved_t& s)
	{
		if (!s.valid || !s.lighting)
			return;

		try
		{
			if (g_fog_applied)
			{
				memory->write<float>(s.lighting + Offsets::Lighting::FogStart, s.fog_start);
				memory->write<float>(s.lighting + Offsets::Lighting::FogEnd, s.fog_end);
				memory->write<math::vector3>(s.lighting + Offsets::Lighting::FogColor, s.fog_color);
			}
			for (int i = 0; i < s.atmosphere_count; ++i)
			{
				const atmosphere_t& a = s.atmospheres[i];
				if (!a.address)
					continue;
				memory->write<float>(a.address + Offsets::Atmosphere::Density, a.density);
				memory->write<float>(a.address + Offsets::Atmosphere::Glare, a.glare);
				memory->write<float>(a.address + Offsets::Atmosphere::Haze, a.haze);
			}
			if (g_fullbright_applied)
			{
				memory->write<math::vector3>(s.lighting + Offsets::Lighting::Ambient, s.ambient);
				memory->write<math::vector3>(s.lighting + Offsets::Lighting::OutdoorAmbient, s.outdoor_ambient);
				memory->write<float>(s.lighting + Offsets::Lighting::Brightness, s.brightness);
				memory->write<float>(s.lighting + Offsets::Lighting::ExposureCompensation, s.exposure);
			}
		}
		catch (...) {}

		g_fog_applied = false;
		g_fullbright_applied = false;
	}

	void apply_no_fog(std::uint64_t lighting, const saved_t& s)
	{
		const float start = memory->read<float>(lighting + Offsets::Lighting::FogStart);
		if (!approx(start, kFogFar, 1.f))
			memory->write<float>(lighting + Offsets::Lighting::FogStart, kFogFar);

		const float end = memory->read<float>(lighting + Offsets::Lighting::FogEnd);
		if (!approx(end, kFogFar, 1.f))
			memory->write<float>(lighting + Offsets::Lighting::FogEnd, kFogFar);

		for (int i = 0; i < s.atmosphere_count; ++i)
		{
			const atmosphere_t& a = s.atmospheres[i];
			if (!a.address)
				continue;
			if (memory->read<float>(a.address + Offsets::Atmosphere::Density) != 0.f)
				memory->write<float>(a.address + Offsets::Atmosphere::Density, 0.f);
			if (memory->read<float>(a.address + Offsets::Atmosphere::Haze) != 0.f)
				memory->write<float>(a.address + Offsets::Atmosphere::Haze, 0.f);
			if (memory->read<float>(a.address + Offsets::Atmosphere::Glare) != 0.f)
				memory->write<float>(a.address + Offsets::Atmosphere::Glare, 0.f);
		}
		g_fog_applied = true;
	}

	void apply_fullbright(std::uint64_t lighting)
	{
		const float level = clamped_level();
		const math::vector3 color = fullbright_color();
		const math::vector3 ambient = memory->read<math::vector3>(lighting + Offsets::Lighting::Ambient);
		if (!approx3(ambient, color))
			memory->write<math::vector3>(lighting + Offsets::Lighting::Ambient, color);

		const math::vector3 outdoor = memory->read<math::vector3>(lighting + Offsets::Lighting::OutdoorAmbient);
		if (!approx3(outdoor, color))
			memory->write<math::vector3>(lighting + Offsets::Lighting::OutdoorAmbient, color);

		const float brightness = memory->read<float>(lighting + Offsets::Lighting::Brightness);
		if (!approx(brightness, level))
			memory->write<float>(lighting + Offsets::Lighting::Brightness, level);

		const float exposure = memory->read<float>(lighting + Offsets::Lighting::ExposureCompensation);
		const float wanted_exposure = level * 0.15f;
		if (!approx(exposure, wanted_exposure))
			memory->write<float>(lighting + Offsets::Lighting::ExposureCompensation, wanted_exposure);

		g_fullbright_applied = true;
	}
}

void lighting::run()
{
	std::uint64_t last_datamodel = 0;

	while (true)
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(40));

		try
		{
			const std::uint64_t datamodel = game::datamodel.address;
			if (!datamodel)
			{
				// Process gone: forget the snapshot, nothing to write to.
				g_saved = saved_t{};
				g_fog_applied = false;
				g_fullbright_applied = false;
				last_datamodel = 0;
				continue;
			}

			if (datamodel != last_datamodel)
			{
				// New DataModel: old saved addresses are dead, never restore into them.
				g_saved = saved_t{};
				g_fog_applied = false;
				g_fullbright_applied = false;
				last_datamodel = datamodel;
			}

			const bool want = settings::lighting::no_fog || settings::lighting::fullbright;
			if (!want)
			{
				if (g_saved.valid && (g_fog_applied || g_fullbright_applied))
					restore(g_saved);
				g_saved = saved_t{};
				continue;
			}

			const rbx::instance_t lighting = game::datamodel.find_first_child_by_class("Lighting");
			if (!lighting.address)
			{
				if (g_saved.valid && g_saved.lighting)
					restore(g_saved);
				g_saved = saved_t{};
				continue;
			}

			if (!g_saved.valid || g_saved.lighting != lighting.address)
			{
				// Lighting service was recreated: restore the old one best-effort,
				// then capture the new service's current values.
				if (g_saved.valid && g_saved.lighting && g_saved.lighting != lighting.address)
					restore(g_saved);
				g_fog_applied = false;
				g_fullbright_applied = false;
				capture(lighting.address);
			}

			if (settings::lighting::no_fog)
				apply_no_fog(lighting.address, g_saved);
			else if (g_fog_applied)
			{
				// Only fog bits were touched; rewrite them, keep FullBright live.
				memory->write<float>(lighting.address + Offsets::Lighting::FogStart, g_saved.fog_start);
				memory->write<float>(lighting.address + Offsets::Lighting::FogEnd, g_saved.fog_end);
				memory->write<math::vector3>(lighting.address + Offsets::Lighting::FogColor, g_saved.fog_color);
				for (int i = 0; i < g_saved.atmosphere_count; ++i)
				{
					const atmosphere_t& a = g_saved.atmospheres[i];
					if (!a.address)
						continue;
					memory->write<float>(a.address + Offsets::Atmosphere::Density, a.density);
					memory->write<float>(a.address + Offsets::Atmosphere::Haze, a.haze);
					memory->write<float>(a.address + Offsets::Atmosphere::Glare, a.glare);
				}
				g_fog_applied = false;
			}

			if (settings::lighting::fullbright)
				apply_fullbright(lighting.address);
			else if (g_fullbright_applied)
			{
				memory->write<math::vector3>(lighting.address + Offsets::Lighting::Ambient, g_saved.ambient);
				memory->write<math::vector3>(lighting.address + Offsets::Lighting::OutdoorAmbient, g_saved.outdoor_ambient);
				memory->write<float>(lighting.address + Offsets::Lighting::Brightness, g_saved.brightness);
				memory->write<float>(lighting.address + Offsets::Lighting::ExposureCompensation, g_saved.exposure);
				g_fullbright_applied = false;
			}
		}
		catch (...) {}
	}
}

