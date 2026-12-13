#pragma once

#include "state.h"

namespace fam::rules
{
	// Game thread, once after kDataLoaded. Parses GetConfig().rules into compiled
	// rules, resolving every identifier through fam::keys. A rule that cannot
	// compile is logged once and disabled.
	void Compile();

	// Game thread. Applies every enabled rule to the record. Never calls store::.
	void Evaluate(RE::Actor* a_actor, Record& a_record);
}
