#include "config.h"

#include "metrics.h"
#include "names.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <utility>

namespace fam
{
	namespace
	{
		Config g_config;

		bool ReadBool(const nlohmann::json& a_object, const char* a_key, bool& a_out)
		{
			const auto it = a_object.find(a_key);
			if (it != a_object.end() && it->is_boolean()) {
				a_out = it->get<bool>();
				return true;
			}
			return false;
		}

		bool ReadInt(const nlohmann::json& a_object, const char* a_key, int& a_out)
		{
			const auto it = a_object.find(a_key);
			if (it != a_object.end() && it->is_number_integer()) {
				a_out = static_cast<int>(it->get<std::int64_t>());
				return true;
			}
			return false;
		}

		bool ReadFloat(const nlohmann::json& a_object, const char* a_key, float& a_out)
		{
			const auto it = a_object.find(a_key);
			if (it != a_object.end() && it->is_number()) {
				a_out = static_cast<float>(it->get<double>());
				return true;
			}
			return false;
		}

		bool ReadString(const nlohmann::json& a_object, const char* a_key, std::string& a_out)
		{
			const auto it = a_object.find(a_key);
			if (it != a_object.end() && it->is_string()) {
				a_out = it->get<std::string>();
				return true;
			}
			return false;
		}

		void ReadStringArray(const nlohmann::json& a_object, const char* a_key,
			std::vector<std::string>& a_out)
		{
			const auto it = a_object.find(a_key);
			if (it == a_object.end() || !it->is_array()) {
				return;
			}
			std::vector<std::string> values;
			values.reserve(it->size());
			for (const auto& element : *it) {
				if (element.is_string()) {
					values.push_back(element.get<std::string>());
				}
			}
			a_out = std::move(values);
		}

		// The named object subsection, or a shared empty object when absent or
		// not an object (so every read below simply keeps the built-in default).
		const nlohmann::json& Subsection(const nlohmann::json& a_object, const char* a_key)
		{
			static const nlohmann::json empty = nlohmann::json::object();
			const auto it = a_object.find(a_key);
			if (it != a_object.end() && it->is_object()) {
				return *it;
			}
			return empty;
		}
	}

	Config& GetConfig()
	{
		return g_config;
	}

	namespace config
	{
		namespace
		{
			constexpr const char* kConfigPath = "Data/SKSE/Plugins/Familiarity/config.json";
			constexpr const char* kSettingsPath =
				"Data/SKSE/Plugins/SkyrimNet/config/plugins/Familiarity/settings.yaml";
		}

