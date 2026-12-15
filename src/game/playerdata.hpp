#pragma once

#include <cstddef>
#include <cstring>

namespace iw4::playerdata
{
	inline constexpr int statsSize = 0x1FFC;
	inline constexpr int slotCount = 3;
	inline constexpr std::size_t nameCapacity = 64;

	struct Type
	{
		int type;
		int indexOrSize;
	};

	struct Lookup
	{
		const void* definition;
		const Type* type;
		int offset;
		int error;
	};

	struct StatsSource
	{
		void* data;
		int size;
	};

	static_assert(sizeof(void*) == 8, "The playerdata bindings require the x64 ABI.");
	static_assert(sizeof(Type) == 8 && offsetof(Type, indexOrSize) == 4);
	static_assert(sizeof(Lookup) == 24 && offsetof(Lookup, type) == 8
		&& offsetof(Lookup, offset) == 16 && offsetof(Lookup, error) == 20);
	static_assert(sizeof(StatsSource) == 16 && offsetof(StatsSource, size) == 8);

	struct Selection
	{
		unsigned mask = 0;
		char names[slotCount][nameCapacity]{};
	};

	enum class Result
	{
		None,
		Applied,
		Unchanged,
		Unavailable,
		StatsUnavailable,
		InvalidSelection,
		InvalidSchema,
		WriteFailed
	};

	struct EngineApi
	{
		bool (*getSource)(StatsSource*, int controller) = nullptr;
		const void* (*getDef)(const char*, unsigned capacity) = nullptr;
		void (*initLookup)(const void*, Lookup*) = nullptr;
		bool (*parsePath)(Lookup*, const char* const*, int, int*) = nullptr;
		int (*setField)(Lookup*, StatsSource*, unsigned char* dirtyMask, const char*) = nullptr;
		void (*markDirty)(int controller) = nullptr;
	};

	// Run on the game thread, where the native stats source and definition remain
	// stable across lookup, validation, and commit. The local-client/controller
	// mapping in this executable selects controller 0.
	inline Result apply(const EngineApi& api, const Selection& selection) noexcept
	{
		if (!api.getSource || !api.getDef || !api.initLookup || !api.parsePath
			|| !api.setField || !api.markDirty)
		{
			return Result::Unavailable;
		}

		constexpr unsigned validMask = (1u << slotCount) - 1u;
		if (selection.mask == 0 || (selection.mask & ~validMask) != 0)
		{
			return Result::InvalidSelection;
		}
		for (int slot = 0; slot < slotCount; ++slot)
		{
			if ((selection.mask & (1u << slot)) != 0
				&& (selection.names[slot][0] == '\0'
					|| !std::memchr(selection.names[slot], '\0', nameCapacity)))
			{
				return Result::InvalidSelection;
			}
		}

		constexpr int controller = 0;
		StatsSource source{};
		if (!api.getSource(&source, controller) || !source.data || source.size != statsSize)
		{
			return Result::StatsUnavailable;
		}
		const void* definition = api.getDef("mp/playerdata.def", statsSize);
		if (!definition)
		{
			return Result::InvalidSchema;
		}

		Lookup lookups[slotCount]{};
		for (int slot = 0; slot < slotCount; ++slot)
		{
			if ((selection.mask & (1u << slot)) == 0)
			{
				continue;
			}
			auto& lookup = lookups[slot];
			api.initLookup(definition, &lookup);
			const char index[] = { static_cast<char>('0' + slot), '\0' };
			const char* path[] = { "killstreaks", index };
			int consumed = 0;
			if (!api.parsePath(&lookup, path, 2, &consumed) || consumed != 2
				|| lookup.error != 0 || !lookup.type || lookup.type->type != 4
				|| lookup.offset < 0 || lookup.offset > source.size - 2)
			{
				return Result::InvalidSchema;
			}
			// Native enum fields occupy two bytes; selected paths must not alias.
			for (int previous = 0; previous < slot; ++previous)
			{
				if ((selection.mask & (1u << previous)) != 0
					&& lookup.offset < lookups[previous].offset + 2
					&& lookups[previous].offset < lookup.offset + 2)
				{
					return Result::InvalidSchema;
				}
			}
		}

		// The native setter accepts a null source to validate the enum name
		// without writing. Validate every requested slot before any real write.
		for (int slot = 0; slot < slotCount; ++slot)
		{
			if ((selection.mask & (1u << slot)) != 0
				&& api.setField(&lookups[slot], nullptr, nullptr, selection.names[slot]) != 1)
			{
				return Result::InvalidSelection;
			}
		}

		bool changed = false;
		for (int slot = 0; slot < slotCount; ++slot)
		{
			if ((selection.mask & (1u << slot)) == 0)
			{
				continue;
			}
			const int result = api.setField(&lookups[slot], &source, nullptr, selection.names[slot]);
			if (result == 0)
			{
				changed = true;
			}
			else if (result != 1)
			{
				if (changed)
				{
					api.markDirty(controller);
				}
				return Result::WriteFailed;
			}
		}
		if (changed)
		{
			api.markDirty(controller);
		}
		return changed ? Result::Applied : Result::Unchanged;
	}
}
