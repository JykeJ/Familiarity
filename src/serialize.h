#pragma once

namespace fam::serialize
{
	// Register the SKSE co-save callbacks (unique id 'FAML', record 'REC1' v1).
	// Call once from SKSEPluginLoad.
	void Register();
}
