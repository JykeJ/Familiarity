#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace fam::skyrimnet
{
	// Resolve SkyrimNet's public API (FindFunctions) and require
	// PublicGetVersion() >= 12. Logs the resolved version. Safe to call more
	// than once; a no-op once ready.
	bool Initialize();

	// True when the API resolved and the version requirement was met.
	bool Ready();

	// PublicGetVersion() as resolved at Initialize(), or -1 when not ready.
	int ApiVersion();

	// PublicGetSaveUniqueID() for the current save, or "" when the API (or that
	// function) is absent.
	std::string SaveUniqueID();

	// Register a SkyrimNet event callback. The const char* is copied into a
	// std::string immediately. Returns the callback id SkyrimNet assigned, or 0;
	// a 0 is logged and the caller may continue.
	std::uint64_t RegisterEventCallback(const char* a_type,
		std::function<void(const std::string&)> a_callback);

	// Ask SkyrimNet's decision model a typed question. The callback runs on
	// SkyrimNet's ThreadPool, so it must not touch RE:: state; the const char*
	// replies are copied into std::string before the callback is invoked.
	// Returns the underlying Public* function's bool (false on immediate error).
	bool SendCustomDecision(const char* a_templateName, const std::string& a_contextJson,
		std::function<void(std::string answer, std::string resultJson, int success)> a_callback);

	// Send a custom chat prompt to the LLM. The callback runs on SkyrimNet's
	// ThreadPool; the const char* reply is copied before delivery.
	// Returns the underlying Public* function's bool (false on immediate error).
	bool SendCustomPrompt(const char* a_promptName, const char* a_variant,
		const std::string& a_contextJson,
		std::function<void(std::string response, int success)> a_callback);

	// QueryMemories -> PublicQueryMemoriesForActor. Returns the JSON array of
	// memory objects, or "[]" when that API pointer is null.
	std::string QueryMemories(std::uint32_t a_formId, const std::string& a_queryJson);

	// MemorySystemReady -> PublicIsMemorySystemReady. False when the pointer is null.
	bool MemorySystemReady();

	// TimelineState -> PublicGetTimelineState. 0 when the pointer is null; 3 means
	// the post-load timeline check cleared all future history.
	int TimelineState();

	// RegisterPersistentEvent -> PublicRegisterEvent("persistent_generic", ...).
	// Content is the line, originator the speaking NPC, target the player, and
	// the audience the exact set of actors who perceive it. Returns the stored
	// event id, or 0 when PublicRegisterEvent is null.
	int RegisterPersistentEvent(const std::string& a_content, std::uint32_t a_originatorFormId,
		std::uint32_t a_targetFormId, const std::vector<std::uint32_t>& a_audience);
}