		void Load()
		{
			Config& cfg = GetConfig();
			cfg = Config{};  // built-in defaults, then every parsed field overrides its own

			std::ifstream in(kConfigPath);
			if (!in.is_open()) {
				logger::warn("Familiarity: config not found at '{}' - using defaults, plugin disabled", kConfigPath);
				cfg.enabled = false;
				metrics::SetEnabled(cfg.metrics.enabled);
				logger::info("Familiarity: config resolved enabled={} debug={}", cfg.enabled, cfg.debug);
				return;
			}

			nlohmann::json j;
			try {
				j = nlohmann::json::parse(in);
			} catch (const std::exception& e) {
				logger::error("Familiarity: config at '{}' is not valid JSON - plugin disabled until it is fixed. {}",
					kConfigPath, e.what());
				cfg.enabled = false;
				metrics::SetEnabled(cfg.metrics.enabled);
				logger::info("Familiarity: config resolved enabled={} debug={}", cfg.enabled, cfg.debug);
				return;
			}
			if (!j.is_object()) {
				logger::error("Familiarity: config at '{}' must contain a JSON object - plugin disabled until it is fixed.", kConfigPath);
				cfg.enabled = false;
				metrics::SetEnabled(cfg.metrics.enabled);
				logger::info("Familiarity: config resolved enabled={} debug={}", cfg.enabled, cfg.debug);
				return;
			}

			cfg.raw = j;

			ReadBool(j, "enabled", cfg.enabled);
			ReadBool(j, "debug", cfg.debug);
			{
				int maxTracked = cfg.maxTrackedActors;
				if (ReadInt(j, "maxTrackedActors", maxTracked)) {
					cfg.maxTrackedActors = maxTracked > 0 ? maxTracked : 0;
				}
			}

			{
				const auto& metricsCfg = Subsection(j, "metrics");
				ReadBool(metricsCfg, "enabled", cfg.metrics.enabled);
			}

			{
				const auto& skip = Subsection(j, "skip");
				ReadStringArray(skip, "factions", cfg.skip.factions);
				ReadStringArray(skip, "editorIds", cfg.skip.editorIds);
				ReadStringArray(skip, "races", cfg.skip.races);
				ReadStringArray(skip, "keywords", cfg.skip.keywords);
			}

			{
				const auto& learning = Subsection(j, "learning");
				ReadBool(learning, "enabled", cfg.learning.enabled);
				ReadBool(learning, "verifyWithLLM", cfg.learning.verifyWithLLM);
				ReadBool(learning, "useDecisionModel", cfg.learning.useDecisionModel);
				ReadString(learning, "variant", cfg.learning.variant);
				ReadInt(learning, "windowBefore", cfg.learning.windowBefore);
				ReadInt(learning, "windowAfter", cfg.learning.windowAfter);
				ReadInt(learning, "quietSeconds", cfg.learning.quietSeconds);
				ReadInt(learning, "minNameWordLength", cfg.learning.minNameWordLength);
				ReadStringArray(learning, "aliases", cfg.learning.aliases);
				ReadInt(learning, "cooldownGameMinutes", cfg.learning.cooldownGameMinutes);
				ReadInt(learning, "globalCooldownGameMinutes", cfg.learning.globalCooldownGameMinutes);
				ReadInt(learning, "maxPerConversation", cfg.learning.maxPerConversation);
				ReadBool(learning, "chatFallback", cfg.learning.chatFallback);
				ReadBool(learning, "strangerFallback", cfg.learning.strangerFallback);
				ReadBool(learning, "learnFromOthers", cfg.learning.learnFromOthers);
			}

			{
				const auto& forgetting = Subsection(j, "forgetting");
				ReadBool(forgetting, "enabled", cfg.forgetting.enabled);
				ReadInt(forgetting, "baseForgetNameDays", cfg.forgetting.baseForgetNameDays);
				ReadInt(forgetting, "bondDaysPerPoint", cfg.forgetting.bondDaysPerPoint);
				ReadInt(forgetting, "neverForgetBond", cfg.forgetting.neverForgetBond);
				ReadFloat(forgetting, "qualifyingMemoryImportance", cfg.forgetting.qualifyingMemoryImportance);
				ReadFloat(forgetting, "pivotalMemoryImportance", cfg.forgetting.pivotalMemoryImportance);
				ReadInt(forgetting, "memoryWindow", cfg.forgetting.memoryWindow);
				ReadInt(forgetting, "refreshGameHours", cfg.forgetting.refreshGameHours);
				ReadBool(forgetting, "resetOnTimelineClear", cfg.forgetting.resetOnTimelineClear);
			}

			{
				const auto& reunion = Subsection(j, "reunion");
				ReadBool(reunion, "enabled", cfg.reunion.enabled);
				ReadInt(reunion, "days", cfg.reunion.days);
			}

			{
				const auto& place = Subsection(j, "place");
				ReadBool(place, "enabled", cfg.place.enabled);
				ReadStringArray(place, "blacklist", cfg.place.blacklist);
			}

			{
				const auto& history = Subsection(j, "history");
				ReadInt(history, "flushAfterSeconds", cfg.history.flushAfterSeconds);
				ReadBool(history, "showFirstMet", cfg.history.showFirstMet);
				ReadBool(history, "showLastSpoken", cfg.history.showLastSpoken);
				if (cfg.history.flushAfterSeconds < 10) {
					cfg.history.flushAfterSeconds = 10;
				}
			}

			ReadBool(j, "rulesGrantNames", cfg.rulesGrantNames);
			{
				const auto it = j.find("rules");
				if (it != j.end() && it->is_array()) {
					cfg.rules = *it;
				}
			}

			metrics::SetEnabled(cfg.metrics.enabled);

			logger::info("Familiarity: config resolved enabled={} debug={} maxTrackedActors={}",
				cfg.enabled, cfg.debug, cfg.maxTrackedActors);
			if (cfg.debug) {
				logger::debug(
					"Familiarity: config resolved learning(enabled={} verifyWithLLM={} windowBefore={} windowAfter={} quietSeconds={}) forgetting(baseForgetNameDays={} neverForgetBond={}) reunion(days={}) history(flushAfterSeconds={})",
					cfg.learning.enabled, cfg.learning.verifyWithLLM,
					cfg.learning.windowBefore, cfg.learning.windowAfter, cfg.learning.quietSeconds,
					cfg.forgetting.baseForgetNameDays, cfg.forgetting.neverForgetBond,
					cfg.reunion.days, cfg.history.flushAfterSeconds);
			}

			spdlog::set_level(cfg.debug ? spdlog::level::debug : spdlog::level::info);
		}

