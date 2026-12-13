#include "names.h"

#include "config.h"

#include <cctype>
#include <cstddef>
#include <cwctype>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <Windows.h>

namespace fam::names
{
	namespace
	{
		std::vector<std::wstring> g_terms;
		// Guards g_terms. RefreshPlayerName() and both matchers lock it, so the
		// cache can be read from SkyrimNet's ThreadPool without a data race.
		std::mutex                g_termsMutex;

		bool IsWordChar(wchar_t a_char)
		{
			// A match boundary must not be alphanumeric, an apostrophe or a hyphen.
			if (a_char == L'\'' || a_char == L'-') {
				return true;
			}
			return std::iswalnum(static_cast<wint_t>(a_char)) != 0;
		}

		// Number of Unicode code points in a UTF-8 string (byte-length for plain
		// ASCII, correct for multibyte sequences).
		std::size_t CharacterCount(const std::string& a_text)
		{
			std::size_t count = 0;
			for (const unsigned char ch : a_text) {
				if ((ch & 0xC0u) != 0x80u) {
					++count;
				}
			}
			return count;
		}

		std::vector<std::string> SplitWords(const std::string& a_text)
		{
			std::vector<std::string> words;
			std::size_t i = 0;
			while (i < a_text.size()) {
				while (i < a_text.size() &&
					std::isspace(static_cast<unsigned char>(a_text[i])) != 0) {
					++i;
				}
				const std::size_t start = i;
				while (i < a_text.size() &&
					std::isspace(static_cast<unsigned char>(a_text[i])) == 0) {
					++i;
				}
				if (i > start) {
					words.push_back(a_text.substr(start, i - start));
				}
			}
			return words;
		}

		// UTF-8 first (strict), CP_ACP on a decode failure. Lowercased in place.
		std::wstring ToWideLower(const std::string& a_text, bool& a_ok)
		{
			a_ok = true;
			if (a_text.empty()) {
				return {};
			}

			const int byteLength = static_cast<int>(a_text.size());
			UINT codePage = CP_UTF8;
			DWORD flags = MB_ERR_INVALID_CHARS;

			int wideLength = MultiByteToWideChar(codePage, flags, a_text.c_str(),
				byteLength, nullptr, 0);
			if (wideLength <= 0) {
				codePage = CP_ACP;
				flags = 0;
				wideLength = MultiByteToWideChar(codePage, flags, a_text.c_str(),
					byteLength, nullptr, 0);
			}
			if (wideLength <= 0) {
				a_ok = false;
				return {};
			}

			std::wstring wide(static_cast<std::size_t>(wideLength), L'\0');
			const int written = MultiByteToWideChar(codePage, flags, a_text.c_str(),
				byteLength, wide.data(), wideLength);
			if (written <= 0) {
				a_ok = false;
				return {};
			}
			wide.resize(static_cast<std::size_t>(written));
			CharLowerBuffW(wide.data(), static_cast<DWORD>(wide.size()));
			return wide;
		}

		void AddTerm(const std::string& a_term)
		{
			if (a_term.empty()) {
				return;
			}
			bool ok = false;
			std::wstring wide = ToWideLower(a_term, ok);
			if (ok && !wide.empty()) {
				g_terms.push_back(std::move(wide));
			}
		}

		// Caller must hold g_termsMutex. The one matching routine shared by the
		// game-thread and any-thread entry points.
		bool MentionsPlayerLocked(const std::string& a_text)
		{
			if (a_text.empty() || g_terms.empty()) {
				return false;
			}

			bool ok = false;
			const std::wstring haystack = ToWideLower(a_text, ok);
			if (!ok || haystack.empty()) {
				return false;
			}

			for (const auto& term : g_terms) {
				if (term.empty() || term.size() > haystack.size()) {
					continue;
				}
				std::size_t pos = haystack.find(term);
				while (pos != std::wstring::npos) {
					const bool leftOk = (pos == 0) || !IsWordChar(haystack[pos - 1]);
					const std::size_t end = pos + term.size();
					const bool rightOk = (end >= haystack.size()) || !IsWordChar(haystack[end]);
					if (leftOk && rightOk) {
						return true;
					}
					pos = haystack.find(term, pos + 1);
				}
			}
			return false;
		}
	}

	void RefreshPlayerName()
	{
		std::lock_guard lock(g_termsMutex);
		g_terms.clear();

		const auto& cfg = GetConfig();

		std::string name;
		if (auto* player = RE::PlayerCharacter::GetSingleton()) {
			const char* raw = player->GetName();
			if (!raw || !*raw) {
				raw = player->GetDisplayFullName();
			}
			if (raw && *raw) {
				name = raw;
			}
		}

		std::vector<std::string> rawTerms;
		if (!name.empty()) {
			rawTerms.push_back(name);
		}
		for (const auto& alias : cfg.learning.aliases) {
			if (!alias.empty()) {
				rawTerms.push_back(alias);
			}
		}

		for (const auto& term : rawTerms) {
			AddTerm(term);
			if (CharacterCount(term) < 2) {
				continue;
			}
			const std::vector<std::string> words = SplitWords(term);
			if (words.size() <= 1) {
				continue;
			}
			for (const auto& word : words) {
				if (static_cast<int>(CharacterCount(word)) >= cfg.learning.minNameWordLength) {
					AddTerm(word);
				}
			}
		}
	}

	bool MentionsPlayer(const std::string& a_text)
	{
		std::lock_guard lock(g_termsMutex);
		return MentionsPlayerLocked(a_text);
	}

	bool MentionsPlayerSafe(const std::string& a_text)
	{
		std::lock_guard lock(g_termsMutex);
		return MentionsPlayerLocked(a_text);
	}
}
