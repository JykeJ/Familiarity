#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>

namespace fam
{
	struct Record
	{
		RE::FormID formId{ 0 };
		float firstMet{ 0.0f };   // GameDaysPassed + 1; 0 = never met
		float lastSpoke{ 0.0f };  // GameDaysPassed + 1; 0 = never spoken
		float forgetAt{ -1.0f };  // -1 = name unknown, 0 = known and never fades, >0 = GameDaysPassed + 1 day it fades
		std::uint16_t lines{ 0 };
		std::uint16_t convos{ 0 };
		std::uint8_t nameKnown{ 0 };
		std::uint8_t nameSrc{ 0 };
		std::uint8_t pinned{ 0 };
		std::string note;
		std::string metPlace;
	};

	std::unordered_map<RE::FormID, Record>& Records();
	std::mutex& RecordsMutex();
	std::uint64_t Generation();
	void BumpGeneration();

	Record& GetOrCreate(RE::FormID a_formId);  // caller holds RecordsMutex

	float NowDays();   // reads the GameDaysPassed global, fallback Calendar::GetDaysPassed()
}
