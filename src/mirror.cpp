#include "mirror.h"

#include "config.h"
#include "metrics.h"
#include "skyrimnet_bridge.h"
#include "state.h"
#include "store.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <exception>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace fam::mirror
{
	namespace
	{
		// One writer at a time. A save that arrives while a write is in flight
		// skips rather than blocking the game thread.
		std::atomic<bool> g_writing{ false };
		std::mutex        g_writeMutex;

		// Set once per run of consecutive export skips caused by an unreadable
		// existing mirror, so a broken hand edit does not spam the log on every
		// save. Reset when an export is allowed through again.
		std::atomic<bool> g_guardWarned{ false };

		// Type-checked boolean read: accepts a real bool, a true/false-ish string
		// ("true", "1", "yes", "on") or a nonzero number, so a hand edit cannot
		// throw the way a typed convenience read does.
		bool JsonBool(const nlohmann::json& a_object, const char* a_key, bool a_default)
		{
			const auto it = a_object.find(a_key);
			if (it == a_object.end()) {
				return a_default;
			}
			if (it->is_boolean()) {
				return it->get<bool>();
			}
			if (it->is_string()) {
				std::string v = it->get<std::string>();
				for (auto& c : v) {
					c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
				}
				return v == "true" || v == "1" || v == "yes" || v == "on";
			}
			if (it->is_number()) {
				return it->get<double>() != 0.0;
			}
			return a_default;
		}

		bool IEquals(const std::string& a, const std::string& b)
		{
			if (a.size() != b.size()) {
				return false;
			}
			for (std::size_t i = 0; i < a.size(); ++i) {
				if (std::tolower(static_cast<unsigned char>(a[i])) !=
					std::tolower(static_cast<unsigned char>(b[i]))) {
					return false;
				}
			}
			return true;
		}

		// Case-insensitive import flag detection shared by the export guard and
		// the import path. The documented key is lowercase "import"; a hand edit
		// may capitalize it. True when any such key is truthy.
		bool ImportRequested(const nlohmann::json& a_object, std::string* a_keyOut = nullptr)
		{
			if (JsonBool(a_object, "import", false)) {
				if (a_keyOut) {
					*a_keyOut = "import";
				}
				return true;
			}
			for (const auto& item : a_object.items()) {
				if (item.key() == "import" || !IEquals(item.key(), "import")) {
					continue;
				}
				if (JsonBool(a_object, item.key().c_str(), false)) {
					if (a_keyOut) {
						*a_keyOut = item.key();
					}
					return true;
				}
			}
			return false;
		}

		std::string IsoNowUtc()
		{
			const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
			std::tm tm{};
			gmtime_s(&tm, &now);
			char buffer[32]{};
			std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &tm);
			return std::string(buffer);
		}

		// Best effort: the plugin that defines the form, or empty when the API
		// cannot supply it.
		std::string FormPlugin(RE::FormID a_formId)
		{
			auto* form = RE::TESForm::LookupByID(a_formId);
			if (!form) {
				return {};
			}
			if (auto* file = form->GetFile(0)) {
				return std::string(file->GetFilename());
			}
			return {};
		}

		std::string FormName(RE::FormID a_formId)
		{
			if (auto* actor = RE::TESForm::LookupByID<RE::Actor>(a_formId)) {
				const char* name = actor->GetDisplayFullName();
				if (name && *name) {
					return std::string(name);
				}
			}
			return {};
		}

		std::string HexFormId(RE::FormID a_formId)
		{
			char buffer[16]{};
			std::snprintf(buffer, sizeof(buffer), "%08X", static_cast<unsigned>(a_formId));
			return std::string(buffer);
		}

		// Truncates a UTF-8 string to at most a_max bytes without splitting a
		// multi-byte sequence: if the first excluded byte is a continuation byte,
		// back up to the start of the character it belongs to and cut there.
		std::string TruncateUtf8(std::string a_text, std::size_t a_max)
		{
			if (a_text.size() <= a_max) {
				return a_text;
			}
			std::size_t cut = a_max;
			while (cut > 0 && (static_cast<unsigned char>(a_text[cut]) & 0xC0) == 0x80) {
				--cut;
			}
			a_text.resize(cut);
			return a_text;
		}

		// Parses a hexadecimal FormID. Requires the whole string to be consumed
		// and the value to fit in 32 bits, so a hand edit with trailing junk or a
		// value that overflows is rejected rather than silently truncated.
		bool ParseHex(const std::string& a_text, RE::FormID& a_out)
		{
			if (a_text.empty()) {
				return false;
			}
			try {
				std::size_t pos = 0;
				const unsigned long value = std::stoul(a_text, &pos, 16);
				if (pos != a_text.size() || value > 0xFFFFFFFFul) {
					return false;
				}
				a_out = static_cast<RE::FormID>(value);
				return true;
			} catch (...) {
				return false;
			}
		}

		// Writes a payload to a temp file then renames it over the destination, so
		// a crash mid-write leaves the previous mirror intact rather than a
		// truncated file. The caller holds g_writeMutex.
		bool WriteFileAtomic(const std::filesystem::path& a_path, const std::string& a_payload)
		{
			std::error_code ec;
			std::filesystem::create_directories(a_path.parent_path(), ec);
			std::filesystem::path tmp = a_path;
			tmp += ".tmp";
			{
				std::ofstream file(tmp, std::ios::binary | std::ios::trunc);
				if (!file.is_open()) {
					logger::warn("Familiarity mirror: failed to open '{}'", tmp.string());
					return false;
				}
				file.write(a_payload.data(), static_cast<std::streamsize>(a_payload.size()));
				file.flush();
				if (!file) {
					logger::warn("Familiarity mirror: failed writing '{}'", tmp.string());
					return false;
				}
			}
			std::filesystem::rename(tmp, a_path, ec);
			if (ec) {
				logger::warn("Familiarity mirror: failed to replace '{}': {}", a_path.string(), ec.message());
				std::error_code removeEc;
				std::filesystem::remove(tmp, removeEc);
				return false;
			}
			return true;
		}

		// Writes the payload to path on a detached worker thread. Returns false
		// when another write is already in flight; the caller's write is skipped
		// rather than blocking the game thread.
		bool WriteAsync(std::string a_payload, std::filesystem::path a_path)
		{
			bool expected = false;
			if (!g_writing.compare_exchange_strong(expected, true)) {
				logger::warn("Familiarity mirror: write skipped, a previous write is still in flight");
				return false;
			}

			try {
				std::thread([payload = std::move(a_payload), path = std::move(a_path)]() mutable {
					try {
						const auto writeStart = metrics::Now();
						{
							std::lock_guard lock(g_writeMutex);
							WriteFileAtomic(path, payload);
						}
						metrics::Log("mirror write", metrics::Ms(writeStart));
					} catch (const std::exception& e) {
						logger::warn("Familiarity mirror: writer thread failed: {}", e.what());
					} catch (...) {
						logger::warn("Familiarity mirror: writer thread failed with unknown exception");
					}
					// Always release the in-flight flag, even on failure, so a later
					// write cannot be skipped forever.
					g_writing.store(false, std::memory_order_release);
				}).detach();
			} catch (const std::exception& e) {
				g_writing.store(false, std::memory_order_release);
				logger::warn("Familiarity mirror: failed to start writer thread: {}", e.what());
				return false;
			}
			return true;
		}
	}

	void Export()
	{
		try {
			const auto t0 = metrics::Now();

			const std::string saveId = skyrimnet::SaveUniqueID();
			if (saveId.empty()) {
				logger::warn("Familiarity mirror: save unique ID unavailable - mirror not written");
				return;
			}
			std::filesystem::path path =
				std::filesystem::path("Data") / "SKSE" / "Plugins" / "Familiarity" / "data" / (saveId + ".json");

			// Pending-import guard: a user's edited mirror waiting to be imported must
			// not be overwritten by a save that happens before they load it. An
			// unreadable existing file is treated the same way (skip, warn once) so a
			// broken hand edit is never silently clobbered.
			std::error_code existsEc;
			const bool fileExists = std::filesystem::exists(path, existsEc);
			if (fileExists) {
				std::ifstream existing(path, std::ios::binary);
				if (!existing.is_open()) {
					if (!g_guardWarned.exchange(true)) {
						logger::warn("Familiarity mirror: '{}' is unreadable - export skipped; fix or delete it to resume mirror exports", path.string());
					}
					return;
				}
				nlohmann::json current;
				try {
					current = nlohmann::json::parse(existing);
				} catch (const nlohmann::json::exception& e) {
					if (!g_guardWarned.exchange(true)) {
						logger::warn("Familiarity mirror: '{}' is unreadable: {} - export skipped; fix or delete it to resume mirror exports", path.string(), e.what());
					}
					return;
				}
				if (!current.is_object()) {
					if (!g_guardWarned.exchange(true)) {
						logger::warn("Familiarity mirror: '{}' is unreadable - export skipped; fix or delete it to resume mirror exports", path.string());
					}
					return;
				}
				if (ImportRequested(current)) {
					logger::info("Familiarity mirror: export skipped - a pending import exists in '{}'", path.string());
					return;
				}
			}
			g_guardWarned.store(false);

			// Snapshot under the lock, then build the payload outside it.
			std::vector<std::pair<RE::FormID, Record>> snapshot;
			{
				std::lock_guard lock(RecordsMutex());
				const auto& map = Records();
				snapshot.reserve(map.size());
				for (const auto& [id, record] : map) {
					snapshot.emplace_back(id, record);
				}
			}

			nlohmann::json out;
			out["version"] = 2;
			out["dateEncoding"] = "gameDaysPassed+1";
			out["dayOffset"] = 1;
			out["import"] = false;
			out["saveUniqueId"] = saveId;
			out["exportedAt"] = IsoNowUtc();
			auto& recordsJson = out["records"] = nlohmann::json::object();

			for (const auto& [id, record] : snapshot) {
				nlohmann::json entry;
				entry["name"] = FormName(id);

				const std::string plugin = FormPlugin(id);
				if (!plugin.empty()) {
					entry["plugin"] = plugin;
					const RE::FormID localMask = ((id >> 24) == 0xFEu) ? 0x00000FFFu : 0x00FFFFFFu;
					entry["localId"] = HexFormId(static_cast<RE::FormID>(id & localMask));
				}

				// Raw stored values, the same encoding store::Project writes: a positive
				// date is GameDaysPassed + 1 (see the top-level "dayOffset"), 0 is unset
				// and -1 means the name is unknown. A day-0 meeting (stored 1) survives.
				entry["firstMet"] = record.firstMet;
				entry["lastSpoke"] = record.lastSpoke;
				entry["forgetAt"] = record.forgetAt;
				entry["lines"] = record.lines;
				entry["convos"] = record.convos;
				entry["nameKnown"] = record.nameKnown;
				entry["nameSrc"] = record.nameSrc;
				entry["pinned"] = record.pinned;
				entry["note"] = record.note;
				entry["metPlace"] = record.metPlace;

				recordsJson[HexFormId(id)] = std::move(entry);
			}

			// Replace invalid UTF-8 (game-codepage names, non-English cells) with
			// U+FFFD instead of throwing.
			const std::string payload =
				out.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);

			metrics::Log("mirror build", metrics::Ms(t0), ("records=" + std::to_string(snapshot.size())).c_str());

			WriteAsync(std::move(payload), std::move(path));
		} catch (const std::exception& e) {
			logger::error("Familiarity mirror: export failed: {}", e.what());
			return;
		} catch (...) {
			logger::error("Familiarity mirror: export failed: unknown exception");
			return;
		}
	}

	void Import()
	{
		// Runs on the game thread from kPostLoadGame. A malformed hand edit must
		// never take the game down: anything escaping here is caught and logged.
		try {
			const std::string saveId = skyrimnet::SaveUniqueID();
			if (saveId.empty()) {
				return;
			}

			const std::filesystem::path path =
				std::filesystem::path("Data") / "SKSE" / "Plugins" / "Familiarity" / "data" / (saveId + ".json");

			nlohmann::json j;
			{
				std::ifstream in(path, std::ios::binary);
				if (!in.is_open()) {
					logger::debug("Familiarity mirror: no mirror file for save '{}'", saveId);
					return;
				}
				try {
					j = nlohmann::json::parse(in);
				} catch (const nlohmann::json::exception& e) {
					logger::warn("Familiarity mirror: could not parse '{}': {} - fix or delete the file to resume mirror exports", path.string(), e.what());
					return;
				}
			}

			if (!j.is_object()) {
				logger::warn("Familiarity mirror: '{}' is not a JSON object; import skipped - fix or delete the file to resume mirror exports", path.string());
				return;
			}

			std::string importKey;
			if (!ImportRequested(j, &importKey)) {
				logger::debug("Familiarity mirror: mirror found for save '{}', no import requested", saveId);
				return;
			}
			if (importKey != "import") {
				logger::info("Familiarity mirror: reading '{}' as the 'import' flag", importKey);
			}

			// A legacy (version 1) mirror stored human game days without the +1
			// offset the current encoding uses. Read the version once and convert
			// dates as they are applied.
			int version = 1;
			if (auto vIt = j.find("version"); vIt != j.end() && vIt->is_number()) {
				version = static_cast<int>(vIt->get<double>());
			}
			// Version 1 was written by two builds: the older one stored human game days,
			// the newer one added "dayOffset": 1 and stored raw values. A raw marker wins
			// over the version, so a hand edit of either file is read the way it was
			// written.
			bool hasRawMarker = false;
			if (auto eIt = j.find("dateEncoding"); eIt != j.end() && eIt->is_string()) {
				hasRawMarker = eIt->get<std::string>() == "gameDaysPassed+1";
			}
			if (!hasRawMarker) {
				if (auto dIt = j.find("dayOffset"); dIt != j.end() && dIt->is_number()) {
					hasRawMarker = dIt->get<double>() == 1.0;
				}
			}
			const bool legacyV1 = version < 2 && !hasRawMarker;
			if (legacyV1) {
				logger::info("Familiarity mirror: importing a version 1 mirror; dates converted from game days");
			} else if (version < 2) {
				logger::info("Familiarity mirror: importing a version 1 mirror with raw day values");
			}

			// The save identity must be a string and must match the current save.
			{
				const auto idIt = j.find("saveUniqueId");
				if (idIt == j.end() || !idIt->is_string()) {
					logger::warn("Familiarity mirror: import skipped - 'saveUniqueId' is missing or not a string in '{}'; fix or delete the file to resume mirror exports", path.string());
					return;
				}
				const std::string fileSaveId = idIt->get<std::string>();
				if (fileSaveId != saveId) {
					logger::warn(
						"Familiarity mirror: import skipped - file is for save '{}', current save is '{}' ('{}'); fix or delete the file to resume mirror exports",
						fileSaveId, saveId, path.string());
					return;
				}
			}

			const auto recordsIt = j.find("records");
			if (recordsIt == j.end() || !recordsIt->is_object()) {
				logger::warn("Familiarity mirror: import skipped - 'records' is missing or not an object in '{}'; fix or delete the file to resume mirror exports", path.string());
				return;
			}

			int imported = 0;
			int skippedUnresolved = 0;
			int skippedMalformed = 0;
			int skippedWrongPlugin = 0;
			int skippedEmpty = 0;
			int entriesWithFieldIssues = 0;
			{
				std::lock_guard lock(RecordsMutex());
				for (const auto& [key, entry] : recordsIt->items()) {
					// One bad entry is logged and skipped; it never aborts
					// the whole import.
					try {
						if (!entry.is_object()) {
							continue;
						}

						std::string label = key;
						if (auto nameIt = entry.find("name"); nameIt != entry.end() && nameIt->is_string()) {
							const std::string entryName = nameIt->get<std::string>();
							if (!entryName.empty()) {
								label += " (" + entryName + ")";
							}
						}

						// Identity pair: plugin + localId must both be strings when
						// present. A present-but-non-string value skips the entry.
						std::string plugin;
						std::string localIdStr;
						{
							const auto pluginIt = entry.find("plugin");
							if (pluginIt != entry.end()) {
								if (!pluginIt->is_string()) {
									logger::debug("Familiarity mirror: record '{}' has a non-string 'plugin'; skipped", label);
									++skippedMalformed;
									continue;
								}
								plugin = pluginIt->get<std::string>();
							}
							const auto localIdIt = entry.find("localId");
							if (localIdIt != entry.end()) {
								if (!localIdIt->is_string()) {
									logger::debug("Familiarity mirror: record '{}' has a non-string 'localId'; skipped", label);
									++skippedMalformed;
									continue;
								}
								localIdStr = localIdIt->get<std::string>();
							}
						}

						static constexpr const char* kKnownFields[] = {
							"name", "plugin", "localId", "firstMet", "lastSpoke", "forgetAt",
							"lines", "convos", "nameKnown", "nameSrc", "pinned", "note", "metPlace",
						};
						static constexpr const char* kNumericFields[] = {
							"firstMet", "lastSpoke", "forgetAt", "lines", "convos",
							"nameKnown", "nameSrc", "pinned",
						};
						std::vector<std::string> issues;
						bool hasApplicableField = false;
						for (const char* fieldName : kNumericFields) {
							if (auto it = entry.find(fieldName); it != entry.end()) {
								if (it->is_number()) {
									hasApplicableField = true;
								} else {
									issues.emplace_back(std::string("'") + fieldName + "' is not a number; ignored");
								}
							}
						}
						for (const char* fieldName : { "note", "metPlace" }) {
							if (auto it = entry.find(fieldName); it != entry.end()) {
								if (it->is_string()) {
									hasApplicableField = true;
								} else {
									issues.emplace_back(std::string("'") + fieldName + "' is not a string; ignored");
								}
							}
						}
						if (auto it = entry.find("name"); it != entry.end() && !it->is_string()) {
							issues.emplace_back("'name' is not a string (informational only)");
						}
						for (const auto& [fieldName, value] : entry.items()) {
							bool known = false;
							for (const char* knownField : kKnownFields) {
								if (fieldName == knownField) {
									known = true;
									break;
								}
							}
							if (!known) {
								issues.emplace_back("unknown field '" + fieldName + "' ignored");
							}
						}
						if (!issues.empty()) {
							std::string joined;
							for (std::size_t i = 0; i < issues.size(); ++i) {
								if (i != 0) {
									joined += "; ";
								}
								joined += issues[i];
							}
							logger::debug("Familiarity mirror: record '{}': {}", label, joined);
							++entriesWithFieldIssues;
						}
						if (!hasApplicableField) {
							logger::debug("Familiarity mirror: record '{}' has no importable fields; skipped", label);
							++skippedEmpty;
							continue;
						}
						const bool havePair = !plugin.empty() && !localIdStr.empty();

						RE::FormID formId = 0;
						bool resolved = false;
						bool resolvedViaPair = false;

						// 1. Prefer the stable plugin + localId pair over the runtime
						//    FormID key, which is only valid for one load order.
						if (havePair) {
							RE::FormID localId = 0;
							if (!ParseHex(localIdStr, localId)) {
								logger::debug("Familiarity mirror: record '{}' has a malformed 'localId'; falling back to the key", label);
							} else if (localId < 0x1000000u) {
								if (auto* dataHandler = RE::TESDataHandler::GetSingleton()) {
									if (auto* actor = dataHandler->LookupForm<RE::Actor>(localId, plugin)) {
										formId = actor->GetFormID();
										resolved = true;
										resolvedViaPair = true;
									}
								}
							}
						}

						// 2. Fall back to the JSON key parsed as a runtime FormID.
						if (!resolved) {
							RE::FormID keyId = 0;
							if (ParseHex(key, keyId) && RE::TESForm::LookupByID<RE::Actor>(keyId) != nullptr) {
								formId = keyId;
								resolved = true;
							}
						}

						if (!resolved) {
							logger::debug("Familiarity mirror: record '{}' did not resolve to a loaded actor; skipped (check the FormID and plugin)", label);
							++skippedUnresolved;
							continue;
						}

						logger::debug("Familiarity mirror: record '{}' resolved via {}", label, resolvedViaPair ? "plugin+localId" : "key");

						// 3. A key-only resolution against a named plugin guards a
						//    wrong load order; the pair already names the defining file.
						//    An empty defining plugin is allowed (debug), only a
						//    non-empty mismatch is a wrong-load-order skip.
						if (!resolvedViaPair && !plugin.empty()) {
							const std::string defining = FormPlugin(formId);
							if (defining.empty()) {
								logger::debug("Familiarity mirror: record '{}' resolved but its defining plugin is unknown; allowed", label);
							} else if (!IEquals(defining, plugin)) {
								logger::debug(
									"Familiarity mirror: record '{}' resolves to '{}' but names plugin '{}'; skipped (wrong load order)",
									label, defining, plugin);
								++skippedWrongPlugin;
								continue;
							}
						}

						auto& record = GetOrCreate(formId);
						const std::uint8_t priorNameKnown = record.nameKnown;
						const float priorForgetAt = record.forgetAt;
						const std::uint8_t priorNameSrc = record.nameSrc;
						const bool hasNameKnown = entry.contains("nameKnown") && entry.at("nameKnown").is_number();
						const bool hasForgetAt = entry.contains("forgetAt") && entry.at("forgetAt").is_number();

						// Only fields the entry names are edited. Dates are raw stored
						// values (GameDaysPassed + 1), matching store::Project; a v1
						// mirror's human game days are converted with the +1 offset.
						std::vector<std::string> applied;
						if (auto it = entry.find("firstMet"); it != entry.end() && it->is_number()) {
							const float v = static_cast<float>(it->get<double>());
							record.firstMet = legacyV1 ? (v > 0.0f ? v + 1.0f : 0.0f) : v;
							applied.emplace_back("firstMet");
						}
						if (auto it = entry.find("lastSpoke"); it != entry.end() && it->is_number()) {
							const float v = static_cast<float>(it->get<double>());
							record.lastSpoke = legacyV1 ? (v > 0.0f ? v + 1.0f : 0.0f) : v;
							applied.emplace_back("lastSpoke");
						}
						if (auto it = entry.find("forgetAt"); it != entry.end() && it->is_number()) {
							const float v = static_cast<float>(it->get<double>());
							record.forgetAt = legacyV1 ? (v > 0.0f ? v + 1.0f : v) : v;
							applied.emplace_back("forgetAt");
						}
						if (auto it = entry.find("lines"); it != entry.end() && it->is_number()) {
							record.lines = static_cast<std::uint16_t>(
								std::clamp(it->get<double>(), 0.0, 65535.0));
							applied.emplace_back("lines");
						}
						if (auto it = entry.find("convos"); it != entry.end() && it->is_number()) {
							record.convos = static_cast<std::uint16_t>(
								std::clamp(it->get<double>(), 0.0, 65535.0));
							applied.emplace_back("convos");
						}
						if (auto it = entry.find("nameKnown"); it != entry.end() && it->is_number()) {
							record.nameKnown = it->get<double>() != 0.0 ? 1 : 0;
							applied.emplace_back("nameKnown");
						}
						if (auto it = entry.find("nameSrc"); it != entry.end() && it->is_number()) {
							record.nameSrc = it->get<double>() != 0.0 ? 1 : 0;
							applied.emplace_back("nameSrc");
						}
						if (auto it = entry.find("pinned"); it != entry.end() && it->is_number()) {
							record.pinned = it->get<double>() != 0.0 ? 1 : 0;
							applied.emplace_back("pinned");
						}
						if (auto it = entry.find("note"); it != entry.end() && it->is_string()) {
							record.note = TruncateUtf8(it->get<std::string>(), 4096);
							applied.emplace_back("note");
						}
						if (auto it = entry.find("metPlace"); it != entry.end() && it->is_string()) {
							record.metPlace = TruncateUtf8(it->get<std::string>(), 120);
							applied.emplace_back("metPlace");
						}

						// The prompt reads "knows the name" from Fam_ForgetNameAt, not
						// Fam_NameKnown, so make the two agree after applying. An
						// explicit nameKnown:0 clears the name; a forgetAt-only edit
						// sets nameKnown; nameSrc forces a known name.
						if (record.nameSrc != 0) {
							record.nameKnown = 1;
							record.forgetAt = 0.0f;
						} else if (hasForgetAt && record.forgetAt < 0.0f) {
							// An explicit numeric -1 means "name unknown", the same sentinel the
							// prompt reads; it wins over an absent/stale nameKnown.
							record.nameKnown = 0;
							record.forgetAt = -1.0f;
						} else if (hasNameKnown && record.nameKnown == 0) {
							record.forgetAt = -1.0f;
						} else if (record.nameKnown != 0 || (hasForgetAt && record.forgetAt >= 0.0f)) {
							record.nameKnown = 1;
							if (record.forgetAt < 0.0f) {
								record.forgetAt = 0.0f;
							}
						}
						if (record.forgetAt < -1.0f) {
							record.forgetAt = -1.0f;
						}

						// A hand edit that turns a name permanently known is an
						// external grant, like a rule grant: mark it so a SkyrimNet
						// timeline clear and capacity pruning keep it. Only when this
						// import changed the name state, so re-importing a canonical
						// file never converts bond or follower names into grants.
						if (priorNameSrc == 0 && record.nameSrc == 0 && record.nameKnown != 0 &&
							record.forgetAt == 0.0f &&
							(record.nameKnown != priorNameKnown || record.forgetAt != priorForgetAt)) {
							record.nameSrc = 1;
							logger::debug(
								"Familiarity mirror: record '{}' now has a permanent name; marked as an external grant (nameSrc=1) so timeline clears keep it",
								label);
						}

						std::string joinedApplied;
						for (std::size_t i = 0; i < applied.size(); ++i) {
							if (i != 0) {
								joinedApplied += ", ";
							}
							joinedApplied += applied[i];
						}
						logger::debug("Familiarity mirror: record '{}' applied [{}]", label, applied.empty() ? "<none>" : joinedApplied);

						++imported;
					} catch (const std::exception& e) {
						logger::warn("Familiarity mirror: record '{}' could not be applied: {}", key, e.what());
					} catch (...) {
						logger::warn("Familiarity mirror: record '{}' could not be applied: unknown error", key);
					}
				}
			}

			// Projection touches the VM, so it runs on the game thread after the
			// lock is released, and only when something was applied.
			if (imported > 0) {
				store::ProjectAll();
			}

			const int skippedTotal = skippedUnresolved + skippedMalformed + skippedWrongPlugin + skippedEmpty;
			logger::info(
				"Familiarity mirror: imported {} record(s) from {} (skipped {} entry(ies), {} entry(ies) with field warnings)",
				imported, path.string(), skippedTotal, entriesWithFieldIssues);
			if (skippedTotal > 0 || entriesWithFieldIssues > 0) {
				if (GetConfig().debug) {
					logger::warn(
						"Familiarity mirror: some edits did not apply; fix the entries logged above, set \"import\": true, and reload to retry");
				} else {
					logger::warn(
						"Familiarity mirror: some edits did not apply; enable debug logging (\"debug\": true in SKSE\\Plugins\\Familiarity\\config.json), set \"import\": true, and reload for details");
				}
			}

			// Clear the flag synchronously: a skipped async write would leave
			// import:true and re-apply stale values on the next load. Build the
			// reset payload before taking the lock, then write atomically.
			std::vector<std::string> importVariants;
			for (const auto& item : j.items()) {
				if (item.key() != "import" && IEquals(item.key(), "import")) {
					importVariants.push_back(item.key());
				}
			}
			for (const auto& key : importVariants) {
				j.erase(key);
			}
			j["import"] = false;
			j["importedAt"] = IsoNowUtc();
			const std::string resetPayload =
				j.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
			{
				std::unique_lock lock(g_writeMutex, std::try_to_lock);
				if (!lock.owns_lock()) {
					logger::warn("Familiarity mirror: could not lock to reset the import flag in '{}'; it stays set and the next load re-applies it idempotently", path.string());
				} else {
					WriteFileAtomic(path, resetPayload);
				}
			}
		} catch (const std::exception& e) {
			logger::error("Familiarity mirror: import failed: {}", e.what());
			return;
		} catch (...) {
			logger::error("Familiarity mirror: import failed: unknown exception");
			return;
		}
	}
}
