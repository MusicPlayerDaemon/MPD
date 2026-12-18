// SPDX-License-Identifier: BSD-2-Clause
// Copyright CM4all GmbH
// author: Max Kellermann <max.kellermann@ionos.com>

#include "ISO8601.hxx"
#include "Convert.hxx"
#include "Math.hxx"
#include "util/CharUtil.hxx"
#include "util/StringBuffer.hxx"

#include <cassert>
#include <cstdlib>
#include <stdexcept>

static std::size_t
FormatISO8601(std::span<char> dest, const struct tm &tm) noexcept
{
	return strftime(dest.data(), dest.size(),
#ifdef _WIN32
			"%Y-%m-%dT%H:%M:%SZ",
#else
			"%FT%TZ",
#endif
			&tm);
}

StringBuffer<64>
FormatISO8601(const struct tm &tm) noexcept
{
	StringBuffer<64> buffer;
	FormatISO8601(buffer, tm);
	return buffer;
}

StringBuffer<64>
FormatISO8601(std::chrono::system_clock::time_point tp)
{
	return FormatISO8601(GmTime(tp));
}

/**
 * Parse exactly @n decimal digits.  On success, advance @s and store
 * the result in @value_r; on error, leave @s unchanged and return
 * false.
 */
static bool
ParseDigits(const char *&s, unsigned n, unsigned &value_r) noexcept
{
	unsigned value = 0;

	for (unsigned i = 0; i < n; ++i) {
		if (!IsDigitASCII(s[i]))
			return false;

		value = value * 10 + static_cast<unsigned>(s[i] - '0');
	}

	s += n;
	value_r = value;
	return true;
}

static std::pair<unsigned, unsigned>
ParseTimeZoneOffsetRaw(const char *&s)
{
	char *endptr;
	unsigned long value = std::strtoul(s, &endptr, 10);
	if (endptr == s + 4) {
		s = endptr;
		return {value / 100, value % 100};
	} else if (endptr == s + 2) {
		s = endptr;

		unsigned hours = value, minutes = 0;
		if (*s == ':') {
			++s;
			minutes = std::strtoul(s, &endptr, 10);
			if (endptr != s + 2)
				throw std::invalid_argument("Failed to parse time zone offset");

			s = endptr;
		}

		return {hours, minutes};
	} else
		throw std::invalid_argument("Failed to parse time zone offset");
}

static std::chrono::system_clock::duration
ParseTimeZoneOffset(const char *&s)
{
	assert(*s == '+' || *s == '-');

	bool negative = *s == '-';
	++s;

	auto raw = ParseTimeZoneOffsetRaw(s);
	if (raw.first > 13)
		throw std::invalid_argument("Time offset hours out of range");

	if (raw.second >= 60)
		throw std::invalid_argument("Time offset minutes out of range");

	std::chrono::system_clock::duration d = std::chrono::hours(raw.first);
	d += std::chrono::minutes(raw.second);

	if (negative)
		d = -d;

	return d;
}

static const char *
ParseTimeOfDay(const char *s, struct tm &tm,
	       std::chrono::system_clock::duration &precision) noexcept
{
	unsigned value;

	/* parse the hour */
	if (!ParseDigits(s, 2, value))
		return nullptr;

	tm.tm_hour = static_cast<int>(value);
	precision = std::chrono::hours(1);

	if (*s == ':') {
		/* with field separators: now a minute must follow */

		++s;

		if (!ParseDigits(s, 2, value))
			return nullptr;

		tm.tm_min = static_cast<int>(value);
		precision = std::chrono::minutes(1);

		/* the "seconds" field is optional */
		if (*s != ':')
			return s;

		++s;

		if (!ParseDigits(s, 2, value))
			return nullptr;

		tm.tm_sec = static_cast<int>(value);
		precision = std::chrono::seconds(1);
		return s;
	}

	/* without field separators */

	if (!ParseDigits(s, 2, value))
		return s;

	tm.tm_min = static_cast<int>(value);
	precision = std::chrono::minutes(1);

	if (!ParseDigits(s, 2, value))
		return s;

	tm.tm_sec = static_cast<int>(value);
	precision = std::chrono::seconds(1);
	return s;
}

static void
ParseDate(const char *&s, struct tm &tm)
{
	const char *p = s;
	unsigned year, month, day;

	if (ParseDigits(p, 4, year) && *p == '-' &&
	    ParseDigits(p, 2, month) && *p == '-' &&
	    ParseDigits(p, 2, day)) {
		/* with field separators */
		s = p;
	} else {
		/* try without field separators */
		p = s;
		if (!(ParseDigits(p, 4, year) &&
		      ParseDigits(p, 2, month) &&
		      ParseDigits(p, 2, day)))
			throw std::invalid_argument("Failed to parse date");

		s = p;
	}

	tm.tm_year = static_cast<int>(year) - 1900;
	tm.tm_mon = static_cast<int>(month) - 1;
	tm.tm_mday = static_cast<int>(day);
}

std::pair<std::chrono::system_clock::time_point,
	  std::chrono::system_clock::duration>
ParseISO8601(const char *s)
{
	assert(s != nullptr);

	struct tm tm{};

	/* full month */
	{
		const char *p = s;
		unsigned year, month;

		if (ParseDigits(p, 4, year) && *p == '-' &&
		    ParseDigits(p, 2, month) && *p == 0) {
			tm.tm_year = static_cast<int>(year) - 1900;
			tm.tm_mon = static_cast<int>(month) - 1;
			tm.tm_mday = 1;
			const auto start = TimeGm(tm);
			EndOfMonth(tm);
			const auto end = TimeGm(tm);
			return {start, end - start};
		}
	}

	ParseDate(s, tm);

	std::chrono::system_clock::duration precision = std::chrono::hours(24);

	/* parse the time of day */
	if (*s == 'T') {
		++s;

		s = ParseTimeOfDay(s, tm, precision);
		if (s == nullptr)
			throw std::invalid_argument("Failed to parse time of day");
	}

	auto tp = TimeGm(tm);

	/* time zone */
	if (*s == 'Z')
		++s;
	else if (*s == '+' || *s == '-')
		tp -= ParseTimeZoneOffset(s);

	if (*s != 0)
		throw std::invalid_argument("Garbage at end of time stamp");

	return {tp, precision};
}
