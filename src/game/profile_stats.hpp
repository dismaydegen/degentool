#pragma once

#include "playerdata.hpp"

#include <array>
#include <cerrno>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace iw4::profile
{
	inline constexpr int directFieldCount = 9;
	inline constexpr int teamTimeFieldCount = 3;
	inline constexpr int fieldCount = directFieldCount + 1;
	inline constexpr int timePlayedIndex = directFieldCount;
	inline constexpr const char* directFieldNames[directFieldCount] = {
		"wins", "losses", "ties", "winStreak", "kills", "headshots", "assists",
		"killStreak", "deaths"
	};
	inline constexpr const char* teamTimeFieldNames[teamTimeFieldCount] = {
		"timePlayedAllies", "timePlayedOpfor", "timePlayedOther"
	};
	using Values = std::array<int, fieldCount>;

	enum class Result
	{
		None,
		Loaded,
		Applied,
		Unchanged,
		Unavailable,
		StatsUnavailable,
		InvalidValues,
		InvalidSchema,
		WriteFailed,
		RankTableUnavailable
	};

	struct EngineApi
	{
		playerdata::EngineApi shared{};
		int (*getType)(const playerdata::Lookup*) = nullptr;
		int (*getInt)(const playerdata::Lookup*, const playerdata::StatsSource*) = nullptr;
		unsigned char (*getBool)(const playerdata::Lookup*, const playerdata::StatsSource*) = nullptr;
		short (*getShort)(const playerdata::Lookup*, const playerdata::StatsSource*) = nullptr;
		int (*setInt)(playerdata::Lookup*, playerdata::StatsSource*,
			unsigned char* dirtyMask, int value) = nullptr;
		int (*setBool)(playerdata::Lookup*, playerdata::StatsSource*,
			unsigned char* dirtyMask, int value) = nullptr;
		int (*setShort)(playerdata::Lookup*, playerdata::StatsSource*,
			unsigned char* dirtyMask, int value) = nullptr;
		void (*getStringTable)(const char*, void**) = nullptr;
		const char* (*lookupStringTable)(void*, int, const char*, int) = nullptr;
	};

	namespace detail
	{
		enum class NumericKind
		{
			Int,
			Byte,
			Bool,
			Short
		};

		struct ResolvedField
		{
			playerdata::Lookup lookup{};
			NumericKind kind = NumericKind::Int;
			std::size_t firstBit = 0;
			std::size_t bitCount = 0;
		};

		inline bool hasLookupApi(const EngineApi& api) noexcept
		{
			return api.shared.getSource && api.shared.getDef && api.shared.initLookup
				&& api.shared.parsePath && api.getType;
		}

		inline bool hasReaders(const EngineApi& api) noexcept
		{
			return hasLookupApi(api) && api.getInt && api.getBool && api.getShort;
		}

		inline bool hasWriters(const EngineApi& api) noexcept
		{
			return hasLookupApi(api) && api.setInt && api.setBool && api.setShort
				&& api.shared.markDirty;
		}

		inline Result open(const EngineApi& api, const void*& definition,
			playerdata::StatsSource& source) noexcept
		{
			if (!api.shared.getSource(&source, 0) || !source.data
				|| source.size != playerdata::statsSize)
			{
				return Result::StatsUnavailable;
			}

			definition = api.shared.getDef("mp/playerdata.def", playerdata::statsSize);
			return definition ? Result::None : Result::InvalidSchema;
		}

		inline bool resolve(const EngineApi& api, const void* definition,
			const playerdata::StatsSource& source, const char* name,
			ResolvedField& out) noexcept
		{
			playerdata::Lookup lookup{};
			api.shared.initLookup(definition, &lookup);
			const char* path[] = { name };
			int consumed = 0;
			if (!api.shared.parsePath(&lookup, path, 1, &consumed) || consumed != 1
				|| lookup.error != 0 || !lookup.type)
			{
				return false;
			}

			const int rawType = lookup.type->type;
			const int typeClass = api.getType(&lookup);
			out.lookup = lookup;
			switch (typeClass)
			{
			case 0:
				if (rawType == 0)
				{
					out.kind = NumericKind::Int;
					out.bitCount = sizeof(int) * CHAR_BIT;
				}
				else if (rawType == 1 || rawType == 5 || rawType == 6 || rawType == 7)
				{
					out.kind = NumericKind::Byte;
					out.bitCount = CHAR_BIT;
				}
				else
				{
					return false;
				}
				break;
			case 1:
				if (rawType != 2)
				{
					return false;
				}
				out.kind = NumericKind::Bool;
				out.bitCount = 1;
				break;
			case 4:
				if (rawType != 9)
				{
					return false;
				}
				out.kind = NumericKind::Short;
				out.bitCount = sizeof(short) * CHAR_BIT;
				break;
			default:
				return false;
			}

			if (lookup.offset < 0 || source.size <= 0)
			{
				return false;
			}

			const auto sourceSize = static_cast<std::size_t>(source.size);
			if (out.kind == NumericKind::Bool)
			{
				out.firstBit = static_cast<std::size_t>(lookup.offset);
				const auto availableBits = sourceSize * CHAR_BIT;
				return out.firstBit < availableBits;
			}

			const auto byteOffset = static_cast<std::size_t>(lookup.offset);
			const auto byteCount = out.bitCount / CHAR_BIT;
			if (byteOffset > sourceSize || byteCount > sourceSize - byteOffset
				|| byteOffset > (std::numeric_limits<std::size_t>::max)() / CHAR_BIT)
			{
				return false;
			}
			out.firstBit = byteOffset * CHAR_BIT;
			return true;
		}

		template <std::size_t Count>
		inline bool nonOverlapping(const std::array<ResolvedField, Count>& fields) noexcept
		{
			for (std::size_t field = 0; field < Count; ++field)
			{
				const auto fieldEnd = fields[field].firstBit + fields[field].bitCount;
				for (std::size_t previous = 0; previous < field; ++previous)
				{
					const auto previousEnd = fields[previous].firstBit + fields[previous].bitCount;
					if (fields[field].firstBit < previousEnd
						&& fields[previous].firstBit < fieldEnd)
					{
						return false;
					}
				}
			}
			return true;
		}

		inline bool readNumber(const EngineApi& api, const ResolvedField& field,
			const playerdata::StatsSource& source, int& value) noexcept
		{
			switch (field.kind)
			{
			case NumericKind::Int:
			case NumericKind::Byte:
				value = api.getInt(&field.lookup, &source);
				return true;
			case NumericKind::Bool:
				value = api.getBool(&field.lookup, &source) ? 1 : 0;
				return true;
			case NumericKind::Short:
				value = api.getShort(&field.lookup, &source);
				return true;
			}
			return false;
		}

		inline bool valueFits(const ResolvedField& field, int value) noexcept
		{
			switch (field.kind)
			{
			case NumericKind::Int:
				return true;
			case NumericKind::Byte:
				return value >= 0 && value <= UCHAR_MAX;
			case NumericKind::Bool:
				return value == 0 || value == 1;
			case NumericKind::Short:
				return value >= SHRT_MIN && value <= SHRT_MAX;
			}
			return false;
		}

		inline int setNumber(const EngineApi& api, ResolvedField& field,
			playerdata::StatsSource* source, int value) noexcept
		{
			switch (field.kind)
			{
			case NumericKind::Int:
			case NumericKind::Byte:
				return api.setInt(&field.lookup, source, nullptr, value);
			case NumericKind::Bool:
				return api.setBool(&field.lookup, source, nullptr, value);
			case NumericKind::Short:
				return api.setShort(&field.lookup, source, nullptr, value);
			}
			return 2;
		}

		template <std::size_t Count>
		inline Result commit(const EngineApi& api, playerdata::StatsSource& source,
			std::array<ResolvedField, Count>& fields,
			const std::array<int, Count>& values) noexcept
		{
			for (std::size_t field = 0; field < Count; ++field)
			{
				if (!valueFits(fields[field], values[field])
					|| setNumber(api, fields[field], nullptr, values[field]) != 1)
				{
					return Result::InvalidValues;
				}
			}

			bool changed = false;
			for (std::size_t field = 0; field < Count; ++field)
			{
				const int status = setNumber(api, fields[field], &source, values[field]);
				if (status == 0)
				{
					changed = true;
				}
				else if (status != 1)
				{
					if (changed)
					{
						api.shared.markDirty(0);
					}
					return Result::WriteFailed;
				}
			}

			if (changed)
			{
				api.shared.markDirty(0);
			}
			return changed ? Result::Applied : Result::Unchanged;
		}

		inline bool parseNonnegativeDecimal(const char* text, int& value) noexcept
		{
			if (!text || !*text)
			{
				return false;
			}
			for (const char* cursor = text; *cursor; ++cursor)
			{
				if (*cursor < '0' || *cursor > '9')
				{
					return false;
				}
			}

			errno = 0;
			char* end = nullptr;
			const long parsed = std::strtol(text, &end, 10);
			if (errno == ERANGE || !end || *end || parsed < 0 || parsed > INT_MAX)
			{
				return false;
			}
			value = static_cast<int>(parsed);
			return true;
		}

		inline Result rankExperience(const EngineApi& api, int rank, int& experience) noexcept
		{
			if (rank < 1 || rank > 70)
			{
				return Result::InvalidValues;
			}
			if (!api.getStringTable || !api.lookupStringTable)
			{
				return Result::Unavailable;
			}

			void* table = nullptr;
			api.getStringTable("mp/rankTable.csv", &table);
			if (!table)
			{
				return Result::RankTableUnavailable;
			}

			int maxRank = 0;
			if (!parseNonnegativeDecimal(api.lookupStringTable(table, 0, "maxrank", 1), maxRank))
			{
				return Result::RankTableUnavailable;
			}
			const int rankIndex = rank - 1;
			if (rankIndex > maxRank)
			{
				return Result::InvalidValues;
			}

			char key[16]{};
			const int length = std::snprintf(key, sizeof(key), "%d", rankIndex);
			if (length <= 0 || length >= static_cast<int>(sizeof(key)))
			{
				return Result::InvalidValues;
			}
			if (!parseNonnegativeDecimal(api.lookupStringTable(table, 0, key, 2), experience))
			{
				return Result::RankTableUnavailable;
			}
			return Result::None;
		}

		inline Result saveScalar(const EngineApi& api, const char* name, int value) noexcept
		{
			if (!hasWriters(api))
			{
				return Result::Unavailable;
			}

			playerdata::StatsSource source{};
			const void* definition = nullptr;
			const Result opened = open(api, definition, source);
			if (opened != Result::None)
			{
				return opened;
			}

			std::array<ResolvedField, 1> fields{};
			if (!resolve(api, definition, source, name, fields[0]))
			{
				return Result::InvalidSchema;
			}
			return commit(api, source, fields, std::array<int, 1>{ value });
		}
	}

	// Native profile access must run on the game thread. Each operation resolves
	// every field before touching the source and notifies the engine once if data changes.
	inline Result load(const EngineApi& api, Values& out) noexcept
	{
		if (!detail::hasReaders(api))
		{
			return Result::Unavailable;
		}

		playerdata::StatsSource source{};
		const void* definition = nullptr;
		const Result opened = detail::open(api, definition, source);
		if (opened != Result::None)
		{
			return opened;
		}

		constexpr std::size_t resolvedCount = directFieldCount + teamTimeFieldCount;
		std::array<detail::ResolvedField, resolvedCount> fields{};
		for (int field = 0; field < directFieldCount; ++field)
		{
			if (!detail::resolve(api, definition, source, directFieldNames[field], fields[field]))
			{
				return Result::InvalidSchema;
			}
		}
		for (int field = 0; field < teamTimeFieldCount; ++field)
		{
			if (!detail::resolve(api, definition, source, teamTimeFieldNames[field],
				fields[directFieldCount + field]))
			{
				return Result::InvalidSchema;
			}
		}
		if (!detail::nonOverlapping(fields))
		{
			return Result::InvalidSchema;
		}

		Values values{};
		for (int field = 0; field < directFieldCount; ++field)
		{
			detail::readNumber(api, fields[field], source, values[field]);
		}

		std::int64_t total = 0;
		for (int field = 0; field < teamTimeFieldCount; ++field)
		{
			int component = 0;
			detail::readNumber(api, fields[directFieldCount + field], source, component);
			if (component < 0)
			{
				return Result::InvalidSchema;
			}
			total += component;
		}
		if (total > INT_MAX)
		{
			return Result::InvalidSchema;
		}

		values[timePlayedIndex] = static_cast<int>(total);
		out = values;
		return Result::Loaded;
	}

	inline Result save(const EngineApi& api, const Values& values) noexcept
	{
		for (const int value : values)
		{
			if (value < 0)
			{
				return Result::InvalidValues;
			}
		}
		if (!detail::hasReaders(api) || !detail::hasWriters(api))
		{
			return Result::Unavailable;
		}

		playerdata::StatsSource source{};
		const void* definition = nullptr;
		const Result opened = detail::open(api, definition, source);
		if (opened != Result::None)
		{
			return opened;
		}

		constexpr std::size_t writeCount = directFieldCount + teamTimeFieldCount;
		std::array<detail::ResolvedField, writeCount> fields{};
		for (int field = 0; field < directFieldCount; ++field)
		{
			if (!detail::resolve(api, definition, source, directFieldNames[field], fields[field]))
			{
				return Result::InvalidSchema;
			}
		}
		for (int field = 0; field < teamTimeFieldCount; ++field)
		{
			if (!detail::resolve(api, definition, source, teamTimeFieldNames[field],
				fields[directFieldCount + field]))
			{
				return Result::InvalidSchema;
			}
		}
		if (!detail::nonOverlapping(fields))
		{
			return Result::InvalidSchema;
		}

		std::array<int, writeCount> writeValues{};
		for (int field = 0; field < directFieldCount; ++field)
		{
			writeValues[field] = values[field];
		}

		int allies = 0;
		int opfor = 0;
		detail::readNumber(api, fields[directFieldCount], source, allies);
		detail::readNumber(api, fields[directFieldCount + 1], source, opfor);
		if (allies < 0 || opfor < 0)
		{
			return Result::InvalidSchema;
		}
		const auto retained = static_cast<std::int64_t>(allies) + opfor;
		if (retained <= values[timePlayedIndex])
		{
			writeValues[directFieldCount] = allies;
			writeValues[directFieldCount + 1] = opfor;
			writeValues[directFieldCount + 2] =
				values[timePlayedIndex] - static_cast<int>(retained);
		}
		else
		{
			writeValues[directFieldCount] = 0;
			writeValues[directFieldCount + 1] = 0;
			writeValues[directFieldCount + 2] = values[timePlayedIndex];
		}

		return detail::commit(api, source, fields, writeValues);
	}

	inline Result savePrestige(const EngineApi& api, int prestige) noexcept
	{
		if (prestige < 0 || prestige > 11)
		{
			return Result::InvalidValues;
		}
		return detail::saveScalar(api, "prestige", prestige);
	}

	inline Result saveRank(const EngineApi& api, int rank) noexcept
	{
		int experience = 0;
		const Result lookup = detail::rankExperience(api, rank, experience);
		if (lookup != Result::None)
		{
			return lookup;
		}
		return detail::saveScalar(api, "experience", experience);
	}
}
