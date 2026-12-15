#pragma once

#include "profile_stats.hpp"

#include <array>

namespace iw4::profile
{
	// Run on Com_Frame, using the same guarded native bindings as killstreaks.
	// NEW MCP :13337 (x64) SetField RVA 0x1F8F90 has the unique pattern:
	// 48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 57 48 83 EC 20 49 8B D9 49 8B F0
	// OLD MCP :13338 (x86) wrote DWORD 0x00050060 at 0x1B8BB7C, 0x1B8BBBC,
	// 0x1B8BBFC, 0x1B8BC7C, 0x1B8BCFC and 0x1B8BD3C. Schema v155 decodes these
	// as perks[4]=specialty_copycat (0x60), specialGrenade=deserteaglegold (0x05):
	// stats 0x1B8AF60 + customClasses 0xBBB + classIndex*0x40 + 0x21.
	// Thus this is the original tactical-slot trick, not a secondary weapon edit.
	// Resolve the two enum names in the loaded definition instead of assuming its
	// offsets or numeric IDs. Each enum occupies two bytes in the x64 setter too.
	inline Result goldDeagleClasses(const playerdata::EngineApi& api) noexcept
	{
		if (!api.getSource || !api.getDef || !api.initLookup || !api.parsePath
			|| !api.setField || !api.markDirty)
			return Result::Unavailable;

		playerdata::StatsSource source{};
		if (!api.getSource(&source, 0) || !source.data || source.size != playerdata::statsSize)
			return Result::StatsUnavailable;
		const void* definition = api.getDef("mp/playerdata.def", playerdata::statsSize);
		if (!definition)
			return Result::InvalidSchema;

		// Preserve the original button's six classes (one-based 2, 3, 4, 6, 8, 9).
		constexpr const char* classes[] = { "1", "2", "3", "5", "7", "8" };
		constexpr const char* values[] = { "specialty_copycat", "deserteaglegold" };
		constexpr std::size_t classFieldCount = sizeof(values) / sizeof(values[0]);
		constexpr std::size_t writeCount = sizeof(classes) / sizeof(classes[0]) * classFieldCount;
		std::array<playerdata::Lookup, writeCount> lookups{};
		for (std::size_t write = 0; write < lookups.size(); ++write)
		{
			auto& lookup = lookups[write];
			api.initLookup(definition, &lookup);
			const bool perk = write % classFieldCount == 0;
			const char* path[] = { "customClasses", classes[write / classFieldCount],
				perk ? "perks" : "specialGrenade", "4" };
			const int pathCount = perk ? 4 : 3;
			int consumed = 0;
			if (!api.parsePath(&lookup, path, pathCount, &consumed) || consumed != pathCount
				|| lookup.error || lookup.definition != definition || !lookup.type
				|| lookup.type->type != 4 || lookup.offset < 0 || lookup.offset > source.size - 2)
				return Result::InvalidSchema;
			for (std::size_t previous = 0; previous < write; ++previous)
			{
				if (lookup.offset < lookups[previous].offset + 2
					&& lookups[previous].offset < lookup.offset + 2)
					return Result::InvalidSchema;
			}
		}

		// SetField with a null source validates the enum without changing data.
		// Resolve every path and validate every value before the first commit.
		for (std::size_t write = 0; write < lookups.size(); ++write)
		{
			if (api.setField(&lookups[write], nullptr, nullptr, values[write % classFieldCount]) != 1)
				return Result::InvalidValues;
		}

		bool changed = false;
		for (std::size_t write = 0; write < lookups.size(); ++write)
		{
			const int status = api.setField(&lookups[write], &source, nullptr, values[write % classFieldCount]);
			if (status == 0)
				changed = true;
			else if (status != 1)
			{
				if (changed)
					api.markDirty(0);
				return Result::WriteFailed;
			}
		}
		if (changed)
			api.markDirty(0);
		return changed ? Result::Applied : Result::Unchanged;
	}
}
