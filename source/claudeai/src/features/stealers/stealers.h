#pragma once
#include <string>
#include <cache/cache.h>

namespace stealers
{
	// On-demand, read-only capture about one other player (button click in the
	// Players window only — no periodic scanning). Reports are plain text,
	// also written under Stealers/ next to the exe by write_report_file().
	std::string steal_build_report(const cache::entity_t& player);
	std::string steal_hair_report(const cache::entity_t& player);
	bool write_report_file(const std::string& username, const char* kind, const std::string& report);
}
