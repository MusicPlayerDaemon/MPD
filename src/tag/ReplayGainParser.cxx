// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "ReplayGainParser.hxx"
#include "VorbisComment.hxx"
#include "ReplayGainInfo.hxx"
#include "util/ASCII.hxx"
#include "util/CharUtil.hxx"
#include "util/CNumberParser.hxx"
#include "util/StringStrip.hxx"

#include <cassert>
#include <optional>

/**
 * Parse a ReplayGain value, i.e. a decimal number, optionally
 * followed by "dB" (e.g. "-6.54 dB" or "0.987654").
 *
 * @return the value or std::nullopt if the string is malformed
 */
static std::optional<float>
ParseReplayGainValue(const char *s) noexcept
{
	s = StripLeft(s);

	/* parse only decimal numbers, not "nan" or "inf", because
	   -ffast-math breaks checks for these */
	if (const char *p = s + (*s == '-' || *s == '+');
	    !IsDigitASCII(*p) && !(*p == '.' && IsDigitASCII(p[1])))
		return std::nullopt;

	char *endptr;
	const float value = ParseFloat(s, &endptr);

	const char *rest = StripLeft(endptr);
	if (StringStartsWithCaseASCII(rest, "dB"))
		rest = StripLeft(rest + 2);

	if (*rest != 0)
		return std::nullopt;

	return value;
}

/**
 * Parse the value and store it in the given variable.
 *
 * @return true on success
 */
static bool
ParseReplayGainValue(float &dest, const char *s) noexcept
{
	const auto value = ParseReplayGainValue(s);
	if (!value)
		return false;

	dest = *value;
	return true;
}

template<typename T>
static bool
ParseReplayGainTagTemplate(ReplayGainInfo &info, const T t) noexcept
{
	const char *value;

	if ((value = t["replaygain_track_gain"]) != nullptr)
		return ParseReplayGainValue(info.track.gain, value);
	else if ((value = t["replaygain_album_gain"]) != nullptr)
		return ParseReplayGainValue(info.album.gain, value);
	else if ((value = t["replaygain_track_peak"]) != nullptr)
		return ParseReplayGainValue(info.track.peak, value);
	else if ((value = t["replaygain_album_peak"]) != nullptr)
		return ParseReplayGainValue(info.album.peak, value);
	else
		return false;
}

bool
ParseReplayGainTag(ReplayGainInfo &info,
		   const char *name, const char *value) noexcept
{
	assert(name != nullptr);
	assert(value != nullptr);

	struct NameValue {
		const char *name;
		const char *value;

		[[gnu::pure]]
		const char *operator[](const char *n) const noexcept {
			return StringEqualsCaseASCII(name, n)
				? value
				: nullptr;
		}
	};

	return ParseReplayGainTagTemplate(info, NameValue{name, value});
}

bool
ParseReplayGainVorbis(ReplayGainInfo &info, std::string_view entry) noexcept
{
	struct VorbisCommentEntry {
		std::string_view entry;

		[[gnu::pure]]
		const char *operator[](std::string_view n) const noexcept {
			return GetVorbisCommentValue(entry, n).data();
		}
	};

	return ParseReplayGainTagTemplate(info, VorbisCommentEntry{entry});
}
