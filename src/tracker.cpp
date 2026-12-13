#include "tracker.h"

#include "bond.h"
#include "config.h"
#include "keys.h"
#include "metrics.h"
#include "names.h"
#include "rules.h"
#include "skyrimnet_bridge.h"
#include "state.h"
#include "store.h"

#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <deque>
#include <exception>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace fam::tracker
{
	namespace
	{
		constexpr RE::FormID kPlayerFormId = 0x14u;

		// A conversation ends after this much real time with no line, or this
		// much game time (30 in-game minutes expressed in game DAYS).
		constexpr std::chrono::seconds kRealConversationGap{ 300 };
		constexpr float kGameConversationGapDays = 30.0f / 1440.0f;

		// An identical (actor, text) seen within this window is a duplicate.
		constexpr std::chrono::seconds kDedupeWindow{ 2 };

		constexpr std::size_t kDedupeCapacity = 128;

		// Ring lines older than this (real time) are dropped from a transcript.
		constexpr std::chrono::seconds kTranscriptMaxAge{ 600 };   // 10 real minutes

		// A plan line queued from SkyrimNet's ThreadPool. No RE:: or VM calls
		// happen until Drain() runs on the game thread.
		struct PendingLine
		{
			std::string type;
			RE::FormID  origin{ 0 };
			RE::FormID  target{ 0 };
			std::string text;
		};

		std::mutex               g_queueMutex;
		std::vector<PendingLine> g_queue;
		std::atomic<bool>        g_taskPending{ false };

		// Mirrors Config::learning.learnFromOthers so the callback can bail on a
		// third-party line with one atomic load and no further work. Set on the
		// game thread at the top of Drain.
		std::atomic<bool>        g_learnFromOthers{ true };

		struct DedupeEntry
		{
			RE::FormID                                id{ 0 };
			RE::FormID                                origin{ 0 };
			std::size_t                               hash{ 0 };
			std::chrono::steady_clock::time_point      when{};
		};

		// Runtime-only conversation bookkeeping (game thread only, not saved).
		struct ConversationMark
		{
			std::chrono::steady_clock::time_point real{};
			float                                  gameDays{ 0.0f };
			float                                  projectedLastSpoke{ 0.0f };
		};

		struct PendingPlayerLine
		{
			std::string                           text;
			std::chrono::steady_clock::time_point real{};
		};

		std::deque<DedupeEntry>                          g_dedupe;
		std::unordered_map<RE::FormID, ConversationMark> g_marks;
		std::unordered_map<RE::FormID, bool>             g_playerSpoke;
		// Latest per-NPC line token, bumped by every accepted line so only the
		// last line's flush timer finalizes the conversation. Game thread only.
		std::unordered_map<RE::FormID, std::uint64_t>    g_lineToken;
		PendingPlayerLine                                g_pendingPlayerLine;
		RE::FormID                                       g_lastPartner{ 0 };

		// Runtime-only learning bookkeeping (game thread only, except g_nextToken
		// which a detached quiet-timer thread only ever reads via a posted task).
		struct RingLine
		{
			std::string                           label;
			std::string                           text;
			std::chrono::steady_clock::time_point at{};
		};

		struct PendingAssessment
		{
			RE::FormID               npc{ 0 };
			std::uint64_t            token{ 0 };
			std::uint64_t            generation{ 0 };
			std::vector<std::string> lines;   // "Speaker: text"
			int                      linesAfter{ 0 };
		};

		std::unordered_map<RE::FormID, std::deque<RingLine>> g_ring;
		std::unordered_map<RE::FormID, float>                g_lastAssessDays;
		float                                                g_lastGlobalAssessDays = -1.0f;
		// A separate budget for NPC-to-NPC introductions, so a follower
		// introducing the player cannot consume the player's own assessment.
		std::unordered_map<RE::FormID, float>                g_lastIntroDays;                 // per-target introduction budget
		float                                                g_lastGlobalIntroDays = -1.0f;   // global introduction budget
		std::unordered_map<RE::FormID, int>                  g_assessmentsThisConversation;
		std::unordered_map<RE::FormID, PendingAssessment>    g_pending;
		std::atomic<std::uint64_t>                           g_nextToken{ 1 };

		// Reunion notice bookkeeping (game thread only, not saved). One notice per
		// NPC per qualifying gap: the stored value is the previous lastSpoke the
		// notice was fired for, so a new gap (a new lastSpoke value) fires again.
		std::unordered_map<RE::FormID, float> g_reunionNotifiedFor;   // lastSpoke value a notice was fired for

		// Generation sync bookkeeping (game thread only). A save load bumps
		// Generation(); the first sync after that clears runtime state. Kept at
		// namespace scope so the menu sink can run the same sync before it fires a
		// reunion notice.
		std::uint64_t g_seenGeneration = 0;
		bool          g_namesReady = false;
		int           g_lastTimelineState = -1;

		void FirePending(RE::FormID a_npc, std::uint64_t a_token);

		bool IsFollower(RE::Actor* a_actor);

		// The first string value among SkyrimNet's text keys.
		std::string TextFromObject(const nlohmann::json& a_object)
		{
			static const char* kKeys[] = { "dialogue", "line", "text", "narration" };
			for (const char* key : kKeys) {
				auto it = a_object.find(key);
				if (it != a_object.end() && it->is_string()) {
					return it->get<std::string>();
				}
			}
			return {};
		}

		std::string ExtractText(const nlohmann::json& a_data)
		{
			if (a_data.is_string()) {
				const std::string raw = a_data.get<std::string>();
				const nlohmann::json inner = nlohmann::json::parse(raw, nullptr, false);
				if (!inner.is_discarded() && inner.is_object()) {
					std::string text = TextFromObject(inner);
					if (!text.empty()) {
						return text;
					}
				}
				return raw;
			}
			if (a_data.is_object()) {
				return TextFromObject(a_data);
			}
			return {};
		}

		RE::FormID ReadFormId(const nlohmann::json& a_object, const char* a_key)
		{
			auto it = a_object.find(a_key);
			if (it == a_object.end()) {
				return 0;
			}
			if (it->is_number_unsigned()) {
				return static_cast<RE::FormID>(it->get<std::uint64_t>());
			}
			if (it->is_number_integer()) {
				return static_cast<RE::FormID>(it->get<std::int64_t>());
			}
			if (it->is_string()) {
				const std::string value = it->get<std::string>();
				return static_cast<RE::FormID>(std::strtoul(value.c_str(), nullptr, 10));
			}
			return 0;
		}

		std::string ReadString(const nlohmann::json& a_object, const char* a_key)
		{
			auto it = a_object.find(a_key);
			if (it != a_object.end() && it->is_string()) {
				return it->get<std::string>();
			}
			return {};
		}

		// Runs on SkyrimNet's ThreadPool. No RE:: calls, no VM calls, nothing
		// beyond debug logging.
		void OnSkyrimNetEvent(const std::string& a_json)
		{
			if (a_json.empty()) {
				return;
			}

			const nlohmann::json envelope = nlohmann::json::parse(a_json, nullptr, false);
			if (envelope.is_discarded() || !envelope.is_object()) {
				logger::debug("Familiarity: unparseable SkyrimNet event envelope");
				return;
			}

			const std::string type = ReadString(envelope, "type");
			const RE::FormID origin = ReadFormId(envelope, "originatingActorFormId");
			const RE::FormID target = ReadFormId(envelope, "targetActorFormId");

			const auto dataIt = envelope.find("data");
			const nlohmann::json empty = nlohmann::json();

			std::string text;
			if (origin != kPlayerFormId && target != kPlayerFormId) {
				// Neither side is the player. With learnFromOthers off this costs
				// one atomic load and nothing else: no extraction, no matching.
				if (!g_learnFromOthers.load(std::memory_order_relaxed)) {
					return;
				}
				if (type == "dialogue_background") {
					return;
				}
				text = ExtractText(dataIt != envelope.end() ? *dataIt : empty);
				if (text.empty()) {
					return;
				}
				// Fall through to queueing with the same PendingLine shape.
			} else {
				// Existing player-pair path, unchanged.
				text = ExtractText(dataIt != envelope.end() ? *dataIt : empty);
			}

			{
				std::lock_guard lock(g_queueMutex);
				g_queue.push_back(PendingLine{ type, origin, target, text });
			}

			if (!g_taskPending.exchange(true, std::memory_order_acq_rel)) {
				if (auto* taskInterface = SKSE::GetTaskInterface()) {
					taskInterface->AddTask([]() { Drain(); });
				} else {
					g_taskPending.store(false, std::memory_order_release);
				}
			}
		}

		bool IEquals(std::string_view a_left, std::string_view a_right)
		{
			if (a_left.size() != a_right.size()) {
				return false;
			}
			for (std::size_t i = 0; i < a_left.size(); ++i) {
				const int l = std::tolower(static_cast<unsigned char>(a_left[i]));
				const int r = std::tolower(static_cast<unsigned char>(a_right[i]));
				if (l != r) {
					return false;
				}
			}
			return true;
		}

		// Game thread only. Reads a human-readable name for where the player is
		// right now: the current location, else the parent cell. Returns an empty
		// string when capture is disabled, nothing is named, or the name is on the
		// blacklist. The result is truncated to 120 chars.
		std::string CapturePlace()
		{
			if (!GetConfig().place.enabled) {
				return {};
			}

			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player) {
				return {};
			}

			const char* name = nullptr;
			if (auto* location = player->GetCurrentLocation()) {
				name = location->GetFullName();
			}
			if (!name || !*name) {
				if (auto* cell = player->GetParentCell()) {
					name = cell->GetFullName();
				}
			}
			if (!name || !*name) {
				return {};
			}

			std::string place(name);
			for (const auto& blocked : GetConfig().place.blacklist) {
				if (IEquals(place, blocked)) {
					return {};
				}
			}

			if (place.size() > 120) {
				place.resize(120);
			}
			return place;
		}

		// Game thread only. Fires a persistent "reunion" notice when an NPC who has
		// spoken with the player before starts a new conversation after a long gap.
		// Skips silently, logging at debug, when the feature is off, the gap is too
		// short, or a notice was already fired for this same gap.
		void NotifyReunion(RE::Actor* a_actor, float a_prevLastSpoke, float a_nowDays)
		{
			if (!a_actor) {
				return;
			}
			const auto& cfg = GetConfig();
			const RE::FormID npcId = a_actor->GetFormID();
			if (!cfg.reunion.enabled) {
				if (cfg.debug) {
					logger::debug("Familiarity: reunion for {:08X} refused - feature disabled", npcId);
				}
				return;
			}

			if (IsFollower(a_actor)) {
				if (cfg.debug) {
					logger::debug("Familiarity: reunion for {:08X} refused - current follower", npcId);
				}
				return;
			}

			const float daysSince = (a_nowDays + 1.0f) - a_prevLastSpoke;
			if (daysSince < static_cast<float>(cfg.reunion.days)) {
				if (cfg.debug) {
					logger::debug(
						"Familiarity: reunion for {:08X} refused - only {:.1f} days since last spoke",
						npcId, daysSince);
				}
				return;
			}

			const auto noticedIt = g_reunionNotifiedFor.find(npcId);
			if (noticedIt != g_reunionNotifiedFor.end() && noticedIt->second == a_prevLastSpoke) {
				if (cfg.debug) {
					logger::debug("Familiarity: reunion for {:08X} already noticed for this gap", npcId);
				}
				return;
			}

			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player) {
				return;
			}

			const char* npcDisplay = a_actor->GetDisplayFullName();
			const std::string npcName = (npcDisplay && *npcDisplay) ? npcDisplay : "this person";

			const char* playerNamePtr = player->GetName();
			if (!playerNamePtr || !*playerNamePtr) {
				playerNamePtr = player->GetDisplayFullName();
			}
			const std::string playerName =
				(playerNamePtr && *playerNamePtr) ? playerNamePtr : "the player";

			const int wholeDays = static_cast<int>(std::lround(daysSince));
			const std::string when = wholeDays <= 1
				? std::string("a day")
				: (std::to_string(wholeDays) + " days");
			const std::string content = "It has been " + when +
				" since " + npcName + " last spoke with " + playerName + ".";

			const std::vector<std::uint32_t> audience{ static_cast<std::uint32_t>(npcId) };
			const int eventId = skyrimnet::RegisterPersistentEvent(content,
				static_cast<std::uint32_t>(npcId), static_cast<std::uint32_t>(kPlayerFormId),
				audience);

			g_reunionNotifiedFor[npcId] = a_prevLastSpoke;

			if (cfg.debug) {
				logger::debug(
					"Familiarity: reunion notice for {:08X} fired (event id {}, {:.1f} days): {}",
					npcId, eventId, daysSince, content);
			}
		}

		// Game thread only. True when the actor matches any configured skip rule.
		bool IsSkipped(RE::Actor* a_actor)
		{
			if (!a_actor) {
				return true;
			}
			const auto& cfg = GetConfig();

			for (const auto& spec : cfg.skip.factions) {
				if (auto* faction = keys::Faction(spec)) {
					if (a_actor->GetFactionRank(faction, false) >= 0) {
						if (cfg.debug) {
							logger::debug("Familiarity: skip {:08X} matched faction '{}'",
								a_actor->GetFormID(), spec);
						}
						return true;
					}
				}
			}

			auto* base = a_actor->GetActorBase();

			for (const auto& spec : cfg.skip.races) {
				if (auto* race = keys::Race(spec)) {
					if (a_actor->GetRace() == race || (base && base->GetRace() == race)) {
						if (cfg.debug) {
							logger::debug("Familiarity: skip {:08X} matched race '{}'",
								a_actor->GetFormID(), spec);
						}
						return true;
					}
				}
			}
			for (const auto& spec : cfg.skip.keywords) {
				if (auto* keyword = keys::Keyword(spec)) {
					if (a_actor->HasKeyword(keyword) || (base && base->HasKeyword(keyword))) {
						if (cfg.debug) {
							logger::debug("Familiarity: skip {:08X} matched keyword '{}'",
								a_actor->GetFormID(), spec);
						}
						return true;
					}
				}
			}

			if (!cfg.skip.editorIds.empty()) {
				const RE::FormID actorId = a_actor->GetFormID();
				const RE::FormID baseId = base ? base->GetFormID() : 0;
				const std::string editorId = keys::ActorEditorId(a_actor);
				for (const auto& spec : cfg.skip.editorIds) {
					if (auto* form = keys::Resolve(spec)) {
						if (form->GetFormID() == actorId || (baseId != 0 && form->GetFormID() == baseId)) {
							if (cfg.debug) {
								logger::debug("Familiarity: skip {:08X} matched editorId '{}'",
									actorId, spec);
							}
							return true;
						}
					}
					if (!editorId.empty() && IEquals(editorId, spec)) {
						if (cfg.debug) {
							logger::debug("Familiarity: skip {:08X} matched editorId '{}'",
								actorId, spec);
						}
						return true;
					}
				}
			}

			return false;
		}

		bool IsTrackableActor(RE::Actor* a_actor)
		{
			if (!a_actor) {
				return false;
			}
			if (a_actor->IsPlayerRef() || a_actor->IsDead()) {
				return false;
			}
			const char* name = a_actor->GetName();
			if (!name || !*name) {
				return false;
			}
			const RE::FormID id = a_actor->GetFormID();
			if (id == 0 || id >= 0xFF000000u) {
				return false;
			}
			if (IsSkipped(a_actor)) {
				return false;
			}
			return true;
		}

		bool NearPlayer(RE::Actor* a_actor, float a_radius = 2500.0f)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player || !a_actor) {
				return false;
			}
			if (a_actor->GetParentCell() != player->GetParentCell()) {
				auto* actorWorld = a_actor->GetWorldspace();
				auto* playerWorld = player->GetWorldspace();
				if (!actorWorld || actorWorld != playerWorld) {
					return false;
				}
			}
			const auto delta = a_actor->GetPosition() - player->GetPosition();
			return delta.SqrLength() <= a_radius * a_radius;
		}

		bool IsFollower(RE::Actor* a_actor)
		{
			if (!a_actor) {
				return false;
			}
			if (a_actor->IsPlayerTeammate()) {
				return true;
			}
			auto* faction = RE::TESForm::LookupByID<RE::TESFaction>(0x0005C84E);   // CurrentFollowerFaction
			return faction && a_actor->GetFactionRank(faction, false) >= 0;
		}

		void AppendRing(RE::FormID a_id, const std::string& a_label, const std::string& a_text, std::size_t a_cap)
		{
			auto& ring = g_ring[a_id];
			ring.push_back(RingLine{ a_label, a_text, std::chrono::steady_clock::now() });
			while (ring.size() > a_cap) {
				ring.pop_front();
			}
		}

		// Game thread only. Builds an "Speaker: text" transcript for one NPC from
		// its ring: lines older than kTranscriptMaxAge are dropped, then at most the
		// last a_windowBefore entries are taken.
		std::vector<std::string> BuildTranscript(RE::FormID a_id, int a_windowBefore)
		{
			std::vector<std::string> lines;
			const auto it = g_ring.find(a_id);
			if (it == g_ring.end()) {
				return lines;
			}
			const auto now = std::chrono::steady_clock::now();
			std::vector<const RingLine*> recent;
			recent.reserve(it->second.size());
			for (const auto& entry : it->second) {
				if (now - entry.at <= kTranscriptMaxAge) {
					recent.push_back(&entry);
				}
			}
			const std::size_t take = static_cast<std::size_t>((std::max)(1, a_windowBefore));
			const std::size_t start = recent.size() > take ? recent.size() - take : 0;
			lines.reserve(recent.size() - start);
			for (std::size_t i = start; i < recent.size(); ++i) {
				lines.push_back(recent[i]->label + ": " + recent[i]->text);
			}
			return lines;
		}

		// Game thread only. Makes room for a new actor when the tracked cap is
		// reached by dropping one unpinned record (the smallest max(lastSpoke,
		// firstMet)). Returns false only when the cap is reached and every record
		// is pinned. Never holds RecordsMutex across a store:: call.
		bool EnsureCapacity(RE::FormID a_formId)
		{
			const auto t0 = metrics::Now();
			const int cap = GetConfig().maxTrackedActors;
			if (cap <= 0) {
				return true;  // no limit
			}

			RE::FormID  victim = 0;
			bool        scanned = false;
			std::size_t scannedSize = 0;
			{
				std::lock_guard lock(RecordsMutex());
				auto& map = Records();
				if (map.find(a_formId) != map.end()) {
					return true;
				}
				if (static_cast<int>(map.size()) < cap) {
					return true;
				}

				scanned = true;
				scannedSize = map.size();

				bool  found = false;
				float oldest = 0.0f;
				auto* player = RE::PlayerCharacter::GetSingleton();
				auto* followerFaction = RE::TESForm::LookupByID<RE::TESFaction>(0x0005C84Eu);
				for (const auto& [id, record] : map) {
					if (record.pinned != 0 || record.nameSrc != 0) {
						continue;
					}
					if (auto* cand = RE::TESForm::LookupByID<RE::Actor>(id)) {
						if (cand->IsPlayerTeammate()) {
							continue;
						}
						if (followerFaction && cand->GetFactionRank(followerFaction, false) >= 0) {
							continue;
						}
						if (player) {
							if (auto* rel = RE::BGSRelationship::GetRelationship(
									cand->GetActorBase(), player->GetActorBase())) {
								if (4 - static_cast<int>(rel->level.underlying()) >= 1) {
									continue;
								}
							}
						}
					}
					const float score = record.lastSpoke > record.firstMet
						? record.lastSpoke
						: record.firstMet;
					if (!found || score < oldest) {
						found = true;
						oldest = score;
						victim = id;
					}
				}

				if (!found) {
					metrics::Log("EnsureCapacity", metrics::Ms(t0),
						("scanned=" + std::to_string(scannedSize)).c_str());
					return false;  // every record is pinned
				}

				map.erase(victim);
				g_marks.erase(victim);
			}

			bond::ForgetNameBaseline(victim);
			store::Clear(victim);
			store::FlushDirty();
			if (GetConfig().debug) {
				logger::debug("Familiarity: pruned {:08X} to make room for {:08X}", victim, a_formId);
			}
			if (scanned) {
				metrics::Log("EnsureCapacity", metrics::Ms(t0),
					("scanned=" + std::to_string(scannedSize)).c_str());
			}
			return true;
		}

		bool IsDuplicate(RE::FormID a_origin, RE::FormID a_target, const std::string& a_text,
			std::chrono::steady_clock::time_point a_now)
		{
			const std::size_t hash = std::hash<std::string>{}(a_text);

			bool duplicate = false;
			for (auto it = g_dedupe.begin(); it != g_dedupe.end();) {
				if (a_now - it->when > kDedupeWindow) {
					it = g_dedupe.erase(it);
					continue;
				}
				if (it->origin == a_origin && it->id == a_target && it->hash == hash) {
					duplicate = true;
				}
				++it;
			}

			if (!duplicate) {
				g_dedupe.push_back(DedupeEntry{ a_target, a_origin, hash, a_now });
				if (g_dedupe.size() > kDedupeCapacity) {
					g_dedupe.pop_front();
				}
			}
			return duplicate;
		}

		// Game thread only. Marks the record as knowing the player's name and
		// projects the change. Never holds RecordsMutex across store::Project.
		void ApplyLearned(RE::FormID a_npc)
		{
			auto* actor = RE::TESForm::LookupByID<RE::Actor>(a_npc);
			Record bondRecord;
			{
				std::lock_guard lock(RecordsMutex());
				auto& map = Records();
				auto it = map.find(a_npc);
				if (it == map.end()) {
					return;
				}
				it->second.nameKnown = 1;
				it->second.nameSrc = 0;
				if (GetConfig().forgetting.enabled) {
					it->second.forgetAt = NowDays() + 1.0f +
						static_cast<float>(GetConfig().forgetting.baseForgetNameDays);
				} else {
					it->second.forgetAt = 0.0f;
				}
				bondRecord = it->second;
			}

			if (actor) {
				bond::Refresh(actor, bondRecord);
			}

			Record snapshot;
			{
				std::lock_guard lock(RecordsMutex());
				auto& map = Records();
				auto it = map.find(a_npc);
				if (it == map.end()) {
					return;
				}
				it->second.forgetAt = bondRecord.forgetAt;
				snapshot = it->second;
			}

			if (auto markIt = g_marks.find(a_npc); markIt != g_marks.end() && markIt->second.projectedLastSpoke > 0.0f) {
				snapshot.lastSpoke = markIt->second.projectedLastSpoke;
			}

			store::Project(a_npc, snapshot);

			const char* name = actor ? actor->GetDisplayFullName() : nullptr;
			const float forgetHuman = snapshot.forgetAt > 0.0f
				? snapshot.forgetAt - 1.0f
				: snapshot.forgetAt;
			logger::info("Familiarity: {} ({:08X}) now knows the player's name (forgetAt={:.2f} nameSrc={})",
				(name && *name) ? name : "(unnamed)", a_npc, forgetHuman,
				static_cast<int>(snapshot.nameSrc));
		}

		bool ResponseBeginsWithYes(const std::string& a_response)
		{
			const std::size_t begin = a_response.find_first_not_of(" \t\r\n");
			if (begin == std::string::npos || a_response.size() - begin < 3) {
				return false;
			}
			return std::toupper(static_cast<unsigned char>(a_response[begin])) == 'Y' &&
				std::toupper(static_cast<unsigned char>(a_response[begin + 1])) == 'E' &&
				std::toupper(static_cast<unsigned char>(a_response[begin + 2])) == 'S';
		}

		// Game thread only. Sends the chat fallback prompt; its callback runs on
		// SkyrimNet's ThreadPool and posts the result back to the game thread.
		void StartChatAssessment(RE::FormID a_npc, std::uint64_t a_generation,
			std::string a_context)
		{
			if (a_generation != Generation()) {
				return;
			}

			const std::string variant = GetConfig().learning.variant;
			const bool debug = GetConfig().debug;
			skyrimnet::SendCustomPrompt("familiarity_name_learned_chat", variant.c_str(),
				a_context, [a_npc, a_generation, debug](std::string response, int success) {
					const bool learn = success == 1 && ResponseBeginsWithYes(response);
					if (debug) {
						std::string preview = response;
						if (preview.size() > 160) {
							preview.resize(160);
						}
						logger::debug(
							"Familiarity: chat fallback for {:08X} success={} response='{}'",
							a_npc, success, preview);
					}
					if (!learn) {
						return;
					}
					if (auto* tasks = SKSE::GetTaskInterface()) {
						tasks->AddTask([a_npc, a_generation]() {
							if (a_generation != Generation()) {
								return;
							}
							ApplyLearned(a_npc);
						});
					}
				});
		}

		// Game thread only. Resolves a pending assessment: decision model first,
		// then the chat prompt fallback. No lock is held across a bridge call.
		void FirePending(RE::FormID a_npc, std::uint64_t a_token)
		{
			PendingAssessment pending;
			{
				auto it = g_pending.find(a_npc);
				if (it == g_pending.end() || it->second.token != a_token) {
					return;
				}
				pending = std::move(it->second);
				g_pending.erase(it);
			}

			if (pending.generation != Generation()) {
				return;
			}

			nlohmann::json ctx;
			ctx["npcFormId"] = static_cast<std::uint64_t>(a_npc);
			ctx["playerFormId"] = static_cast<std::uint64_t>(kPlayerFormId);
			ctx["transcript"] = pending.lines;

			std::string playerFull;
			if (auto* player = RE::PlayerCharacter::GetSingleton()) {
				const char* name = player->GetName();
				if (!name || !*name) {
					name = player->GetDisplayFullName();
				}
				if (name) {
					playerFull = name;
				}
			}
			std::string playerFirst;
			const auto space = playerFull.find(' ');
			if (space != std::string::npos) {
				playerFirst = playerFull.substr(0, space);
			}
			ctx["playerFirstName"] = playerFirst;

			// Game-codepage names can be invalid UTF-8; substitute rather than
			// throw out of FirePending (mirror.cpp uses the same handler).
			const std::string context = ctx.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);

			const auto& cfg = GetConfig();
			const std::uint64_t generation = pending.generation;
			const bool chatFallback = cfg.learning.chatFallback;

			if (cfg.debug) {
				logger::debug("Familiarity: question dispatch npc={:08X} transcriptLines={} mode={}",
					a_npc, pending.lines.size(),
					cfg.learning.useDecisionModel ? "decision" : "chat");
			}

			if (!cfg.learning.useDecisionModel) {
				StartChatAssessment(a_npc, generation, context);
				return;
			}

			const bool queued = skyrimnet::SendCustomDecision("familiarity/name_learned",
				context,
				[a_npc, generation, context, chatFallback, debug = cfg.debug](std::string answer,
					std::string resultJson, int success) {
					bool learn = false;
					bool wantFallback = false;
					std::string code;

					const nlohmann::json result =
						nlohmann::json::parse(resultJson, nullptr, false);
					if (!result.is_discarded() && result.is_object()) {
						const auto errorIt = result.find("error");
						if (errorIt != result.end() && errorIt->is_string()) {
							code = errorIt->get<std::string>();
						}
					}

					if (success == 1) {
						learn = answer == "true";
					} else if (code == "no_decisions_route" && chatFallback) {
						wantFallback = true;
					}

					if (debug) {
						logger::debug(
							"Familiarity: decision for {:08X} success={} answer='{}' error='{}'",
							a_npc, success, answer, code);
					}

					if (learn) {
						if (auto* tasks = SKSE::GetTaskInterface()) {
							tasks->AddTask([a_npc, generation]() {
								if (generation != Generation()) {
									return;
								}
								ApplyLearned(a_npc);
							});
						}
					} else if (wantFallback) {
						if (auto* tasks = SKSE::GetTaskInterface()) {
							tasks->AddTask([a_npc, generation, context]() {
								if (generation != Generation()) {
									return;
								}
								StartChatAssessment(a_npc, generation, context);
							});
						}
					}
				});

			if (!queued) {
				logger::warn(
					"Familiarity: decision call for {:08X} could not be queued (chat fallback {})",
					a_npc, chatFallback ? "used" : "not used");
				if (chatFallback) {
					StartChatAssessment(a_npc, generation, context);
				}
			}
		}

		// Game thread only. Stores a pending assessment, first firing any assessment
		// already waiting for this NPC so its earlier transcript is not dropped.
		void StorePending(RE::FormID a_npc, PendingAssessment a_pending)
		{
			const auto it = g_pending.find(a_npc);
			if (it != g_pending.end()) {
				FirePending(a_npc, it->second.token);
			}
			g_pending[a_npc] = std::move(a_pending);
		}

		// Game thread only. Runs after history.flushAfterSeconds of silence on the
		// latest accepted line for this NPC: releases the frozen projection so the
		// prompt shows the real lastSpoke again instead of the previous
		// conversation's value. A newer line's token supersedes an older timer.
		void FinalizeConversation(RE::FormID a_npc, std::uint64_t a_token)
		{
			const auto tokenIt = g_lineToken.find(a_npc);
			if (tokenIt == g_lineToken.end() || tokenIt->second != a_token) {
				return;   // a newer line arrived; that line's own timer will finalize
			}
			Record snapshot;
			{
				std::lock_guard lock(RecordsMutex());
				const auto it = Records().find(a_npc);
				if (it == Records().end()) {
					return;
				}
				snapshot = it->second;
				const auto mark = g_marks.find(a_npc);
				if (mark != g_marks.end()) {
					mark->second.projectedLastSpoke = 0.0f;
				}
			}
			store::Project(a_npc, snapshot);
			if (GetConfig().debug) {
				logger::debug("Familiarity: conversation finalized for {:08X}, projected lastSpoke {:.2f}",
					a_npc, snapshot.lastSpoke > 0.0f ? snapshot.lastSpoke - 1.0f : 0.0f);
			}
		}

		// Game thread only. Clears runtime state on a save load (a Generation()
		// bump) and refreshes the cached player name. Safe to call repeatedly; the
		// name refresh runs whenever state was reset or names were never ready.
		void SyncGeneration()
		{
			const std::uint64_t generation = Generation();
			const bool generationChanged = generation != g_seenGeneration;
			if (!generationChanged && g_namesReady) {
				return;
			}
			g_seenGeneration = generation;
			g_namesReady = true;
			if (generationChanged) {
				g_marks.clear();
				g_dedupe.clear();
				g_ring.clear();
				g_lastAssessDays.clear();
				g_lastGlobalAssessDays = -1.0f;
				g_lastIntroDays.clear();
				g_lastGlobalIntroDays = -1.0f;
				g_assessmentsThisConversation.clear();
				g_pending.clear();
				g_reunionNotifiedFor.clear();
				g_lineToken.clear();
				g_playerSpoke.clear();
				g_pendingPlayerLine = PendingPlayerLine{};
				g_lastPartner = 0;
				g_lastTimelineState = -1;
				bond::Reset();
			}
			names::RefreshPlayerName();
		}

		class MenuSink final : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(
				const RE::MenuOpenCloseEvent* a_event,
				RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
			{
				if (!a_event || !GetConfig().enabled) {
					return RE::BSEventNotifyControl::kContinue;
				}

				const char* menuName = a_event->menuName.c_str();
				if (!menuName || std::string_view(menuName) != "Dialogue Menu") {
					return RE::BSEventNotifyControl::kContinue;
				}

				SyncGeneration();

				if (a_event->opening) {
					OnDialogueOpen();
				} else {
					store::FlushDirty();
					// Resolve any assessment still waiting on its quiet timer.
					std::vector<std::pair<RE::FormID, std::uint64_t>> fire;
					fire.reserve(g_pending.size());
					for (const auto& [npc, assessment] : g_pending) {
						fire.emplace_back(npc, assessment.token);
					}
					for (const auto& [npc, token] : fire) {
						FirePending(npc, token);
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}

		private:
			static void OnDialogueOpen()
			{
				metrics::Scope metricsScope("menu open", 0.5);

				auto* manager = RE::MenuTopicManager::GetSingleton();
				if (!manager) {
					return;
				}

				// Copy the handle before resolving: a non-const get() clears the
				// handle, and this one belongs to the game's dialogue state.
				const RE::ObjectRefHandle handle = manager->speaker;
				auto pointer = handle.get();
				RE::TESObjectREFR* refr = pointer.get();
				RE::Actor* actor = refr ? refr->As<RE::Actor>() : nullptr;
				if (!actor) {
					return;
				}
				if (IsSkipped(actor)) {
					const RE::FormID skippedId = actor->GetFormID();
					{
						std::lock_guard lock(RecordsMutex());
						Records().erase(skippedId);
						g_marks.erase(skippedId);
					}
					store::Clear(skippedId);
					return;
				}
				if (!IsTrackableActor(actor)) {
					return;
				}

				const RE::FormID id = actor->GetFormID();

				// Fire a reunion notice before the first line if this NPC has a
				// stored lastSpoke from an earlier conversation. Read-only: never
				// creates a record just for the notice.
				float prevLastSpoke = 0.0f;
				float reunionNowDays = 0.0f;
				{
					std::lock_guard lock(RecordsMutex());
					const auto it = Records().find(id);
					if (it != Records().end() && it->second.lastSpoke > 0.0f) {
						prevLastSpoke = it->second.lastSpoke;
						reunionNowDays = NowDays();
					}
				}
				if (prevLastSpoke > 0.0f) {
					NotifyReunion(actor, prevLastSpoke, reunionNowDays);
				}

				if (!EnsureCapacity(id)) {
					return;
				}

				Record snapshot;
				bool needPlace = false;
				{
					std::lock_guard lock(RecordsMutex());
					auto& record = GetOrCreate(id);
					if (record.lines == 0 && record.firstMet <= 0.0f) {
						record.firstMet = NowDays() + 1.0f;
					}
					rules::Evaluate(actor, record);
					needPlace = record.metPlace.empty() && GetConfig().place.enabled;
					snapshot = record;
				}

				if (needPlace) {
					const std::string place = CapturePlace();
					if (!place.empty()) {
						std::lock_guard lock(RecordsMutex());
						auto it = Records().find(id);
						if (it != Records().end() && it->second.metPlace.empty()) {
							it->second.metPlace = place;
							snapshot.metPlace = place;
						}
					}
				}

				store::Project(id, snapshot);
			}
		};

		// Game thread only. Handles an NPC-to-NPC line that names the player: the
		// listener (a_line.target) may learn the name when the speaker is a
		// follower or already knows it, and the same decision model judges the
		// case. Keeps its own per-NPC and global introduction budgets, separate
		// from player-driven learning.
		void HandleThirdParty(const PendingLine& a_line)
		{
			const auto& cfg = GetConfig();
			if (!cfg.learning.enabled || !cfg.learning.learnFromOthers) {
				return;
			}
			if (a_line.type == "dialogue_background") {
				return;
			}
			if (a_line.origin == 0 || a_line.target == 0 ||
				a_line.target == kPlayerFormId || a_line.origin == kPlayerFormId ||
				a_line.origin == a_line.target) {
				if (cfg.debug) {
					logger::debug("Familiarity: third-party line ignored (origin={:08X} target={:08X})",
						a_line.origin, a_line.target);
				}
				return;
			}

			if (!names::MentionsPlayerSafe(a_line.text)) {
				return;
			}

			auto* speaker = RE::TESForm::LookupByID<RE::Actor>(a_line.origin);
			auto* target = RE::TESForm::LookupByID<RE::Actor>(a_line.target);
			if (!speaker || !target) {
				return;
			}
			if (!IsTrackableActor(target)) {   // includes the skip list
				return;
			}

			const float nowDays = NowDays();
			const float nowRaw = nowDays + 1.0f;

			// The speaker must demonstrably know the name, or be a follower.
			bool speakerKnows = false;
			{
				std::lock_guard lock(RecordsMutex());
				const auto it = Records().find(a_line.origin);
				if (it != Records().end()) {
					const auto& r = it->second;
					speakerKnows = r.nameKnown != 0 &&
						(r.forgetAt == 0.0f ||
							(r.forgetAt > 0.0f && nowRaw < r.forgetAt));
				}
			}
			const bool speakerIsFollower = IsFollower(speaker);
			if (!speakerKnows && !speakerIsFollower) {
				if (cfg.debug) {
					logger::debug("Familiarity: third-party line ignored - speaker={:08X} neither knows the name nor follows the player",
						a_line.origin);
				}
				return;
			}

			// The target must not already know the name (including after a fade).
			bool targetKnows = false;
			{
				std::lock_guard lock(RecordsMutex());
				const auto it = Records().find(a_line.target);
				if (it != Records().end()) {
					const auto& r = it->second;
					targetKnows = r.nameKnown != 0 &&
						(r.forgetAt == 0.0f ||
							(r.forgetAt > 0.0f && nowRaw < r.forgetAt));
				}
			}
			if (targetKnows) {
				if (cfg.debug) {
					logger::debug("Familiarity: target={:08X} already knows the name", a_line.target);
				}
				return;
			}

			// Cooldowns: a separate per-NPC and global budget for introductions,
			// so an introduction cannot block the player's own assessment.
			const float cooldownDays =
				static_cast<float>(cfg.learning.cooldownGameMinutes) / 1440.0f;
			const float globalCooldownDays =
				static_cast<float>(cfg.learning.globalCooldownGameMinutes) / 1440.0f;
			const auto lastIt = g_lastIntroDays.find(a_line.target);
			if (lastIt != g_lastIntroDays.end() && nowDays - lastIt->second < cooldownDays) {
				if (cfg.debug) {
					logger::debug("Familiarity: third-party introduction to {:08X} refused - only {:.2f} days since the last one",
						a_line.target, nowDays - lastIt->second);
				}
				return;
			}
			if (g_lastGlobalIntroDays >= 0.0f &&
				nowDays - g_lastGlobalIntroDays < globalCooldownDays) {
				if (cfg.debug) {
					logger::debug("Familiarity: third-party introduction refused by global cooldown - only {:.2f} days since the last one",
						nowDays - g_lastGlobalIntroDays);
				}
				return;
			}
			if (!EnsureCapacity(a_line.target)) {
				if (cfg.debug) {
					logger::debug("Familiarity: third-party introduction to {:08X} refused - tracked actor cap reached and every record is pinned", a_line.target);
				}
				return;
			}

			// A record with no meeting: firstMet stays 0, lines and conversations stay 0.
			{
				std::lock_guard lock(RecordsMutex());
				GetOrCreate(a_line.target);
			}

			// Only a granted introduction consumes the per-target and global
			// cooldown; a refused one (cap reached, every record pinned) must not.
			g_lastIntroDays[a_line.target] = nowDays;
			g_lastGlobalIntroDays = nowDays;

			const char* speakerName = speaker->GetDisplayFullName();
			const std::string label = (speakerName && *speakerName) ? speakerName : "Someone";

			PendingAssessment pending;
			pending.npc = a_line.target;
			pending.token = g_nextToken.fetch_add(1, std::memory_order_relaxed);
			pending.generation = Generation();
			pending.linesAfter = 0;
			pending.lines = BuildTranscript(a_line.target, cfg.learning.windowBefore);

			const std::string trigger = label + ": " + a_line.text;
			if (pending.lines.empty() || pending.lines.back() != trigger) {
				pending.lines.push_back(trigger);
			}

			const RE::FormID targetId = a_line.target;
			const std::uint64_t token = pending.token;
			StorePending(targetId, std::move(pending));
			FirePending(targetId, token);

			if (cfg.debug) {
				logger::debug("Familiarity: third-party introduction speaker={:08X} target={:08X} text='{}'",
					a_line.origin, a_line.target, a_line.text);
			}
		}

		MenuSink g_menuSink;
	}

	void RegisterSkyrimNetCallbacks()
	{
		static const char* kTypes[] = {
			"dialogue",
			"dialogue_npc",
			"dialogue_npc_telepathy",
			"dialogue_player",
			"dialogue_player_telepathy",
			"dialogue_player_text",
			"dialogue_player_stt"
		};

		g_learnFromOthers.store(GetConfig().learning.learnFromOthers, std::memory_order_relaxed);

		for (const char* type : kTypes) {
			const std::uint64_t id = skyrimnet::RegisterEventCallback(type, &OnSkyrimNetEvent);
			if (id == 0) {
				logger::warn("Familiarity: SkyrimNet event '{}' returned a zero callback id", type);
			}
		}
	}

	void RegisterMenuSink()
	{
		if (auto* ui = RE::UI::GetSingleton()) {
			ui->AddEventSink(&g_menuSink);
			logger::info("Familiarity: dialogue menu sink registered");
		} else {
			logger::warn("Familiarity: UI singleton unavailable - menu sink not registered");
		}
	}

	void Drain()
	{
		const auto t0 = metrics::Now();
		auto logDrain = [&t0](std::size_t a_count) {
			const double ms = metrics::Ms(t0);
			if (ms >= 1.0) {
				metrics::Log("Drain", ms, ("lines=" + std::to_string(a_count)).c_str());
			}
		};

		g_taskPending.store(false, std::memory_order_release);

		// Re-read the SkyrimNet settings page (throttled) so a dashboard change
		// applies without a reload, even on a Drain that carries no lines.
		const bool dashboardChanged = config::ApplyDashboardOverrides();
		if (dashboardChanged) {
			store::ProjectConfig();
		}
		g_learnFromOthers.store(GetConfig().learning.learnFromOthers, std::memory_order_relaxed);

		SyncGeneration();

		// SkyrimNet runs a keep/clear timeline check after a save load; state 3
		// means every future event, memory and diary entry was deleted. On the
		// transition into 3, clear learned-name state and re-project. External
		// name grants (nameSrc) and pinned records are kept.
		{
			const int timelineState = skyrimnet::TimelineState();
			if (timelineState == 3 && g_lastTimelineState != 3) {
				if (!GetConfig().enabled) {
					logger::debug("Familiarity: SkyrimNet timeline cleared while disabled - keeping names");
				} else if (GetConfig().forgetting.resetOnTimelineClear) {
					logger::debug("Familiarity: SkyrimNet timeline cleared - resetting names learned after the loaded save (saved names, external grants and pinned records are kept)");
					bond::OnTimelineCleared();
					if (auto* tasks = SKSE::GetTaskInterface()) {
						tasks->AddTask([]() { store::ProjectAll(); });
					}
					// A timeline clear starts a new epoch: invalidate pending and
					// in-flight assessments, the ring, cooldowns and conversation
					// bookkeeping so a pre-clear assessment cannot re-learn a name.
					BumpGeneration();
					SyncGeneration();
				} else {
					logger::debug("Familiarity: SkyrimNet timeline cleared - resetOnTimelineClear is off, keeping names");
				}
			}
			g_lastTimelineState = timelineState;
		}

		std::vector<PendingLine> lines;
		{
			std::lock_guard lock(g_queueMutex);
			lines.swap(g_queue);
		}
		if (lines.empty()) {
			logDrain(0);
			return;
		}
		if (!GetConfig().enabled) {
			logDrain(lines.size());
			return;
		}

		const auto& cfg = GetConfig();

		const auto nowReal = std::chrono::steady_clock::now();
		const float nowDays = NowDays();

		const std::size_t ringCap = static_cast<std::size_t>(
			std::max<int>(4, std::max<int>(0, cfg.learning.windowBefore) + 2));

		// Expand any untargeted player line (dialogue_player_text / stt where
		// targetActorFormId arrived as 0 before target selection) once we can bind
		// it to the open Dialogue Menu speaker or the next NPC who replies to the
		// player within 30 seconds.
		std::vector<PendingLine> resolvedLines;
		resolvedLines.reserve(lines.size() + 1);
		for (auto& rawLine : lines) {
			if (rawLine.origin == kPlayerFormId && rawLine.target == 0) {
				RE::FormID fallbackPartner = 0;
				if (auto* mgr = RE::MenuTopicManager::GetSingleton(); mgr && mgr->menuOpen) {
					const RE::ObjectRefHandle handle = mgr->speaker;
					if (auto ptr = handle.get()) {
						if (auto* speakerActor = ptr->As<RE::Actor>(); IsTrackableActor(speakerActor)) {
							fallbackPartner = speakerActor->GetFormID();
						}
					}
				}
				if (fallbackPartner != 0) {
					rawLine.target = fallbackPartner;
					resolvedLines.push_back(std::move(rawLine));
				} else {
					g_pendingPlayerLine = PendingPlayerLine{ rawLine.text, nowReal };
				}
				continue;
			}

			if (rawLine.origin == kPlayerFormId && rawLine.target != 0) {
				if (!g_pendingPlayerLine.text.empty() && g_pendingPlayerLine.text == rawLine.text) {
					g_pendingPlayerLine = PendingPlayerLine{};
				}
				resolvedLines.push_back(std::move(rawLine));
				continue;
			}

			if (rawLine.target == kPlayerFormId && rawLine.origin != 0 &&
				rawLine.origin != kPlayerFormId) {
				if (!g_pendingPlayerLine.text.empty()) {
					if (nowReal - g_pendingPlayerLine.real <= std::chrono::seconds(30)) {
						resolvedLines.push_back(PendingLine{
							"dialogue_player",
							kPlayerFormId,
							rawLine.origin,
							std::move(g_pendingPlayerLine.text)
						});
					}
					g_pendingPlayerLine = PendingPlayerLine{};
				}
			}
			resolvedLines.push_back(std::move(rawLine));
		}

		for (const auto& line : resolvedLines) {
			if (line.origin != kPlayerFormId && line.target != kPlayerFormId) {
				if (cfg.debug) {
					logger::debug("Familiarity: third-party line origin={:08X} target={:08X} type='{}' text='{}'",
						line.origin, line.target, line.type, line.text);
				}
				if (!IsDuplicate(line.origin, line.target, line.text, nowReal)) {
					if (line.origin != line.target) {
						auto* origin = RE::TESForm::LookupByID<RE::Actor>(line.origin);
						auto* target = RE::TESForm::LookupByID<RE::Actor>(line.target);
						std::string label;
						if (origin) {
							const char* name = origin->GetDisplayFullName();
							if (name && *name) {
								label = name;
							}
						}
						if (label.empty()) {
							label = "Someone";
						}
						if (IsTrackableActor(origin) && NearPlayer(origin)) {
							AppendRing(line.origin, label, line.text, ringCap);
						}
						if (IsTrackableActor(target) && NearPlayer(target)) {
							AppendRing(line.target, label, line.text, ringCap);
						}
					}
					HandleThirdParty(line);
				}
				continue;
			}

			RE::FormID partner = 0;
			if (line.origin == kPlayerFormId) {
				partner = line.target;
			} else if (line.target == kPlayerFormId) {
				partner = line.origin;
			} else {
				continue;
			}
			if (partner == 0 || partner == kPlayerFormId) {
				continue;
			}

			auto* actor = RE::TESForm::LookupByID<RE::Actor>(partner);
			if (!actor) {
				continue;
			}
			if (IsSkipped(actor)) {
				const RE::FormID skippedId = actor->GetFormID();
				{
					std::lock_guard lock(RecordsMutex());
					Records().erase(skippedId);
					g_marks.erase(skippedId);
				}
				store::Clear(skippedId);
				continue;
			}
			if (!IsTrackableActor(actor)) {
				continue;
			}
			const RE::FormID id = actor->GetFormID();

			const bool lineFromPlayer = line.origin == kPlayerFormId;

			if (IsDuplicate(line.origin, id, line.text, nowReal)) {
				continue;
			}

			if (!EnsureCapacity(id)) {
				continue;
			}
			if (g_lastPartner != 0 && g_lastPartner != id) {
				if (auto prevMark = g_marks.find(g_lastPartner); prevMark != g_marks.end()) {
					prevMark->second.projectedLastSpoke = 0.0f;
				}
				store::MarkDirty(g_lastPartner);
			}
			g_lastPartner = id;

			bool projectNow = false;
			bool newConversation = false;
			bool knownNow = false;
			bool wantBond = false;
			bool needPlace = false;
			bool firstLineEver = false;
			bool countsAsSpoken = false;
			float prevLastSpoke = 0.0f;
			float projectedLastSpoke = 0.0f;
			Record bondRecord;
			Record snapshot;
			Record debugSnapshot;
			{
				std::lock_guard lock(RecordsMutex());
				auto& record = GetOrCreate(id);

				firstLineEver = record.lines == 0;
				prevLastSpoke = record.lastSpoke;

				newConversation = firstLineEver;
				auto mark = g_marks.find(id);
				if (!newConversation) {
					if (mark == g_marks.end()) {
						newConversation = true;
					} else {
						const auto realGap = nowReal - mark->second.real;
						const float gameGap = nowDays - mark->second.gameDays;
						if (realGap > kRealConversationGap || gameGap > kGameConversationGapDays) {
							newConversation = true;
						}
					}
				}

				if (newConversation) {
					// Keep the previous conversation's lastSpoke in the prompt
					// projection during a reunion so "It has been X since you last
					// spoke" stays visible throughout the reunion conversation.
					projectedLastSpoke = prevLastSpoke > 0.0f ? prevLastSpoke : (nowDays + 1.0f);
				} else if (mark != g_marks.end() && mark->second.projectedLastSpoke > 0.0f) {
					projectedLastSpoke = mark->second.projectedLastSpoke;
				} else {
					projectedLastSpoke = prevLastSpoke > 0.0f ? prevLastSpoke : (nowDays + 1.0f);
				}
				g_marks[id] = ConversationMark{ nowReal, nowDays, projectedLastSpoke };

				if (newConversation) {
					g_playerSpoke[id] = false;
				}
				const bool playerSpokeBefore = g_playerSpoke[id];
				if (lineFromPlayer) {
					g_playerSpoke[id] = true;
				}
				countsAsSpoken = g_playerSpoke[id];

				if (record.firstMet <= 0.0f) {
					record.firstMet = nowDays + 1.0f;
				}
				// Once the player has spoken in a conversation, its lines and
				// lastSpoke count; NPC chatter before that does not. convos counts
				// the first player line even when an NPC opened the conversation.
				if (countsAsSpoken) {
					if (record.lines < 65535) {
						record.lines++;
					}
					record.lastSpoke = nowDays + 1.0f;
				}
				if (lineFromPlayer && !playerSpokeBefore && record.convos < 65535) {
					record.convos++;
				}

				if (newConversation) {
					// After rules::Evaluate, so a rule-granted name/forgetAt is what
					// bond::Refresh sees. The record is copied out so Refresh runs
					// with no lock held across its memory query.
					rules::Evaluate(actor, record);
					bondRecord = record;
					wantBond = true;
				}

				// "Effectively known": the name was learned and its fade day has not
				// passed yet. After a fade the actor may re-learn it from the player.
				knownNow = record.nameKnown != 0 &&
					(record.forgetAt == 0.0f ||
						(record.forgetAt > 0.0f && nowDays + 1.0f < record.forgetAt));

				needPlace = firstLineEver && record.metPlace.empty() && cfg.place.enabled;

				projectNow = firstLineEver;
				if (newConversation) {
					projectNow = true;
				}
			}

			// A reunion notice only makes sense when a previous conversation exists;
			// its gap is measured from the lastSpoke value before this line updated it.
			if (newConversation && prevLastSpoke > 0.0f) {
				NotifyReunion(actor, prevLastSpoke, nowDays);
			}

			// No RecordsMutex is held across bond::Refresh (a bridge/memory query).
			bool bondChanged = false;
			if (wantBond) {
				bondChanged = bond::Refresh(actor, bondRecord);
				if (bondChanged) {
					projectNow = true;
				}
			}

			// Capture the meeting place outside the record lock (it reads RE state),
			// then fold it into the record before the projection snapshot is taken.
			std::string capturedPlace;
			if (needPlace) {
				capturedPlace = CapturePlace();
			}

			{
				std::lock_guard lock(RecordsMutex());
				auto it = Records().find(id);
				if (it != Records().end()) {
					if (bondChanged) {
						it->second.forgetAt = bondRecord.forgetAt;
					}
					if (!capturedPlace.empty() && it->second.metPlace.empty()) {
						it->second.metPlace = capturedPlace;
					}
					debugSnapshot = it->second;
					if (projectNow) {
						snapshot = it->second;
						snapshot.lastSpoke = countsAsSpoken ? projectedLastSpoke : it->second.lastSpoke;
					}
				}
			}

			if (cfg.debug) {
				const char* partnerName = actor->GetDisplayFullName();
				logger::debug(
					"Familiarity: line type='{}' origin={:08X} target={:08X} partner={:08X} '{}' newConversation={} firstLineEver={} lines={} convos={} firstMet={:.2f} lastSpoke={:.2f} nameKnown={} forgetAt={:.2f} note='{}' metPlace='{}'",
					line.type, line.origin, line.target, id,
					(partnerName && *partnerName) ? partnerName : "(unnamed)",
					newConversation, firstLineEver,
					static_cast<int>(debugSnapshot.lines),
					static_cast<int>(debugSnapshot.convos),
					debugSnapshot.firstMet > 0.0f ? debugSnapshot.firstMet - 1.0f : 0.0f,
					debugSnapshot.lastSpoke > 0.0f ? debugSnapshot.lastSpoke - 1.0f : 0.0f,
					static_cast<int>(debugSnapshot.nameKnown),
					debugSnapshot.forgetAt < 0.0f ? -1.0f
						: (debugSnapshot.forgetAt > 0.0f ? debugSnapshot.forgetAt - 1.0f : 0.0f),
					debugSnapshot.note, debugSnapshot.metPlace);
			}

			if (projectNow) {
				if (cfg.debug) {
					const char* projectName = actor->GetDisplayFullName();
					logger::debug("Familiarity: {} line projected for {} ({:08X})",
						lineFromPlayer ? "Player" : "NPC",
						(projectName && *projectName) ? projectName : "(unnamed)", id);
				}
				store::Project(id, snapshot);
			}

			// Record every accepted line for both roles, then resolve any pending
			// assessment this line belongs to.
			const bool playerSpoke = lineFromPlayer;
			std::string label;
			if (playerSpoke) {
				label = "Player";
			} else {
				const char* npcName = actor->GetDisplayFullName();
				if (npcName && *npcName) {
					label = npcName;
				}
			}

			{
				auto& ring = g_ring[id];
				ring.push_back(RingLine{ label, line.text, std::chrono::steady_clock::now() });
				while (ring.size() > ringCap) {
					ring.pop_front();
				}
			}

			if (newConversation) {
				g_assessmentsThisConversation[id] = 0;
			}

			{
				auto pendingIt = g_pending.find(id);
				if (pendingIt != g_pending.end()) {
					const std::uint64_t token = pendingIt->second.token;
					pendingIt->second.lines.push_back(label + ": " + line.text);
					pendingIt->second.linesAfter += 1;
					if (pendingIt->second.linesAfter >= cfg.learning.windowAfter) {
						FirePending(id, token);
					}
				}
			}

			// Only a line the player speaks can start learning; an NPC's own line
			// never counts, and one who still effectively knows the name is not
			// reassessed (a faded name may be re-learned). Kept as nested blocks,
			// not early continue, so the conversation flush timer below runs for
			// every accepted line.
			const bool canLearn = playerSpoke && cfg.learning.enabled && !knownNow &&
				names::MentionsPlayer(line.text);
			if (canLearn) {
				const float cooldownDays =
					static_cast<float>(cfg.learning.cooldownGameMinutes) / 1440.0f;
				const float globalCooldownDays =
					static_cast<float>(cfg.learning.globalCooldownGameMinutes) / 1440.0f;

				bool allowed = true;
				const auto lastIt = g_lastAssessDays.find(id);
				if (lastIt != g_lastAssessDays.end() && nowDays - lastIt->second < cooldownDays) {
					allowed = false;
				}
				if (allowed && g_lastGlobalAssessDays >= 0.0f &&
					nowDays - g_lastGlobalAssessDays < globalCooldownDays) {
					allowed = false;
				}
				if (allowed && g_assessmentsThisConversation[id] >= cfg.learning.maxPerConversation) {
					allowed = false;
				}

				if (allowed) {
					g_lastAssessDays[id] = nowDays;
					g_lastGlobalAssessDays = nowDays;
					g_assessmentsThisConversation[id] += 1;

					if (!cfg.learning.verifyWithLLM) {
						ApplyLearned(id);
					} else {
						PendingAssessment assessment;
						assessment.npc = id;
						assessment.token = g_nextToken.fetch_add(1, std::memory_order_relaxed);
						assessment.generation = Generation();
						assessment.linesAfter = 0;
						assessment.lines = BuildTranscript(id, cfg.learning.windowBefore);

						const RE::FormID npc = id;
						const std::uint64_t token = assessment.token;
						StorePending(id, std::move(assessment));

						const int quiet = std::max<int>(1, cfg.learning.quietSeconds);
						try {
							std::thread([npc, token, quiet]() {
								std::this_thread::sleep_for(std::chrono::seconds(quiet));
								if (auto* tasks = SKSE::GetTaskInterface()) {
									tasks->AddTask([npc, token]() { FirePending(npc, token); });
								}
							}).detach();
						} catch (const std::exception& e) {
							logger::warn("Familiarity: could not start quiet timer: {}", e.what());
						}
					}
				}
			}

			// (Re)start the conversation flush timer. After history.flushAfterSeconds
			// of silence, FinalizeConversation releases the frozen lastSpoke
			// projection, unless a newer line has superseded this token. Every
			// accepted line bumps the token, so only the last line's timer fires.
			const std::uint64_t flushToken = ++g_lineToken[id];
			const int flushSeconds = std::max<int>(10, cfg.history.flushAfterSeconds);
			try {
				std::thread([id, flushToken, flushSeconds]() {
					std::this_thread::sleep_for(std::chrono::seconds(flushSeconds));
					if (auto* tasks = SKSE::GetTaskInterface()) {
						tasks->AddTask([id, flushToken]() { FinalizeConversation(id, flushToken); });
					}
				}).detach();
			} catch (const std::exception& e) {
				logger::warn("Familiarity: could not start conversation flush timer: {}", e.what());
			}
		}

		store::FlushDirty();
		logDrain(lines.size());
	}
}
