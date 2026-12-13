#pragma once

#include "state.h"

namespace fam::bond
{
	// Game thread. Recomputes (at most once per forgetting.refreshGameHours) the
	// NPC's bond from SkyrimNet memories, then sets Record::forgetAt for the
	// current contact. Returns true when the record changed.
	//
	// A record that does not know the player's name (forgetAt == -1, nameKnown 0,
	// nameSrc 0) is left alone: a fade schedule only means something once the
	// name is known, and -1 is the "name unknown" sentinel the prompt and the
	// timeline clear rely on.
	bool Refresh(RE::Actor* a_actor, Record& a_record);

	// Game thread. Clears the in-memory bond cache (load / revert / generation change).
	// The captured name baseline is separate and is not cleared here.
	void Reset();

	// Game thread. Captures the name state restored by the loaded save (co-save
	// load plus mirror import) so a timeline clear keeps knowledge that already
	// existed at the save. Overwrites any previous baseline.
	void CaptureNameBaseline();

	// Game thread. Drops the baseline (new game / revert).
	void ClearNameBaseline();

	// Game thread. Removes one FormID from the baseline (record pruned).
	void ForgetNameBaseline(RE::FormID a_formId);

	// Game thread. Called when PublicGetTimelineState transitions to 3 (cleared).
	// Resets names learned after the captured baseline, keeping names known at
	// the load, external grants (nameSrc) and pinned records.
	void OnTimelineCleared();
}
