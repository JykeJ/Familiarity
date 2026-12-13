#pragma once

#include <string>
#include <string_view>

namespace fam::keys
{
	// Resolve a config identifier to a game form, cached. GAME THREAD ONLY.
	//
	// "Plugin.esp:0xFORM" / "Plugin.esp:FORM" -> TESDataHandler::LookupForm
	// anything else                          -> TESForm::LookupByEditorID
	RE::TESForm*    Resolve(std::string_view a_spec);
	RE::TESFaction* Faction(std::string_view a_spec);
	RE::TESRace*    Race(std::string_view a_spec);
	RE::BGSKeyword* Keyword(std::string_view a_spec);

	// The reference's editor id, else its base's, else empty.
	std::string ActorEditorId(RE::Actor* a_actor);

	// Clears the resolver cache (e.g. after a load).
	void Reset();
}
