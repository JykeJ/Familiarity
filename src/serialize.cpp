#include "serialize.h"

#include "bond.h"
#include "metrics.h"
#include "state.h"
#include "store.h"

#include <algorithm>
#include <mutex>
#include <utility>
#include <vector>

namespace fam::serialize
{
	namespace
	{
		constexpr std::uint32_t kSerializationID = 'FAML';
		constexpr std::uint32_t kRecordRecords   = 'REC1';
		constexpr std::uint32_t kRecordVersion   = 1;

		constexpr std::uint16_t kMaxStringLen = 4096;
		constexpr std::uint32_t kMaxRecords   = 100000;

		template <class T>
		bool ReadPod(SKSE::SerializationInterface* a_intfc, T& a_out)
		{
			return a_intfc->ReadRecordData(a_out) == sizeof(T);
		}

		void WriteString(SKSE::SerializationInterface* a_intfc, const std::string& a_str)
		{
			const std::uint16_t len = static_cast<std::uint16_t>(
				std::min<std::size_t>(a_str.size(), kMaxStringLen));
			a_intfc->WriteRecordData(len);
			if (len != 0) {
				a_intfc->WriteRecordData(a_str.data(), len);
			}
		}

		bool ReadString(SKSE::SerializationInterface* a_intfc, std::string& a_out)
		{
			std::uint16_t len = 0;
			if (!ReadPod(a_intfc, len)) {
				return false;
			}
			if (len > kMaxStringLen) {
				logger::warn("Familiarity serialize: co-save string length {} over cap", len);
				return false;
			}
			a_out.resize(len);
			if (len != 0 && a_intfc->ReadRecordData(a_out.data(), len) != len) {
				a_out.clear();
				return false;
			}
			return true;
		}

		void SaveCallback(SKSE::SerializationInterface* a_intfc)
		{
			metrics::Scope metricsScope("co-save save");

			std::lock_guard lock(RecordsMutex());

			if (!a_intfc->OpenRecord(kRecordRecords, kRecordVersion)) {
				logger::error("Familiarity serialize: OpenRecord(REC1) failed");
				return;
			}

			const auto& map = Records();
			const std::uint32_t count = static_cast<std::uint32_t>(map.size());
			a_intfc->WriteRecordData(count);

			for (const auto& [id, record] : map) {
				(void)id;
				a_intfc->WriteRecordData(record.formId);
				a_intfc->WriteRecordData(record.firstMet);
				a_intfc->WriteRecordData(record.lastSpoke);
				a_intfc->WriteRecordData(record.forgetAt);
				a_intfc->WriteRecordData(record.lines);
				a_intfc->WriteRecordData(record.convos);
				a_intfc->WriteRecordData(record.nameKnown);
				a_intfc->WriteRecordData(record.nameSrc);
				a_intfc->WriteRecordData(record.pinned);
				WriteString(a_intfc, record.note);
				WriteString(a_intfc, record.metPlace);
			}
		}

		void LoadCallback(SKSE::SerializationInterface* a_intfc)
		{
			{
				std::lock_guard lock(RecordsMutex());
				Records().clear();
			}

			{
				metrics::Scope metricsScope("co-save load");

				std::uint32_t type = 0;
				std::uint32_t version = 0;
				std::uint32_t length = 0;
				while (a_intfc->GetNextRecordInfo(type, version, length)) {
					if (type != kRecordRecords) {
						continue;
					}
					if (version != kRecordVersion) {
						logger::warn("Familiarity serialize: skipping REC1 record v{}", version);
						continue;
					}

					std::uint32_t count = 0;
					if (!ReadPod(a_intfc, count)) {
						break;
					}
					if (count > kMaxRecords) {
						logger::warn("Familiarity serialize: co-save record count {} over cap", count);
						break;
					}

					for (std::uint32_t i = 0; i < count; ++i) {
						Record record;
						if (!ReadPod(a_intfc, record.formId) ||
							!ReadPod(a_intfc, record.firstMet) ||
							!ReadPod(a_intfc, record.lastSpoke) ||
							!ReadPod(a_intfc, record.forgetAt) ||
							!ReadPod(a_intfc, record.lines) ||
							!ReadPod(a_intfc, record.convos) ||
							!ReadPod(a_intfc, record.nameKnown) ||
							!ReadPod(a_intfc, record.nameSrc) ||
							!ReadPod(a_intfc, record.pinned) ||
							!ReadString(a_intfc, record.note) ||
							!ReadString(a_intfc, record.metPlace)) {
							logger::warn("Familiarity serialize: truncated record; aborting load");
							break;
						}

						RE::FormID remapped = 0;
						if (record.formId != 0 && a_intfc->ResolveFormID(record.formId, remapped) && remapped != 0) {
							record.formId = remapped;
						} else {
							continue;
						}

						std::lock_guard lock(RecordsMutex());
						Records()[record.formId] = std::move(record);
					}
				}
			}

			BumpGeneration();

			// Projection touches the VM, so it happens on the game thread after
			// the load finishes.
			if (auto* taskInterface = SKSE::GetTaskInterface()) {
				taskInterface->AddTask([]() { store::ProjectAll(); });
			}
		}

		void RevertCallback(SKSE::SerializationInterface*)
		{
			{
				std::lock_guard lock(RecordsMutex());
				Records().clear();
			}
			BumpGeneration();
			bond::ClearNameBaseline();
		}
	}

	void Register()
	{
		auto* ser = SKSE::GetSerializationInterface();
		if (!ser) {
			logger::error("Familiarity serialize: no serialization interface");
			return;
		}
		ser->SetUniqueID(kSerializationID);
		ser->SetSaveCallback(&SaveCallback);
		ser->SetLoadCallback(&LoadCallback);
		ser->SetRevertCallback(&RevertCallback);
		logger::info("Familiarity serialize: co-save registered (FAML/REC1 v{})", kRecordVersion);
	}
}
