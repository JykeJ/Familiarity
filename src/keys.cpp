#include "keys.h"

#include <Windows.h>

#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <unordered_map>

namespace fam::keys
{
	namespace
	{
		// Cached by the original spec string. A miss is cached as nullptr too, so
		// a bad spec costs exactly one lookup and logs once.
		std::unordered_map<std::string, RE::TESForm*> g_cache;

		using Po3GetEditorID = const char* (*)(std::uint32_t);

		Po3GetEditorID Po3EditorIDProvider()
		{
			static Po3GetEditorID provider = nullptr;
			static bool tried = false;
			if (!tried) {
				tried = true;
				if (HMODULE po3 = GetModuleHandleW(L"po3_Tweaks.dll")) {
					provider = reinterpret_cast<Po3GetEditorID>(
						GetProcAddress(po3, "GetFormEditorID"));
				}
			}
			return provider;
		}

		std::string FormEditorIdWithFallback(RE::TESForm* a_form)
		{
			if (!a_form) {
				return {};
			}
			const char* raw = a_form->GetFormEditorID();
			if (raw && *raw) {
				return std::string(raw);
			}
			if (auto provider = Po3EditorIDProvider()) {
				const char* fallback = provider(a_form->GetFormID());
				if (fallback && *fallback) {
					return std::string(fallback);
				}
			}
			return {};
		}

		// Parse a hex FormID, accepting an optional 0x/0X prefix. Returns false on
		// anything that is not one or more hex digits.
		bool ParseHexLocalId(std::string_view a_text, RE::FormID& a_out)
		{
			if (a_text.size() >= 2 && a_text[0] == '0' && (a_text[1] == 'x' || a_text[1] == 'X')) {
				a_text.remove_prefix(2);
			}
			if (a_text.empty()) {
				return false;
			}
			std::uint64_t value = 0;
			for (const char ch : a_text) {
				if (!std::isxdigit(static_cast<unsigned char>(ch))) {
					return false;
				}
				value = value * 16 + static_cast<std::uint64_t>(
					ch >= '0' && ch <= '9' ? ch - '0'
										   : (std::tolower(static_cast<unsigned char>(ch)) - 'a' + 10));
				if (value > 0xFFFFFFFFull) {
					return false;
				}
			}
			a_out = static_cast<RE::FormID>(value);
			return true;
		}
	}

	RE::TESForm* Resolve(std::string_view a_spec)
	{
		const std::string key(a_spec);
		const auto cached = g_cache.find(key);
		if (cached != g_cache.end()) {
			return cached->second;
		}

		RE::TESForm* form = nullptr;

		// Plugin:FormID form: split at the LAST colon, then require a hex local id.
		RE::FormID   localId = 0;
		std::string  plugin;
		const auto   colon = key.rfind(':');
		bool         parsedForm = false;
		if (colon != std::string::npos && colon > 0 && colon + 1 < key.size()) {
			std::string_view idPart(key.data() + colon + 1, key.size() - colon - 1);
			if (ParseHexLocalId(idPart, localId)) {
				plugin = key.substr(0, colon);
				parsedForm = true;
			}
		}

		if (parsedForm) {
			if (auto* dataHandler = RE::TESDataHandler::GetSingleton()) {
				form = dataHandler->LookupForm(localId, plugin);
			}
		} else {
			form = RE::TESForm::LookupByEditorID(key);
		}

		g_cache.emplace(key, form);
		if (!form) {
			logger::warn("Familiarity keys: unresolved spec '{}'", key);
		}
		return form;
	}

	RE::TESFaction* Faction(std::string_view a_spec)
	{
		auto* form = Resolve(a_spec);
		return form ? form->As<RE::TESFaction>() : nullptr;
	}

	RE::TESRace* Race(std::string_view a_spec)
	{
		auto* form = Resolve(a_spec);
		return form ? form->As<RE::TESRace>() : nullptr;
	}

	RE::BGSKeyword* Keyword(std::string_view a_spec)
	{
		auto* form = Resolve(a_spec);
		return form ? form->As<RE::BGSKeyword>() : nullptr;
	}

	std::string ActorEditorId(RE::Actor* a_actor)
	{
		if (!a_actor) {
			return {};
		}
		std::string editorId = FormEditorIdWithFallback(a_actor);
		if (!editorId.empty()) {
			return editorId;
		}
		if (auto* base = a_actor->GetActorBase()) {
			return FormEditorIdWithFallback(base);
		}
		return {};
	}

	void Reset()
	{
		g_cache.clear();
	}
}
