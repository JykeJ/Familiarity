#include "store.h"

#include "config.h"
#include "metrics.h"
#include "vm_dispatch.h"

#include <atomic>
#include <cctype>
#include <mutex>
#include <string_view>
#include <unordered_set>
#include <utility>

// The state.h surface (no separate state.cpp): the record map, its mutex, the
// generation counter, GetOrCreate and NowDays live here, with the projection
// that reads them.
namespace fam
{
	namespace
	{
		std::unordered_map<RE::FormID, Record> g_records;
		std::mutex g_recordsMutex;
		std::atomic<std::uint64_t> g_generation{ 0 };
	}

	std::unordered_map<RE::FormID, Record>& Records()
	{
		return g_records;
	}

	std::mutex& RecordsMutex()
	{
		return g_recordsMutex;
	}

	std::uint64_t Generation()
	{
		return g_generation.load(std::memory_order_relaxed);
	}

	void BumpGeneration()
	{
		g_generation.fetch_add(1, std::memory_order_relaxed);
	}

	Record& GetOrCreate(RE::FormID a_formId)
	{
		auto& map = Records();
		auto it = map.find(a_formId);
		if (it == map.end()) {
			Record rec;
			rec.formId = a_formId;
			it = map.emplace(a_formId, std::move(rec)).first;
		}
		return it->second;
	}

	float NowDays()
	{
		// Game thread only. The GameDaysPassed global is resolved once and
		// cached; Calendar::GetDaysPassed() is the fallback when it is missing.
		static RE::TESGlobal* g_gameDaysPassed = nullptr;
		static bool g_resolved = false;
		if (!g_resolved) {
			g_resolved = true;
			if (auto* cal = RE::Calendar::GetSingleton()) {
				g_gameDaysPassed = cal->gameDaysPassed;
			}
			if (!g_gameDaysPassed) {
				g_gameDaysPassed = RE::TESForm::LookupByEditorID<RE::TESGlobal>("GameDaysPassed");
			}
		}
		if (g_gameDaysPassed) {
			return g_gameDaysPassed->value;
		}
		if (auto* cal = RE::Calendar::GetSingleton()) {
			return cal->GetDaysPassed();
		}
		return 0.0f;
	}
}

namespace fam::store
{
	namespace
	{
		std::atomic<bool> g_floatFailureLogged{ false };
		std::atomic<bool> g_stringFailureLogged{ false };
		std::atomic<bool> g_intFailureLogged{ false };
		std::atomic<bool> g_firstProjectLogged{ false };

		std::mutex g_dirtyMutex;
		std::unordered_set<RE::FormID> g_dirty;

		void LogFloatFailureOnce()
		{
			bool expected = false;
			if (g_floatFailureLogged.compare_exchange_strong(expected, true)) {
				logger::warn("Familiarity store: StorageUtil.SetFloatValue dispatch failed (logged once)");
			}
		}

		void LogStringFailureOnce()
		{
			bool expected = false;
			if (g_stringFailureLogged.compare_exchange_strong(expected, true)) {
				logger::warn("Familiarity store: StorageUtil.SetStringValue dispatch failed (logged once)");
			}
		}

		// StorageUtil.SetFloatValue(Form ObjKey, string KeyName, float value)
		// -> float. Args are prvalues so the pack traits accept them.
		void SetFloat(RE::TESForm* a_actor, const char* a_key, float a_value)
		{
			auto* args = RE::MakeFunctionArguments(
				static_cast<RE::TESForm*>(a_actor),
				std::string(a_key),
				static_cast<float>(a_value));
			if (!vm::DispatchStatic("StorageUtil", "SetFloatValue", args)) {
				LogFloatFailureOnce();
			}
		}

		// StorageUtil.SetStringValue(Form ObjKey, string KeyName, string value)
		// -> string. An empty value clears the key.
		void SetString(RE::TESForm* a_actor, const char* a_key, const std::string& a_value)
		{
			auto* args = RE::MakeFunctionArguments(
				static_cast<RE::TESForm*>(a_actor),
				std::string(a_key),
				std::string(a_value));
			if (!vm::DispatchStatic("StorageUtil", "SetStringValue", args)) {
				LogStringFailureOnce();
			}
		}

		void LogIntFailureOnce()
		{
			bool expected = false;
			if (g_intFailureLogged.compare_exchange_strong(expected, true)) {
				logger::warn("Familiarity store: StorageUtil.SetIntValue dispatch failed (logged once)");
			}
		}

		// StorageUtil.SetIntValue(Form ObjKey, string KeyName, int value) -> int.
		void SetInt(RE::TESForm* a_actor, const char* a_key, std::int32_t a_value)
		{
			auto* args = RE::MakeFunctionArguments(
				static_cast<RE::TESForm*>(a_actor),
				std::string(a_key),
				static_cast<std::int32_t>(a_value));
			if (!vm::DispatchStatic("StorageUtil", "SetIntValue", args)) {
				LogIntFailureOnce();
			}
		}

		bool IEquals(std::string_view a, std::string_view b)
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

		std::string EffectivePlace(const Record& a_record)
		{
			const auto& cfg = GetConfig();
			if (!cfg.place.enabled) {
				return {};
			}
			for (const auto& blocked : cfg.place.blacklist) {
				if (IEquals(a_record.metPlace, blocked)) {
					return {};
				}
			}
			return a_record.metPlace;
		}
	}

