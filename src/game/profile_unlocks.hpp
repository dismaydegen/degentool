#pragma once

#include "profile_stats.hpp"

#include <bitset>
#include <cstring>
#include <new>
#include <vector>

namespace iw4::profile
{
	namespace unlock_detail
	{
		// Layout consumed by StructuredDataLookupInt/String in the current x64
		// engine. Lookup offsets are computed by the native path parser, including
		// its byte-to-bit conversion for arrays of bools.
		struct EnumIndex
		{
			const char* name;
			unsigned short index;
		};
		struct Enum
		{
			int count;
			const EnumIndex* indices;
		};
		struct Array
		{
			int countOrEnum;
			playerdata::Type element;
			int stride;
		};
		struct Definition
		{
			int version;
			unsigned checksum;
			int enumCount;
			const Enum* enums;
			int structCount;
			const void* structs;
			int indexedArrayCount;
			const Array* indexedArrays;
			int enumArrayCount;
			const Array* enumArrays;
			playerdata::Type root;
			int size;
		};
		static_assert(sizeof(EnumIndex) == 16 && offsetof(EnumIndex, index) == 8);
		static_assert(sizeof(Enum) == 16 && offsetof(Enum, indices) == 8);
		static_assert(sizeof(Array) == 16 && offsetof(Array, element) == 4);
		static_assert(offsetof(Definition, enums) == 16
			&& offsetof(Definition, indexedArrays) == 48
			&& offsetof(Definition, enumArrays) == 64
			&& offsetof(Definition, root) == 72
			&& offsetof(Definition, size) == 80);

		inline constexpr int maxDepth = 8;
		inline constexpr int maxTables = 4096;
		inline constexpr std::size_t maxLeaves = 16384;
		inline constexpr std::size_t maxNodes = 32768;
		inline constexpr std::size_t nameLimit = 256;

		struct Write
		{
			detail::ResolvedField field;
			int value;
		};

		inline bool validName(const char* name) noexcept
		{
			if (!name || !*name)
				return false;
			for (std::size_t length = 0; length < nameLimit; ++length)
			{
				if (!name[length])
					return true;
			}
			return false;
		}

		inline bool validTableIndex(int index, int count) noexcept
		{
			return count > 0 && count <= maxTables && index >= 0 && index < count;
		}

		class Collector
		{
		public:
			Collector(const EngineApi& api, const Definition& definition,
				const playerdata::StatsSource& source)
				: api_(api), definition_(definition), source_(source)
			{
			}

			bool collect(const char* root, int value)
			{
				path_[0] = root;
				const auto before = writes.size();
				return walk(1, value) && writes.size() > before;
			}

			std::vector<Write> writes;

