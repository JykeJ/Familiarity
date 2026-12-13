#include "bond.h"

#include "config.h"
#include "metrics.h"
#include "names.h"
#include "skyrimnet_bridge.h"

#include <cstdio>
#include <unordered_map>
#include <unordered_set>

namespace fam::bond
{
	namespace
	{
		constexpr RE::FormID kPlayerMarriedFaction = 0x000C6472u;  // PlayerMarriedFaction
		constexpr RE::FormID kCurrentFollowerFaction = 0x0005C84Eu;  // CurrentFollowerFaction

		// Per-NPC memory counts, refreshed at most once per
		// forgetting.refreshGameHours. Game thread only, so no mutex.
		struct BondCache
		{
			int   qualifying{ 0 };
			float maxImportance{ 0.0f };
			float atDays{ 0.0f };
		};

		std::unordered_map<RE::FormID, BondCache> g_cache;

		// Name knowledge as it stood when the loaded save was restored (co-save
		// plus mirror import). A timeline clear keeps these names; names learned
		// after the load are not in the set and are reset.
		std::unordered_set<RE::FormID> g_nameBaseline;

		float ReadImportance(const nlohmann::json& a_row)
		{
			auto it = a_row.find("importance");
			if (it == a_row.end() || !it->is_number()) {
				it = a_row.find("importance_score");
			}
			if (it != a_row.end() && it->is_number()) {
				return static_cast<float>(it->get<double>());
			}
			return 0.0f;
		}

		std::string ReadText(const nlohmann::json& a_row)
		{
			auto it = a_row.find("text");
			if (it == a_row.end() || !it->is_string()) {
				it = a_row.find("content");
			}
			if (it != a_row.end() && it->is_string()) {
				return it->get<std::string>();
			}
			return {};
		}

		// Queries SkyrimNet memories and returns the qualifying count and the
		// maximum importance seen among qualifying ones. A qualifying memory is
		// one whose text mentions the player's name.
		BondCache QueryBond(const RE::FormID a_formId, const Record& a_record)
		{
			BondCache result;
			const auto& cfg = GetConfig().forgetting;

			if (!skyrimnet::MemorySystemReady()) {
				return result;  // no memory system: bond 0 from memories
			}

			nlohmann::json query = nlohmann::json::object();
			query["maxCount"] = cfg.memoryWindow;
			query["minImportance"] = cfg.qualifyingMemoryImportance;
			query["gameTimeAfter"] =
				(static_cast<double>(a_record.firstMet) - 1.0) * 86400.0;
			query["orderBy"] = "ImportanceDesc";
			query["isActive"] = true;

			const std::string response = skyrimnet::QueryMemories(a_formId, query.dump());
			const nlohmann::json rows = nlohmann::json::parse(response, nullptr, false);
			if (!rows.is_array()) {
				return result;
			}

			for (const auto& row : rows) {
				if (!row.is_object()) {
					continue;
				}
				if (!names::MentionsPlayer(ReadText(row))) {
					continue;
				}
				result.qualifying += 1;
				const float importance = ReadImportance(row);
				if (importance > result.maxImportance) {
					result.maxImportance = importance;
				}
			}
			return result;
		}

		int MemoryBondPoints(int a_qualifying)
		{
			if (a_qualifying >= 3) {
				return 3;
			}
			if (a_qualifying == 2) {
				return 2;
			}
			if (a_qualifying == 1) {
				return 1;
			}
			return 0;
		}

		int LineBondPoints(int a_lines)
		{
			if (a_lines >= 200) {
				return 3;
			}
			if (a_lines >= 80) {
				return 2;
			}
			if (a_lines >= 30) {
				return 1;
			}
			return 0;
		}

		int ConvoBondPoints(int a_convos)
		{
			if (a_convos >= 10) {
				return 2;
			}
			if (a_convos >= 5) {
				return 1;
			}
			return 0;
		}

