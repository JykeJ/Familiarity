#pragma once

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

namespace fam
{
	struct SkipConfig
	{
		std::vector<std::string> factions;
		std::vector<std::string> editorIds;
		std::vector<std::string> races;
		std::vector<std::string> keywords;
	};

	struct LearningConfig
	{
		bool        enabled{ true };
		bool        verifyWithLLM{ true };    // false = spot the name only, never call an LLM
		bool        useDecisionModel{ true };  // when verifyWithLLM is true: decision model first, chat prompt fallback
		bool        learnFromOthers{ true };   // when one NPC names the player to another, the listener may learn the name
		std::string variant{ "familiarity_assess" };
		int         windowBefore{ 10 };
		int         windowAfter{ 1 };
		int         quietSeconds{ 5 };
		int         minNameWordLength{ 3 };
		std::vector<std::string> aliases;
		int         cooldownGameMinutes{ 60 };
		int         globalCooldownGameMinutes{ 5 };
		int         maxPerConversation{ 1 };
		bool        chatFallback{ true };
		bool        strangerFallback{ true };
	};

	struct ForgettingConfig
	{
		bool  enabled{ true };
		int   baseForgetNameDays{ 21 };
		int   bondDaysPerPoint{ 18 };
		int   neverForgetBond{ 6 };
		float qualifyingMemoryImportance{ 0.5f };
		float pivotalMemoryImportance{ 0.85f };
		int   memoryWindow{ 25 };
		int   refreshGameHours{ 24 };
		bool  resetOnTimelineClear{ true };
	};

	struct ReunionConfig
	{
		bool enabled{ true };
		int  days{ 7 };
	};

	struct PlaceConfig
	{
		bool                     enabled{ true };
		std::vector<std::string> blacklist;
	};

	struct HistoryConfig
	{
		int  flushAfterSeconds{ 30 };
		bool showFirstMet{ true };
		bool showLastSpoken{ true };
	};

	struct MetricsConfig
	{
		bool enabled{ false };
	};

	struct Config
	{
		bool           enabled{ false };
		bool           debug{ false };
		int            maxTrackedActors{ 2000 };
		MetricsConfig  metrics;
		SkipConfig     skip;
		LearningConfig learning;
		ForgettingConfig forgetting;
		ReunionConfig  reunion;
		PlaceConfig    place;
		HistoryConfig  history;
		bool           rulesGrantNames{ true };
		nlohmann::json rules = nlohmann::json::array();
		nlohmann::json raw = nlohmann::json::object();
	};

	Config& GetConfig();

	namespace config
	{
		// Loads Data/SKSE/Plugins/Familiarity/config.json. A missing file or
		// malformed JSON falls back to the built-in defaults and logs a warning;
		// a missing file additionally leaves the plugin disabled.
		void Load();

		// Overlay the SkyrimNet settings-page values onto the live config, read
		// directly from
		// Data/SKSE/Plugins/SkyrimNet/config/plugins/Familiarity/settings.yaml.
		// A key present in that file overrides its config.json value; an absent
		// key keeps it, and a missing file applies nothing. A value that does not
		// parse keeps the current field. Throttled to at most once every 2 seconds
		// unless a_force is true (which always runs and always logs a one-line
		// summary), and a non-forced run returns early when the file is unchanged.
		// Returns true when at least one config field changed.
		bool ApplyDashboardOverrides(bool a_force = false);
	}
}