		bool ApplyDashboardOverrides(bool a_force)
		{
			static std::chrono::steady_clock::time_point lastRun{};
			const auto now = std::chrono::steady_clock::now();
			if (!a_force && now - lastRun < std::chrono::seconds(2)) {
				return false;
			}
			lastRun = now;

			static std::filesystem::file_time_type g_lastWrite{};
			static bool                          g_haveWrite{ false };

			// A failed stat means the file is absent or unreadable: keep the
			// config.json values rather than applying anything.
			if (!a_force) {
				std::error_code ec;
				const auto      current = std::filesystem::last_write_time(kSettingsPath, ec);
				if (ec) {
					return false;
				}
				if (g_haveWrite && g_lastWrite == current) {
					return false;
				}
			}

			metrics::Scope metricsScope("dashboard overrides", 0.5);

			std::ifstream in(kSettingsPath);
			if (!in.is_open()) {
				return false;
			}

			auto trim = [](std::string& a_text) {
				const auto isSpace = [](unsigned char c) { return std::isspace(c) != 0; };
				a_text.erase(a_text.begin(),
					std::find_if(a_text.begin(), a_text.end(),
						[&](char c) { return !isSpace(static_cast<unsigned char>(c)); }));
				a_text.erase(
					std::find_if(a_text.rbegin(), a_text.rend(),
						[&](char c) { return !isSpace(static_cast<unsigned char>(c)); })
						.base(),
					a_text.end());
			};

			// Flat key: value lines. A value present here overrides config.json; an
			// absent key leaves the config.json value untouched.
			std::unordered_map<std::string, std::string> values;

			std::string line;
			bool        firstLine = true;
			while (std::getline(in, line)) {
				if (firstLine) {
					firstLine = false;
					if (line.size() >= 3 &&
						static_cast<unsigned char>(line[0]) == 0xEF &&
						static_cast<unsigned char>(line[1]) == 0xBB &&
						static_cast<unsigned char>(line[2]) == 0xBF) {
						line.erase(0, 3);
					}
				}
				if (!line.empty() && line.back() == '\r') {
					line.pop_back();
				}
				trim(line);
				if (line.empty() || line.front() == '#') {
					continue;
				}
				const auto colon = line.find(':');
				if (colon == std::string::npos) {
					continue;
				}
				std::string key = line.substr(0, colon);
				std::string value = line.substr(colon + 1);
				trim(key);
				trim(value);
				if (value.size() >= 2 &&
					(value.front() == '"' || value.front() == '\'') &&
					value.back() == value.front()) {
					value = value.substr(1, value.size() - 2);
				}
				if (!key.empty()) {
					values[key] = value;
				}
			}

			std::error_code statEc;
			const auto      written = std::filesystem::last_write_time(kSettingsPath, statEc);
			if (!statEc) {
				g_lastWrite = written;
				g_haveWrite = true;
			}

			Config& cfg = GetConfig();

			std::string changed;
			int         changedCount = 0;

			auto recordChange = [&](const char* a_key, const std::string& a_value) {
				if (!changed.empty()) {
					changed += ", ";
				}
				changed += a_key;
				changed += "=";
				changed += a_value;
				++changedCount;
			};

			auto readValue = [&](const char* a_key, const std::string& a_current) -> std::string {
				const auto it = values.find(a_key);
				return it != values.end() ? it->second : a_current;
			};

			auto parseBool = [](const std::string& a_text, bool& a_out) -> bool {
				std::string v;
				v.reserve(a_text.size());
				for (char c : a_text) {
					if (!std::isspace(static_cast<unsigned char>(c))) {
						v.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
					}
				}
				if (v == "true" || v == "1" || v == "yes" || v == "on") {
					a_out = true;
					return true;
				}
				if (v == "false" || v == "0" || v == "no" || v == "off") {
					a_out = false;
					return true;
				}
				return false;
			};

			auto parseInt = [](const std::string& a_text, int& a_out) -> bool {
				const char* begin = a_text.c_str();
				char*       end = nullptr;
				const long  value = std::strtol(begin, &end, 10);
				if (end == begin) {
					return false;
				}
				while (*end != '\0') {
					if (!std::isspace(static_cast<unsigned char>(*end))) {
						return false;
					}
					++end;
				}
				a_out = static_cast<int>(value);
				return true;
			};

			auto parseFloat = [](const std::string& a_text, float& a_out) -> bool {
				const char* begin = a_text.c_str();
				char*       end = nullptr;
				const float value = std::strtof(begin, &end);
				if (end == begin) {
					return false;
				}
				while (*end != '\0') {
					if (!std::isspace(static_cast<unsigned char>(*end))) {
						return false;
					}
					++end;
				}
				a_out = value;
				return true;
			};

			auto applyBool = [&](const char* a_key, bool& a_field) {
				const std::string current = a_field ? "true" : "false";
				const std::string value = readValue(a_key, current);
				bool              parsed = false;
				if (parseBool(value, parsed) && parsed != a_field) {
					a_field = parsed;
					recordChange(a_key, parsed ? "true" : "false");
				}
			};

			auto applyInt = [&](const char* a_key, int& a_field, int a_min) -> bool {
				const std::string current = std::to_string(a_field);
				const std::string value = readValue(a_key, current);
				int               parsed = 0;
				if (parseInt(value, parsed)) {
					if (parsed < a_min) {
						parsed = a_min;
					}
					if (parsed != a_field) {
						a_field = parsed;
						recordChange(a_key, std::to_string(a_field));
						return true;
					}
				}
				return false;
			};

			auto applyFloat = [&](const char* a_key, float& a_field, float a_min, float a_max) {
				const std::string current = std::to_string(a_field);
				const std::string value = readValue(a_key, current);
				float             parsed = 0.0f;
				if (parseFloat(value, parsed)) {
					if (parsed < a_min) {
						parsed = a_min;
					}
					if (parsed > a_max) {
						parsed = a_max;
					}
					if (parsed != a_field) {
						a_field = parsed;
						recordChange(a_key, std::to_string(a_field));
					}
				}
			};

			auto splitList = [&](const std::string& a_text) {
				std::vector<std::string> items;
				std::string              item;
				auto                     flush = [&]() {
					std::string trimmed = item;
					trim(trimmed);
					if (!trimmed.empty()) {
						items.push_back(std::move(trimmed));
					}
					item.clear();
				};
				for (char c : a_text) {
					if (c == ',') {
						flush();
					} else {
						item.push_back(c);
					}
				}
				flush();
				return items;
			};

			// A list key present in settings.yaml replaces the whole vector (an
			// empty value clears it); an absent key leaves it untouched.
			auto applyList = [&](const char* a_key, std::vector<std::string>& a_field) -> bool {
				const auto it = values.find(a_key);
				if (it == values.end()) {
					return false;
				}
				auto parsed = splitList(it->second);
				if (parsed == a_field) {
					return false;
				}
				a_field = std::move(parsed);
				recordChange(a_key, it->second);
				return true;
			};

			bool nameInputsChanged = false;

			applyBool("enabled", cfg.enabled);
			applyBool("debug", cfg.debug);
			applyInt("maxTrackedActors", cfg.maxTrackedActors, 0);
			applyBool("metricsEnabled", cfg.metrics.enabled);

			applyBool("learningEnabled", cfg.learning.enabled);
			applyBool("verifyWithLLM", cfg.learning.verifyWithLLM);
			applyBool("useDecisionModel", cfg.learning.useDecisionModel);
			applyBool("strangerFallback", cfg.learning.strangerFallback);
			applyBool("chatFallback", cfg.learning.chatFallback);
			applyBool("learnFromOthers", cfg.learning.learnFromOthers);

			{
				const std::string current = cfg.learning.variant;
				const std::string value = readValue("learningVariant", current);
				if (!value.empty() && value != cfg.learning.variant) {
					cfg.learning.variant = value;
					recordChange("learningVariant", value);
				}
			}

			applyInt("windowBefore", cfg.learning.windowBefore, 0);
			applyInt("windowAfter", cfg.learning.windowAfter, 0);
			applyInt("quietSeconds", cfg.learning.quietSeconds, 1);
			if (applyInt("minNameWordLength", cfg.learning.minNameWordLength, 1)) {
				nameInputsChanged = true;
			}
			if (applyList("aliases", cfg.learning.aliases)) {
				nameInputsChanged = true;
			}
			applyInt("cooldownGameMinutes", cfg.learning.cooldownGameMinutes, 0);
			applyInt("globalCooldownGameMinutes", cfg.learning.globalCooldownGameMinutes, 0);
			applyInt("maxPerConversation", cfg.learning.maxPerConversation, 0);

			applyBool("forgettingEnabled", cfg.forgetting.enabled);
			applyInt("baseForgetNameDays", cfg.forgetting.baseForgetNameDays, 0);
			applyInt("bondDaysPerPoint", cfg.forgetting.bondDaysPerPoint, 0);
			applyInt("neverForgetBond", cfg.forgetting.neverForgetBond, 0);
			applyFloat("qualifyingMemoryImportance", cfg.forgetting.qualifyingMemoryImportance, 0.0f, 1.0f);
			applyFloat("pivotalMemoryImportance", cfg.forgetting.pivotalMemoryImportance, 0.0f, 1.0f);
			applyInt("memoryWindow", cfg.forgetting.memoryWindow, 1);
			applyInt("refreshGameHours", cfg.forgetting.refreshGameHours, 0);
			applyBool("resetOnTimelineClear", cfg.forgetting.resetOnTimelineClear);

			applyBool("reunionEnabled", cfg.reunion.enabled);
			applyInt("reunionDays", cfg.reunion.days, 1);

			applyInt("flushAfterSeconds", cfg.history.flushAfterSeconds, 10);
			applyBool("showFirstMet", cfg.history.showFirstMet);
			applyBool("showLastSpoken", cfg.history.showLastSpoken);

			applyBool("rulesGrantNames", cfg.rulesGrantNames);
			applyBool("placeEnabled", cfg.place.enabled);
			applyList("placeBlacklist", cfg.place.blacklist);

			applyList("skipFactions", cfg.skip.factions);
			applyList("skipEditorIds", cfg.skip.editorIds);
			applyList("skipRaces", cfg.skip.races);
			applyList("skipKeywords", cfg.skip.keywords);

			if (nameInputsChanged) {
				names::RefreshPlayerName();
			}

			spdlog::set_level(cfg.debug ? spdlog::level::debug : spdlog::level::info);

			if (changedCount > 0) {
				logger::debug("Familiarity: dashboard overrides changed: {}", changed);
			}
			if (a_force) {
				logger::debug("Familiarity: dashboard overrides applied ({} changed)", changedCount);
			}

			metrics::SetEnabled(cfg.metrics.enabled);

			return changedCount > 0;
		}
	}
}
