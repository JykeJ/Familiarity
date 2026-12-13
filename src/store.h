#pragma once

#include "state.h"

namespace fam::store
{
	// Game thread only. Writes the prompt projection for one actor.
	void Project(RE::FormID a_formId, const Record& a_record);

	// Game thread only. Clears all five projection keys for one actor.
	void Clear(RE::FormID a_formId);

	// Game thread only. Projects every record (used after a load).
	void ProjectAll();

	// Game thread only. Writes the config-derived globals the prompt reads
	// (StorageUtil.SetIntValue(None, "Fam_Cfg_StrangerFallback", ...)).
	void ProjectConfig();

	// Dirty tracking: mark an actor for projection on the next flush.
	void MarkDirty(RE::FormID a_formId);
	void FlushDirty();   // game thread
}
