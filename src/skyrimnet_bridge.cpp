// Familiarity <-> SkyrimNet bridge (single translation unit).
//
// PublicAPI.h defines its function-pointer globals at namespace scope, so it is
// included in exactly ONE translation unit. This is that unit - no other .cpp
// includes it.

#include "skyrimnet_bridge.h"

#include "vendor/skyrimnet/PublicAPI.h"

#include <atomic>
#include <utility>

namespace fam::skyrimnet
{
	namespace
	{
		std::atomic<bool> g_ready{ false };
		std::atomic<int>  g_apiVersion{ -1 };

		constexpr int kMinApiVersion = 12;
	}

	bool Initialize()
	{
		if (g_ready.load(std::memory_order_relaxed)) {
			return true;
		}

		if (!FindFunctions()) {
			logger::warn("Familiarity: SkyrimNet not found (FindFunctions returned false)");
			return false;
		}

		const int version = PublicGetVersion ? PublicGetVersion() : -1;
		g_apiVersion.store(version, std::memory_order_relaxed);
		logger::info("Familiarity: SkyrimNet API resolved, PublicGetVersion() = {}", version);

		if (version < kMinApiVersion) {
			logger::warn("Familiarity: SkyrimNet API v{} is below the required v{} - staying idle",
				version, kMinApiVersion);
			return false;
		}

		g_ready.store(true, std::memory_order_relaxed);
		return true;
	}

	bool Ready()
	{
		return g_ready.load(std::memory_order_relaxed);
	}

	int ApiVersion()
	{
		return g_apiVersion.load(std::memory_order_relaxed);
	}

	std::string SaveUniqueID()
	{
		if (!PublicGetSaveUniqueID) {
			return {};
		}
		return PublicGetSaveUniqueID();
	}

	std::uint64_t RegisterEventCallback(const char* a_type,
		std::function<void(const std::string&)> a_callback)
	{
		if (!g_ready.load(std::memory_order_relaxed) || !PublicRegisterEventCallback) {
			logger::warn("Familiarity: cannot register event '{}' - SkyrimNet API not ready",
				a_type ? a_type : "(null)");
			return 0;
		}

		// Copy the const char* into a std::string immediately: the pointer is
		// only valid for the duration of the call.
		auto wrapper = [callback = std::move(a_callback)](const char* a_json) {
			if (!callback) {
				return;
			}
			callback(std::string(a_json ? a_json : ""));
		};

		const std::uint64_t id = PublicRegisterEventCallback(a_type, std::move(wrapper));
		if (id == 0) {
			logger::warn("Familiarity: event callback registration for '{}' returned 0",
				a_type ? a_type : "(null)");
		} else {
			logger::info("Familiarity: registered SkyrimNet event '{}' (callback id {})",
				a_type ? a_type : "(null)", id);
		}
		return id;
	}

	bool SendCustomDecision(const char* a_templateName, const std::string& a_contextJson,
		std::function<void(std::string answer, std::string resultJson, int success)> a_callback)
	{
		if (!g_ready.load(std::memory_order_relaxed) || !PublicSendCustomDecisionToLLM) {
			logger::warn("Familiarity: cannot send decision '{}' - SkyrimNet API not ready",
				a_templateName ? a_templateName : "(null)");
			return false;
		}

		// Copy every const char* immediately: the pointers are only valid for the
		// duration of the call.
		const std::string templateName(a_templateName ? a_templateName : "");
		const std::string context(a_contextJson);

		auto wrapper = [callback = std::move(a_callback)](const char* a_answer,
						   const char* a_resultJson, int a_success) {
			if (!callback) {
				return;
			}
			callback(std::string(a_answer ? a_answer : ""),
				std::string(a_resultJson ? a_resultJson : ""), a_success);
		};

		// 0 keeps every probability; the decision callback reads the answer string as returned.
		const bool queued = PublicSendCustomDecisionToLLM(
			templateName.c_str(), context.c_str(), 0, std::move(wrapper));
		if (!queued) {
			static std::atomic<bool> logged{ false };
			bool expected = false;
			if (logged.compare_exchange_strong(expected, true)) {
				logger::warn("Familiarity: decision request '{}' was not queued", templateName);
			}
		}
		return queued;
	}

	bool SendCustomPrompt(const char* a_promptName, const char* a_variant,
		const std::string& a_contextJson,
		std::function<void(std::string response, int success)> a_callback)
	{
		if (!g_ready.load(std::memory_order_relaxed) || !PublicSendCustomPromptToLLM) {
			logger::warn("Familiarity: cannot send prompt '{}' - SkyrimNet API not ready",
				a_promptName ? a_promptName : "(null)");
			return false;
		}

		const std::string promptName(a_promptName ? a_promptName : "");
		const std::string variant(a_variant ? a_variant : "");
		const std::string context(a_contextJson);

		auto wrapper = [callback = std::move(a_callback)](const char* a_response, int a_success) {
			if (!callback) {
				return;
			}
			callback(std::string(a_response ? a_response : ""), a_success);
		};

		const bool queued = PublicSendCustomPromptToLLM(
			promptName.c_str(), variant.c_str(), context.c_str(), std::move(wrapper));
		if (!queued) {
			static std::atomic<bool> logged{ false };
			bool expected = false;
			if (logged.compare_exchange_strong(expected, true)) {
				logger::warn("Familiarity: prompt request '{}' was not queued", promptName);
			}
		}
		return queued;
	}

	std::string QueryMemories(std::uint32_t a_formId, const std::string& a_queryJson)
	{
		if (!PublicQueryMemoriesForActor) {
			return "[]";
		}
		return PublicQueryMemoriesForActor(a_formId, a_queryJson.c_str());
	}

	bool MemorySystemReady()
	{
		if (!PublicIsMemorySystemReady) {
			return false;
		}
		return PublicIsMemorySystemReady();
	}

	int TimelineState()
	{
		if (!PublicGetTimelineState) {
			return 0;
		}
		return PublicGetTimelineState();
	}

	int RegisterPersistentEvent(const std::string& a_content, std::uint32_t a_originatorFormId,
		std::uint32_t a_targetFormId, const std::vector<std::uint32_t>& a_audience)
	{
		if (!PublicRegisterEvent) {
			return 0;
		}
		return PublicRegisterEvent("persistent_generic", a_content.c_str(),
			a_originatorFormId, a_targetFormId, a_audience.data(),
			static_cast<std::uint32_t>(a_audience.size()));
	}
}
