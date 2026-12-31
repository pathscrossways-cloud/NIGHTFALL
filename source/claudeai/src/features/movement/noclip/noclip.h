#pragma once

#include <cstdint>
#include <string>

namespace movement
{
	namespace noclip
	{
		// Snapshot of the noclip worker state for the debug panel. Copied under
		// a mutex; all addresses/fields are read-only observations.
		struct debug_state_t final
		{
			bool character_valid{ false };
			bool noclip_enabled{ false };
			bool active{ false };
			bool knocked{ false };

			std::uint64_t character{ 0 };
			std::uint64_t root_part{ 0 };
			std::uint64_t root_primitive{ 0 };
			std::uint64_t humanoid{ 0 };

			std::uint32_t tracked_parts{ 0 };
			std::uint32_t parts_collide_set{ 0 };
			std::uint32_t parts_original_collide{ 0 };
			std::uint32_t clears_per_sec{ 0 };
			std::uint32_t resets_per_sec{ 0 };
			std::uint64_t clears_total{ 0 };
			std::uint64_t resets_total{ 0 };
			std::uint64_t verify_fails{ 0 };

			float pos_x{ 0.f };
			float pos_y{ 0.f };
			float pos_z{ 0.f };
			float vel_x{ 0.f };
			float vel_y{ 0.f };
			float vel_z{ 0.f };
			float speed{ 0.f };
			float max_speed{ 0.f };
			std::uint64_t snapbacks{ 0 };
			std::uint64_t fast_ticks{ 0 };

			std::uint32_t world_tracked{ 0 };
			std::uint64_t world_clears{ 0 };
			std::uint32_t world_resets{ 0 };
			std::uint64_t world_scan_visits{ 0 };

			std::uint64_t controller_manager{ 0 };
			std::uint64_t air_controller{ 0 };
			std::uint64_t ground_controller{ 0 };
			std::uint64_t ground_sensor{ 0 };
			std::uint32_t controller_matches{ 0 };
			std::uint32_t controller_offset{ 0 };
			std::uint64_t controller_value{ 0 };
			std::uint32_t controller_writes{ 0 };
			std::uint32_t controller_write_fails{ 0 };
			bool controller_forced{ false };

			std::uint8_t humanoid_state{ 0 };
			std::uint16_t humanoid_state_id{ 0 };
			bool platform_stand{ false };
			float hip_height{ 0.f };
			float walkspeed{ 0.f };
			float health{ 0.f };

			std::uint64_t sample_ms{ 0 };
		};

		void run();

		debug_state_t debug_state();
		void debug_reset_counters();
		void debug_dump_now();
		std::string debug_log_path();
	}
}
