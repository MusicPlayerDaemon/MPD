// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "tag/ReplayGainParser.hxx"
#include "tag/ReplayGainInfo.hxx"

#include <gtest/gtest.h>

using std::string_view_literals::operator""sv;

TEST(ReplayGainParser, Valid)
{
	ReplayGainInfo info;
	info.Clear();

	EXPECT_TRUE(ParseReplayGainTag(info, "replaygain_track_gain", "-6.54 dB"));
	EXPECT_FLOAT_EQ(info.track.gain, -6.54f);

	EXPECT_TRUE(ParseReplayGainTag(info, "REPLAYGAIN_ALBUM_GAIN", "+1.5dB"));
	EXPECT_FLOAT_EQ(info.album.gain, 1.5f);

	EXPECT_TRUE(ParseReplayGainTag(info, "replaygain_track_peak", " 0.987654 "));
	EXPECT_FLOAT_EQ(info.track.peak, 0.987654f);

	EXPECT_TRUE(ParseReplayGainTag(info, "replaygain_album_peak", ".5"));
	EXPECT_FLOAT_EQ(info.album.peak, 0.5f);

	EXPECT_TRUE(ParseReplayGainTag(info, "replaygain_track_gain", "-3 db"));
	EXPECT_FLOAT_EQ(info.track.gain, -3.0f);
}

TEST(ReplayGainParser, Malformed)
{
	for (const char *value : {"", "dB", "abc", "-", ".", "nan", "inf",
				  "-inf dB", "1.5 xyz", "1.5 dB x"}) {
		ReplayGainInfo info;
		info.Clear();

		EXPECT_FALSE(ParseReplayGainTag(info, "replaygain_track_gain", value)) << value;
		EXPECT_FALSE(info.IsDefined()) << value;
	}
}

TEST(ReplayGainParser, UnknownName)
{
	ReplayGainInfo info;
	info.Clear();

	EXPECT_FALSE(ParseReplayGainTag(info, "replaygain_foo", "1.0"));
	EXPECT_FALSE(info.IsDefined());
}

TEST(ReplayGainParser, Vorbis)
{
	ReplayGainInfo info;
	info.Clear();

	EXPECT_TRUE(ParseReplayGainVorbis(info, "REPLAYGAIN_TRACK_GAIN=-2.5 dB"sv));
	EXPECT_FLOAT_EQ(info.track.gain, -2.5f);

	EXPECT_FALSE(ParseReplayGainVorbis(info, "REPLAYGAIN_ALBUM_GAIN=garbage"sv));
	EXPECT_FALSE(info.album.IsDefined());
}