		// Papyrus relationship rank (kLover 4 ... kAcquaintance 0), inverted from
		// BGSRelationship::RELATIONSHIP_LEVEL (kLover 0 ... kAcquaintance 4).
		int PapyrusRelationshipRank(RE::Actor* a_actor)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player || !a_actor) {
				return 0;
			}
			auto* relationship = RE::BGSRelationship::GetRelationship(
				a_actor->GetActorBase(), player->GetActorBase());
			if (!relationship) {
				return 0;
			}
			return 4 - static_cast<int>(relationship->level.underlying());
		}

		bool IsMarriedToPlayer(RE::Actor* a_actor)
		{
			if (!a_actor) {
				return false;
			}
			auto* faction = RE::TESForm::LookupByID<RE::TESFaction>(kPlayerMarriedFaction);
			return faction && a_actor->GetFactionRank(faction, false) >= 0;
		}

		bool IsCurrentFollower(RE::Actor* a_actor)
		{
			auto* faction = RE::TESForm::LookupByID<RE::TESFaction>(kCurrentFollowerFaction);
			return faction && a_actor->GetFactionRank(faction, false) >= 0;
		}
	}

	bool Refresh(RE::Actor* a_actor, Record& a_record)
	{
		metrics::Scope metricsScope("bond refresh", 0.5);

		if (!a_actor) {
			return false;
		}

		// A fade only matters once the player's name is known; leaving forgetAt at
		// -1 keeps the "name unknown" sentinel the prompt reads.
		if (a_record.nameKnown == 0 && a_record.nameSrc == 0) {
			if (GetConfig().debug) {
				logger::debug("Familiarity bond: {:08X} skipped - name unknown, forgetAt left {:.2f}",
					a_actor->GetFormID(), a_record.forgetAt);
			}
			return false;
		}

		const auto& cfg = GetConfig().forgetting;
		const RE::FormID formId = a_actor->GetFormID();
		const float nowDays = NowDays();

		bool changed = false;
		BondCache cache;
		auto it = g_cache.find(formId);
		const bool stale = it == g_cache.end() ||
			(nowDays - it->second.atDays) >= static_cast<float>(cfg.refreshGameHours) / 24.0f;
		if (stale) {
			const auto queryStart = metrics::Now();
			cache = QueryBond(formId, a_record);
			char npcBuffer[16]{};
			std::snprintf(npcBuffer, sizeof(npcBuffer), "npc=%08X", static_cast<unsigned>(formId));
			metrics::Log("bond query", metrics::Ms(queryStart), npcBuffer);
			cache.atDays = nowDays;
			g_cache[formId] = cache;
		} else {
			cache = it->second;
		}

		const int bond = MemoryBondPoints(cache.qualifying) +
			LineBondPoints(static_cast<int>(a_record.lines)) +
			ConvoBondPoints(static_cast<int>(a_record.convos));

		const int rank = PapyrusRelationshipRank(a_actor);
		const bool isLover = rank >= 4;
		const bool isMarried = isLover && IsMarriedToPlayer(a_actor);

		const bool neverPivotal = cache.maxImportance >= cfg.pivotalMemoryImportance;
		const bool neverRank = rank >= 1;
		const bool neverLover = isLover || isMarried;
		const bool neverTeammate = a_actor->IsPlayerTeammate();
		const bool neverFollower = IsCurrentFollower(a_actor);
		const bool neverPinned = a_record.pinned != 0;
		const bool neverNameSrc = a_record.nameSrc == 1;
		const bool neverBond = bond >= cfg.neverForgetBond;
		const bool neverDisabled = !cfg.enabled;
		const bool neverForget = neverPivotal || neverRank || neverLover || neverTeammate ||
			neverFollower || neverPinned || neverNameSrc || neverBond || neverDisabled;

		const float nowRaw = nowDays + 1.0f;
		const bool alreadyFaded = a_record.forgetAt > 0.0f && nowRaw >= a_record.forgetAt;
		// The fade deadline already passed; talking to the NPC again must not push
		// forgetAt into the future until they actually re-learn the name.
		if (!(alreadyFaded && !neverForget)) {
			const float newForgetAt = neverForget
				? 0.0f
				: nowRaw + static_cast<float>(cfg.baseForgetNameDays) +
					static_cast<float>(bond) * static_cast<float>(cfg.bondDaysPerPoint);
			if (a_record.forgetAt != newForgetAt) {
				a_record.forgetAt = newForgetAt;
				changed = true;
			}
		}

		if (GetConfig().debug) {
			std::string reason;
			auto addReason = [&reason](const char* a_reason) {
				if (!reason.empty()) {
					reason += ",";
				}
				reason += a_reason;
			};
			if (neverPivotal) {
				addReason("pivotalMemory");
			}
			if (neverRank) {
				addReason("relationshipRank");
			}
			if (neverLover) {
				addReason("loverOrSpouse");
			}
			if (neverTeammate) {
				addReason("teammate");
			}
			if (neverFollower) {
				addReason("follower");
			}
			if (neverPinned) {
				addReason("pinned");
			}
			if (neverNameSrc) {
				addReason("nameSource");
			}
			if (neverBond) {
				addReason("bond");
			}
			if (neverDisabled) {
				addReason("forgettingDisabled");
			}
			if (reason.empty()) {
				reason = "none";
			}
			logger::debug(
				"Familiarity bond: {:08X} cache={} qualifying={} maxImportance={:.2f} bond={} (memory {} + lines {} + convos {}) neverForgetReason='{}' forgetAt={:.2f}",
				formId, stale ? "requeried" : "fresh", cache.qualifying, cache.maxImportance,
				bond, MemoryBondPoints(cache.qualifying),
				LineBondPoints(static_cast<int>(a_record.lines)),
				ConvoBondPoints(static_cast<int>(a_record.convos)),
				reason, a_record.forgetAt > 0.0f ? a_record.forgetAt - 1.0f : a_record.forgetAt);
		}
		return changed;
	}

	void Reset()
	{
		g_cache.clear();
	}

	void CaptureNameBaseline()
	{
		std::lock_guard lock(RecordsMutex());
		g_nameBaseline.clear();
		for (const auto& [id, record] : Records()) {
			if (record.nameKnown != 0 || record.forgetAt >= 0.0f) {
				g_nameBaseline.insert(id);
			}
		}
	}

	void ClearNameBaseline()
	{
		std::lock_guard lock(RecordsMutex());
		g_nameBaseline.clear();
	}

	void ForgetNameBaseline(RE::FormID a_formId)
	{
		std::lock_guard lock(RecordsMutex());
		g_nameBaseline.erase(a_formId);
	}

	void OnTimelineCleared()
	{
		std::lock_guard lock(RecordsMutex());
		int cleared = 0;
		int kept = 0;
		for (auto& [id, record] : Records()) {
			if (record.nameSrc != 0 || record.pinned != 0 ||
				g_nameBaseline.find(id) != g_nameBaseline.end()) {
				++kept;
				continue;
			}
			if (record.nameKnown != 0 || record.forgetAt != -1.0f) {
				++cleared;
			}
			record.nameKnown = 0;
			record.forgetAt = -1.0f;
		}
		logger::debug("Familiarity bond: timeline clear - reset {} name(s) learned after the save, kept {} from the save",
			cleared, kept);
	}
}