	void Project(RE::FormID a_formId, const Record& a_record)
	{
		const auto t0 = metrics::Now();
		auto* actor = RE::TESForm::LookupByID<RE::Actor>(a_formId);
		if (!actor) {
			metrics::Project(metrics::Ms(t0));
			return;
		}

		// One-shot info diagnostic: confirms the projection write path once per
		// process without needing debug mode.
		{
			bool expected = false;
			if (g_firstProjectLogged.compare_exchange_strong(expected, true)) {
				const char* name = actor->GetDisplayFullName();
				logger::info("Familiarity: first projection this session for {} ({:08X}); projection written",
					(name && *name) ? name : "(unnamed)", a_formId);
			}
		}

		SetInt(actor, "Fam_Skip", 0);

		SetFloat(actor, "Fam_FirstMet",
			a_record.firstMet > 0.0f ? a_record.firstMet : 0.0f);
		SetFloat(actor, "Fam_LastSpoke",
			a_record.lastSpoke > 0.0f ? a_record.lastSpoke : 0.0f);

		const float forgetAt = a_record.forgetAt < 0.0f
			? -1.0f
			: (a_record.forgetAt > 0.0f ? a_record.forgetAt : 0.0f);
		SetFloat(actor, "Fam_ForgetNameAt", forgetAt);

		SetString(actor, "Fam_Note", a_record.note);
		const std::string metPlace = EffectivePlace(a_record);
		SetString(actor, "Fam_MetPlace", metPlace);

		if (GetConfig().debug) {
			logger::debug(
				"Familiarity store: project {:08X} Fam_Skip=0 FirstMet={:.2f} LastSpoke={:.2f} ForgetNameAt={:.2f} Note='{}' MetPlace='{}'",
				a_formId,
				a_record.firstMet > 0.0f ? a_record.firstMet - 1.0f : 0.0f,
				a_record.lastSpoke > 0.0f ? a_record.lastSpoke - 1.0f : 0.0f,
				forgetAt > 0.0f ? forgetAt - 1.0f : forgetAt,
				a_record.note, metPlace);
		}

		metrics::Project(metrics::Ms(t0));
	}

	void Clear(RE::FormID a_formId)
	{
		auto* actor = RE::TESForm::LookupByID<RE::Actor>(a_formId);
		if (!actor) {
			return;
		}

		SetInt(actor, "Fam_Skip", 1);
		SetFloat(actor, "Fam_FirstMet", 0.0f);
		SetFloat(actor, "Fam_LastSpoke", 0.0f);
		SetFloat(actor, "Fam_ForgetNameAt", -1.0f);
		SetString(actor, "Fam_Note", std::string());
		SetString(actor, "Fam_MetPlace", std::string());
	}

	void MarkDirty(RE::FormID a_formId)
	{
		std::lock_guard lock(g_dirtyMutex);
		g_dirty.insert(a_formId);
	}

	void FlushDirty()
	{
		std::unordered_set<RE::FormID> dirty;
		{
			std::lock_guard lock(g_dirtyMutex);
			dirty.swap(g_dirty);
		}
		if (dirty.empty()) {
			return;
		}

		// Snapshot each record so the projection runs without holding the record
		// mutex across the VM dispatches.
		std::vector<std::pair<RE::FormID, Record>> pending;
		{
			std::lock_guard lock(RecordsMutex());
			pending.reserve(dirty.size());
			for (const auto id : dirty) {
				auto it = Records().find(id);
				if (it != Records().end()) {
					pending.emplace_back(id, it->second);
				}
			}
		}

		for (const auto& [id, record] : pending) {
			Project(id, record);
		}
	}

	void ProjectAll()
	{
		const auto t0 = metrics::Now();
		ProjectConfig();

		std::vector<std::pair<RE::FormID, Record>> snapshot;
		{
			std::lock_guard lock(RecordsMutex());
			snapshot.reserve(Records().size());
			for (const auto& [id, record] : Records()) {
				snapshot.emplace_back(id, record);
			}
		}

		for (const auto& [id, record] : snapshot) {
			Project(id, record);
		}

		metrics::Log("ProjectAll", metrics::Ms(t0), ("records=" + std::to_string(snapshot.size())).c_str());
		metrics::FlushProject();
	}

	void ProjectConfig()
	{
		const std::int32_t strangerFallback = GetConfig().learning.strangerFallback ? 1 : 0;
		const std::int32_t disabled = GetConfig().enabled ? 0 : 1;
		const std::int32_t showFirstMet = GetConfig().history.showFirstMet ? 1 : 0;
		const std::int32_t showLastSpoken = GetConfig().history.showLastSpoken ? 1 : 0;

		SetInt(nullptr, "Fam_Cfg_StrangerFallback", strangerFallback);
		SetInt(nullptr, "Fam_Disabled", disabled);
		SetInt(nullptr, "Fam_Cfg_ShowFirstMet", showFirstMet);
		SetInt(nullptr, "Fam_Cfg_ShowLastSpoken", showLastSpoken);

		if (auto* player = RE::PlayerCharacter::GetSingleton()) {
			SetInt(player, "Fam_Cfg_StrangerFallback", strangerFallback);
			SetInt(player, "Fam_Disabled", disabled);
			SetInt(player, "Fam_Cfg_ShowFirstMet", showFirstMet);
			SetInt(player, "Fam_Cfg_ShowLastSpoken", showLastSpoken);
		}
	}
}