		private:
			bool walk(int depth, int value)
			{
				if (depth <= 0 || depth > maxDepth || ++nodes_ > maxNodes)
					return false;
				playerdata::Lookup lookup{};
				api_.shared.initLookup(&definition_, &lookup);
				int consumed = 0;
				const bool scalar = api_.shared.parsePath(&lookup, path_.data(), depth, &consumed);
				if (consumed != depth || lookup.error || !lookup.type
					|| lookup.definition != &definition_ || lookup.offset < 0)
					return false;
				const int rawType = lookup.type->type;
				if (rawType == 6 || rawType == 7)
				{
					// Native ParsePath returns false with error==0 when all supplied
					// segments were consumed but the result is still a container.
					if (depth == maxDepth || lookup.offset >= source_.size)
						return false;
					const int tableIndex = lookup.type->indexOrSize;
					if (rawType == 6)
					{
						if (!definition_.indexedArrays || !validTableIndex(tableIndex, definition_.indexedArrayCount))
							return false;
						const auto& array = definition_.indexedArrays[tableIndex];
						if (array.countOrEnum <= 0 || static_cast<std::size_t>(array.countOrEnum) > maxLeaves
							|| array.stride <= 0)
							return false;
						for (int index = 0; index < array.countOrEnum; ++index)
						{
							char key[16]{};
							const int length = std::snprintf(key, sizeof(key), "%d", index);
							if (length <= 0 || length >= static_cast<int>(sizeof(key)))
								return false;
							path_[depth] = key;
							if (!walk(depth + 1, value))
								return false;
						}
						return true;
					}
					if (!definition_.enumArrays || !validTableIndex(tableIndex, definition_.enumArrayCount))
						return false;
					const auto& array = definition_.enumArrays[tableIndex];
					if (!definition_.enums || !validTableIndex(array.countOrEnum, definition_.enumCount)
						|| array.stride <= 0)
						return false;
					const auto& enumeration = definition_.enums[array.countOrEnum];
					if (!enumeration.indices || enumeration.count <= 0
						|| static_cast<std::size_t>(enumeration.count) > maxLeaves)
						return false;
					for (int index = 0; index < enumeration.count; ++index)
					{
						path_[depth] = enumeration.indices[index].name;
						if (!validName(path_[depth]) || !walk(depth + 1, value))
							return false;
					}
					return true;
				}
				// Each requested root must actually be an unlock array. Containers
				// (especially raw type 5) must never reach the integer setter.
				if (!scalar || depth == 1 || writes.size() >= maxLeaves)
					return false;
				Write write{};
				write.field.lookup = lookup;
				write.value = value;
				const int category = api_.getType(&lookup);
				switch (rawType)
				{
				case 0:
					if (category != 0) return false;
					write.field.kind = detail::NumericKind::Int;
					write.field.bitCount = 32;
					break;
				case 1:
					if (category != 0) return false;
					write.field.kind = detail::NumericKind::Byte;
					write.field.bitCount = 8;
					break;
				case 2:
					if (category != 1) return false;
					write.field.kind = detail::NumericKind::Bool;
					write.field.bitCount = 1;
					break;
				case 9:
					if (category != 4) return false;
					write.field.kind = detail::NumericKind::Short;
					write.field.bitCount = 16;
					break;
				default:
					return false;
				}
				write.field.firstBit = static_cast<std::size_t>(lookup.offset)
					* (rawType == 2 ? 1u : 8u);
				if (write.field.firstBit >= occupied_.size()
					|| write.field.bitCount > occupied_.size() - write.field.firstBit
					|| !detail::valueFits(write.field, value))
					return false;
				for (std::size_t bit = write.field.firstBit;
					bit < write.field.firstBit + write.field.bitCount; ++bit)
				{
					if (occupied_[bit])
						return false;
					occupied_[bit] = true;
				}
				writes.push_back(write);
				return true;
			}

			const EngineApi& api_;
			const Definition& definition_;
			const playerdata::StatsSource& source_;
			std::array<const char*, maxDepth> path_{};
			std::bitset<playerdata::statsSize * CHAR_BIT> occupied_{};
			std::size_t nodes_ = 0;
		};
	}

	// Call on the game thread with a loaded local profile. This is independent
	// of a hosted match; all roots and setters are checked before the first write.
	inline Result unlockAll(const EngineApi& api, int controller = 0) noexcept
	{
		if (!detail::hasWriters(api))
			return Result::Unavailable;
		if (controller < 0)
			return Result::InvalidValues;
		playerdata::StatsSource source{};
		if (!api.shared.getSource(&source, controller) || !source.data
			|| source.size != playerdata::statsSize)
			return Result::StatsUnavailable;
		const auto* definition = static_cast<const unlock_detail::Definition*>(
			api.shared.getDef("mp/playerdata.def", playerdata::statsSize));
		if (!definition || definition->size <= 0 || definition->size > source.size)
			return Result::InvalidSchema;
		try
		{
			unlock_detail::Collector collector(api, *definition, source);
			if (!collector.collect("iconUnlocked", 1)
				|| !collector.collect("titleUnlocked", 1)
				|| !collector.collect("killstreakUnlocked", 1)
				|| !collector.collect("challengeState", 255))
				return Result::InvalidSchema;
			for (auto& write : collector.writes)
			{
				if (detail::setNumber(api, write.field, nullptr, write.value) != 1)
					return Result::InvalidValues;
			}
			bool changed = false;
			for (auto& write : collector.writes)
			{
				const int status = detail::setNumber(api, write.field, &source, write.value);
				if (status == 0)
					changed = true;
				else if (status != 1)
				{
					if (changed)
						api.shared.markDirty(controller);
					return Result::WriteFailed;
				}
			}
			if (changed)
				api.shared.markDirty(controller);
			return changed ? Result::Applied : Result::Unchanged;
		}
		catch (const std::bad_alloc&)
		{
			return Result::Unavailable;
		}
	}
}
