#pragma once

namespace fam::tracker
{
	void RegisterSkyrimNetCallbacks();  // after kDataLoaded
	void RegisterMenuSink();            // after kDataLoaded
	void Drain();                       // game thread; called from a posted task
}
