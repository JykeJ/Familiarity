// Familiarity - SKSE plugin entry point.
//
// At kDataLoaded this DLL resolves the SkyrimNet public API, registers the
// dialogue event callbacks that feed the familiarity tracker, and registers the
// dialogue-menu sink. The tracker records first meeting / last spoken / line and
// conversation counts per NPC, and projects a small subset into PapyrusUtil
// StorageUtil for the SkyrimNet character_bio submodule.

#include "bond.h"
#include "config.h"
#include "keys.h"
#include "mirror.h"
#include "rules.h"
#include "serialize.h"
#include "skyrimnet_bridge.h"
#include "store.h"
#include "tracker.h"

namespace
{
	void InitializeLogging()
	{
		auto path = logger::log_directory();
		if (!path) {
			SKSE::stl::report_and_fail("Familiarity: failed to find the SKSE log directory");
		}

		*path /= "Familiarity.log";

		auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(path->string(), true);
		auto log = std::make_shared<spdlog::logger>("Familiarity", std::move(sink));
		log->set_level(spdlog::level::debug);
		log->flush_on(spdlog::level::debug);
		spdlog::set_default_logger(std::move(log));
	}

	void OnDataLoaded()
	{
		fam::config::ApplyDashboardOverrides(true);
		if (fam::skyrimnet::Initialize()) {
			fam::tracker::RegisterSkyrimNetCallbacks();
		} else {
			logger::warn("Familiarity: SkyrimNet is not ready - tracker stays idle");
		}
		fam::tracker::RegisterMenuSink();
		fam::rules::Compile();
		// StorageUtil is PapyrusUtil, so the config flag is written regardless of
		// whether SkyrimNet resolved.
		fam::store::ProjectConfig();
	}

	void OnMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		if (!a_msg) {
			return;
		}
		switch (a_msg->type) {
		case SKSE::MessagingInterface::kDataLoaded:
			OnDataLoaded();
			break;
		case SKSE::MessagingInterface::kSaveGame:
			fam::mirror::Export();
			break;
		case SKSE::MessagingInterface::kNewGame:
			fam::keys::Reset();
			fam::config::ApplyDashboardOverrides(true);
			fam::store::ProjectConfig();
			fam::bond::ClearNameBaseline();
			break;
		case SKSE::MessagingInterface::kPostLoadGame:
			fam::keys::Reset();
			fam::config::ApplyDashboardOverrides(true);
			fam::store::ProjectConfig();
			fam::mirror::Import();
			fam::bond::CaptureNameBaseline();
			break;
		default:
			break;
		}
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse);
	InitializeLogging();

	logger::info("Familiarity v{} loading", "0.1.0");

	fam::config::Load();
	fam::serialize::Register();

	if (auto* messaging = SKSE::GetMessagingInterface()) {
		messaging->RegisterListener(OnMessage);
	} else {
		logger::error("Familiarity: no messaging interface");
	}

	return true;
}
