#include "rules.h"

#include "config.h"
#include "keys.h"
#include "metrics.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace fam::rules
{
	namespace
	{
		struct StageCheck
		{
			RE::TESQuest* quest{ nullptr };
			std::uint16_t stage{ 0 };
		};

		struct CompiledRule
		{
			std::string id;
			bool        enabled{ true };
			int         priority{ 0 };

			bool                         hasPlayerFactionsAny{ false };
			std::vector<RE::TESFaction*> playerFactionsAny;

			bool             hasPlayerFactionRank{ false };
			RE::TESFaction*  playerFactionRankFaction{ nullptr };
			int              playerFactionRankMin{ 0 };

			bool                    hasPlayerQuestStagesAny{ false };
			std::vector<StageCheck> playerQuestStagesAny;

			bool           hasPlayerGlobal{ false };
			RE::TESGlobal* playerGlobal{ nullptr };
			float          playerGlobalMin{ 0.0f };

			std::vector<RE::TESFaction*> npcFactionsAny;

			bool        grantName{ false };
			bool        grantPinned{ false };
			std::string note;
		};

		std::vector<CompiledRule> g_rules;

		bool JsonBool(const nlohmann::json& a_object, const char* a_key, bool& a_out)
		{
			const auto it = a_object.find(a_key);
			if (it != a_object.end() && it->is_boolean()) {
				a_out = it->get<bool>();
				return true;
			}
			return false;
		}

		bool JsonInt(const nlohmann::json& a_object, const char* a_key, int& a_out)
		{
			const auto it = a_object.find(a_key);
			if (it != a_object.end() && it->is_number_integer()) {
				a_out = static_cast<int>(it->get<std::int64_t>());
				return true;
			}
			return false;
		}

		bool JsonFloat(const nlohmann::json& a_object, const char* a_key, float& a_out)
		{
			const auto it = a_object.find(a_key);
			if (it != a_object.end() && it->is_number()) {
				a_out = static_cast<float>(it->get<double>());
				return true;
			}
			return false;
		}

		bool JsonString(const nlohmann::json& a_object, const char* a_key, std::string& a_out)
		{
			const auto it = a_object.find(a_key);
			if (it != a_object.end() && it->is_string()) {
				a_out = it->get<std::string>();
				return true;
			}
			return false;
		}

		// Resolves every entry of a string array of faction specs. False on the
		// first malformed entry or unresolved identifier.
		bool AddFactions(const nlohmann::json& a_array, std::vector<RE::TESFaction*>& a_out)
		{
			if (!a_array.is_array()) {
				return false;
			}
			std::vector<RE::TESFaction*> factions;
			factions.reserve(a_array.size());
			for (const auto& element : a_array) {
				if (!element.is_string()) {
					return false;
				}
				auto* faction = keys::Faction(element.get<std::string>());
				if (!faction) {
					return false;
				}
				factions.push_back(faction);
			}
			a_out = std::move(factions);
			return true;
		}

		RE::TESQuest* ResolveQuest(const std::string& a_spec)
		{
			auto* form = keys::Resolve(a_spec);
			return form ? form->As<RE::TESQuest>() : nullptr;
		}

		RE::TESGlobal* ResolveGlobal(const std::string& a_spec)
		{
			auto* form = keys::Resolve(a_spec);
			return form ? form->As<RE::TESGlobal>() : nullptr;
		}

		// Scans the quest's executed and waiting stage lists for a done stage.
		// executedStages holds TESQuestStage values; waitingStages holds pointers.
		bool IsStageDone(RE::TESQuest* a_quest, std::uint16_t a_stage)
		{
			if (!a_quest) {
				return false;
			}

			if (auto* executed = a_quest->executedStages) {
				for (auto it = executed->begin(); it != executed->end(); ++it) {
					const auto& stage = *it;
					if (stage.data.index == a_stage && (stage.data.flags.underlying() & 1) != 0) {
						return true;
					}
				}
			}

			if (auto* waiting = a_quest->waitingStages) {
				for (auto it = waiting->begin(); it != waiting->end(); ++it) {
					auto* stage = *it;
					if (stage && stage->data.index == a_stage && (stage->data.flags.underlying() & 1) != 0) {
						return true;
					}
				}
			}

			return false;
		}

		bool Matches(const CompiledRule& a_rule, RE::Actor* a_actor, RE::PlayerCharacter* a_player)
		{
			// npcFactionsAny is required, so a compiled rule always has at least one.
			bool npcMatched = false;
			for (auto* faction : a_rule.npcFactionsAny) {
				if (faction && a_actor->GetFactionRank(faction, a_actor->IsPlayerRef()) >= 0) {
					npcMatched = true;
					break;
				}
			}
			if (!npcMatched) {
				return false;
			}

			if (a_rule.hasPlayerFactionsAny) {
				bool matched = false;
				for (auto* faction : a_rule.playerFactionsAny) {
					if (faction && a_player && a_player->GetFactionRank(faction, true) >= 0) {
						matched = true;
						break;
					}
				}
				if (!matched) {
					return false;
				}
			}

			if (a_rule.hasPlayerFactionRank) {
				if (!a_player || !a_rule.playerFactionRankFaction) {
					return false;
				}
				if (a_player->GetFactionRank(a_rule.playerFactionRankFaction, true) < a_rule.playerFactionRankMin) {
					return false;
				}
			}

			if (a_rule.hasPlayerQuestStagesAny) {
				bool matched = false;
				for (const auto& check : a_rule.playerQuestStagesAny) {
					if (IsStageDone(check.quest, check.stage)) {
						matched = true;
						break;
					}
				}
				if (!matched) {
					return false;
				}
			}

			if (a_rule.hasPlayerGlobal) {
				if (!a_rule.playerGlobal) {
					return false;
				}
				if (a_rule.playerGlobal->value < a_rule.playerGlobalMin) {
					return false;
				}
			}

			return true;
		}
	}

	void Compile()
	{
		g_rules.clear();

		const auto& cfg = GetConfig();
		if (!cfg.rules.is_array()) {
			logger::warn("Familiarity rules: config 'rules' is not an array - none compiled");
			return;
		}

		std::size_t index = 0;
		for (const auto& entry : cfg.rules) {
			++index;

			if (!entry.is_object()) {
				logger::warn("Familiarity rules: entry #{} is not an object - disabled", index);
				continue;
			}

			CompiledRule rule;
			JsonString(entry, "id", rule.id);
			JsonBool(entry, "enabled", rule.enabled);
			JsonInt(entry, "priority", rule.priority);

			const std::string label = rule.id.empty() ? ("#" + std::to_string(index)) : rule.id;

			if (const auto grantsIt = entry.find("grants"); grantsIt != entry.end() && grantsIt->is_object()) {
				JsonBool(*grantsIt, "name", rule.grantName);
				JsonBool(*grantsIt, "pinned", rule.grantPinned);
				JsonString(*grantsIt, "note", rule.note);
			}

			const auto whenIt = entry.find("when");
			if (whenIt == entry.end() || !whenIt->is_object()) {
				logger::warn("Familiarity rules: '{}' has no valid 'when' object - disabled", label);
				continue;
			}
			const auto& when = *whenIt;

			// npcFactionsAny is required: empty or missing disables the rule so no
			// rule can leak to everyone by accident.
			{
				const auto it = when.find("npcFactionsAny");
				if (it == when.end() || !it->is_array() || it->size() == 0) {
					logger::warn("Familiarity rules: '{}' has empty or missing npcFactionsAny - disabled", label);
					continue;
				}
				if (!AddFactions(*it, rule.npcFactionsAny)) {
					logger::warn("Familiarity rules: '{}' has an unresolved npcFactionsAny faction - disabled", label);
					continue;
				}
			}

			if (const auto it = when.find("playerFactionsAny"); it != when.end()) {
				if (!AddFactions(*it, rule.playerFactionsAny)) {
					logger::warn("Familiarity rules: '{}' has an invalid or unresolved playerFactionsAny - disabled", label);
					continue;
				}
				rule.hasPlayerFactionsAny = true;
			}

			if (const auto it = when.find("playerFactionRank"); it != when.end()) {
				if (!it->is_object()) {
					logger::warn("Familiarity rules: '{}' has a non-object playerFactionRank - disabled", label);
					continue;
				}
				std::string factionSpec;
				if (!JsonString(*it, "faction", factionSpec)) {
					logger::warn("Familiarity rules: '{}' playerFactionRank has no faction - disabled", label);
					continue;
				}
				auto* faction = keys::Faction(factionSpec);
				if (!faction) {
					logger::warn("Familiarity rules: '{}' playerFactionRank faction '{}' did not resolve - disabled", label, factionSpec);
					continue;
				}
				int minRank = 0;
				JsonInt(*it, "min", minRank);
				rule.hasPlayerFactionRank = true;
				rule.playerFactionRankFaction = faction;
				rule.playerFactionRankMin = minRank;
			}

			if (const auto it = when.find("playerQuestStagesAny"); it != when.end()) {
				if (!it->is_array()) {
					logger::warn("Familiarity rules: '{}' has a non-array playerQuestStagesAny - disabled", label);
					continue;
				}
				bool good = true;
				std::vector<StageCheck> checks;
				checks.reserve(it->size());
				for (const auto& element : *it) {
					if (!element.is_object()) {
						good = false;
						break;
					}
					std::string questSpec;
					if (!JsonString(element, "quest", questSpec)) {
						good = false;
						break;
					}
					auto* quest = ResolveQuest(questSpec);
					if (!quest) {
						good = false;
						break;
					}
					int stage = 0;
					if (!JsonInt(element, "stage", stage) || stage < 0 || stage > 0xFFFF) {
						good = false;
						break;
					}
					checks.push_back(StageCheck{ quest, static_cast<std::uint16_t>(stage) });
				}
				if (!good) {
					logger::warn("Familiarity rules: '{}' has an invalid or unresolved playerQuestStagesAny entry - disabled", label);
					continue;
				}
				rule.hasPlayerQuestStagesAny = true;
				rule.playerQuestStagesAny = std::move(checks);
			}

			if (const auto it = when.find("playerGlobal"); it != when.end()) {
				if (!it->is_object()) {
					logger::warn("Familiarity rules: '{}' has a non-object playerGlobal - disabled", label);
					continue;
				}
				std::string globalSpec;
				if (!JsonString(*it, "global", globalSpec)) {
					logger::warn("Familiarity rules: '{}' playerGlobal has no global - disabled", label);
					continue;
				}
				auto* global = ResolveGlobal(globalSpec);
				if (!global) {
					logger::warn("Familiarity rules: '{}' playerGlobal '{}' did not resolve - disabled", label, globalSpec);
					continue;
				}
				float minValue = 0.0f;
				JsonFloat(*it, "min", minValue);
				rule.hasPlayerGlobal = true;
				rule.playerGlobal = global;
				rule.playerGlobalMin = minValue;
			}

			g_rules.push_back(std::move(rule));
		}

		logger::info("Familiarity rules: compiled {} of {} configured", g_rules.size(), cfg.rules.size());
	}

	void Evaluate(RE::Actor* a_actor, Record& a_record)
	{
		metrics::Scope metricsScope("rules", 0.5);

		if (!a_actor) {
			return;
		}

		auto* player = RE::PlayerCharacter::GetSingleton();

		bool        haveNote{ false };
		int         bestPriority{ 0 };
		std::string bestNote;
		bool        grantName{ false };
		bool        grantPinned{ false };

		for (const auto& rule : g_rules) {
			if (!rule.enabled || !Matches(rule, a_actor, player)) {
				continue;
			}

			if (GetConfig().debug) {
				logger::debug("Familiarity rules: rule '{}' (priority {}) matched {:08X}",
					rule.id, rule.priority, a_actor->GetFormID());
			}

			// Highest priority wins the note; a tie keeps the earlier rule.
			if (!haveNote || rule.priority > bestPriority) {
				haveNote = true;
				bestPriority = rule.priority;
				bestNote = rule.note;
			}

			if (rule.grantName) {
				grantName = true;
			}
			if (rule.grantPinned) {
				grantPinned = true;
			}
		}

		// Empty when no rule matches, so a lost title disappears next evaluation.
		a_record.note = bestNote;

		if (grantPinned) {
			a_record.pinned = 1;
		}
		// A rule grant is public knowledge: promote a name that was already
		// learned or has faded, not only a never-learned one.
		if (grantName && GetConfig().rulesGrantNames) {
			a_record.nameKnown = 1;
			a_record.nameSrc = 1;
			a_record.forgetAt = 0.0f;
		}

		if (GetConfig().debug) {
			logger::debug(
				"Familiarity rules: winner note='{}' grantNameRequested={} grantPinned={} rulesGrantNames={} nameKnown={} forgetAt={:.2f}",
				a_record.note, grantName, grantPinned, GetConfig().rulesGrantNames,
				static_cast<int>(a_record.nameKnown),
				a_record.forgetAt > 0.0f ? a_record.forgetAt - 1.0f : a_record.forgetAt);
		}
	}
}
