#pragma once

#include <string>

namespace fam::names
{
	// Game thread only. Rebuilds the cached set of match terms from the player's
	// current name and the configured aliases (plus their qualifying words).
	void RefreshPlayerName();

	// Case-insensitive, word-boundary match of the player's name / aliases in a
	// line of text. Uses the terms cached by RefreshPlayerName().
	bool MentionsPlayer(const std::string& a_text);

	// Thread-safe variant: safe to call from any thread (SkyrimNet's ThreadPool
	// included). Locks the term cache and runs the same matching helper as
	// MentionsPlayer, so there is no behaviour change for the game-thread call.
	bool MentionsPlayerSafe(const std::string& a_text);
}
