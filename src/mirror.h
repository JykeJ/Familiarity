#pragma once

namespace fam::mirror
{
	// Called on kSaveGame. Snapshots the records on the calling (main) thread,
	// builds the JSON payload, then writes it on a detached worker thread.
	// Safe to call from the main thread; a concurrent save skips the write.
	void Export();

	// Called on kPostLoadGame (game thread, after a save load). If the mirror
	// file for the current save has "import": true, applies its edited record
	// values to the in-memory records, projects them to StorageUtil, then clears
	// the flag (and stamps "importedAt") so it is not re-applied.
	void Import();
}
