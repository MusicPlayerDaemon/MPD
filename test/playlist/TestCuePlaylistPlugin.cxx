// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "PlaylistUtil.hxx"
#include "playlist/PlaylistRegistry.hxx"
#include "playlist/SongEnumerator.hxx"
#include "config/Data.hxx"

#include <gtest/gtest.h>

using std::string_view_literals::operator""sv;

/* one file; the pregap of track 2 belongs to track 1 */
static constexpr auto cue1 = R"(FILE "a.flac" WAVE
  TRACK 01 AUDIO
    INDEX 01 00:00:00
  TRACK 02 AUDIO
    INDEX 00 00:09:00
    INDEX 01 00:10:00
  TRACK 03 AUDIO
    INDEX 01 00:20:00
)"sv;

static constexpr auto expect1 = R"(
song_begin: a.flac
Range: 0-10000
Track: 01
song_end

song_begin: a.flac
Range: 10000-20000
Track: 02
song_end

song_begin: a.flac
Range: 20000-
Track: 03
song_end

)"sv;

/* one file per track, with the pregap at the start of each file */
static constexpr auto cue2 = R"(FILE "01.wav" WAVE
  TRACK 01 AUDIO
    TITLE "One"
    INDEX 01 00:00:00
FILE "02.wav" WAVE
  TRACK 02 AUDIO
    TITLE "Two"
    INDEX 00 00:00:00
    INDEX 01 00:02:00
FILE "03.wav" WAVE
  TRACK 03 AUDIO
    TITLE "Three"
    INDEX 00 00:00:00
    INDEX 01 00:01:30
)"sv;

static constexpr auto expect2 = R"(
song_begin: 01.wav
Track: 01
Title: One
song_end

song_begin: 02.wav
Range: 2000-
Track: 02
Title: Two
song_end

song_begin: 03.wav
Range: 1400-
Track: 03
Title: Three
song_end

)"sv;

/* EAC "noncompliant": one file per track, with the pregap at the
   end of the previous file */
static constexpr auto cue3 = R"(FILE "01.wav" WAVE
  TRACK 01 AUDIO
    TITLE "One"
    INDEX 01 00:00:00
  TRACK 02 AUDIO
    TITLE "Two"
    INDEX 00 03:58:00
FILE "02.wav" WAVE
    INDEX 01 00:00:00
  TRACK 03 AUDIO
    TITLE "Three"
    INDEX 00 04:10:00
FILE "03.wav" WAVE
    INDEX 01 00:00:00
)"sv;

static constexpr auto expect3 = R"(
song_begin: 01.wav
Range: 0-238000
Track: 01
Title: One
song_end

song_begin: 02.wav
Range: 0-250000
Track: 02
Title: Two
song_end

song_begin: 03.wav
Track: 03
Title: Three
song_end

)"sv;

/* positions which overflow are ignored (instead of wrapping around
   to bogus values: 4294967296 to 0, and 71583 minutes to 12.704
   seconds) */
static constexpr auto cue4 = R"(FILE "a.flac" WAVE
  TRACK 01 AUDIO
    INDEX 01 00:00:00
  TRACK 02 AUDIO
    INDEX 01 4294967296:00:05
  TRACK 03 AUDIO
    INDEX 01 71583:00:00
  TRACK 04 AUDIO
    INDEX 01 1000:00:00
)"sv;

static constexpr auto expect4 = R"(
song_begin: a.flac
Track: 01
song_end

song_begin: a.flac
Track: 02
song_end

song_begin: a.flac
Range: 0-60000000
Track: 03
song_end

song_begin: a.flac
Range: 60000000-
Track: 04
song_end

)"sv;

TEST(PlaylistPlugins, Cue)
{
	const ConfigData config;
	ScopePlaylistPluginsInit playlist_plugins_init{config};

	const char *uri = "dummy.cue";

	{
		const auto p = ParsePlaylist(uri, cue1);
		ASSERT_TRUE(p);
		EXPECT_EQ(ToString(*p), expect1);
	}

	{
		const auto p = ParsePlaylist(uri, cue2);
		ASSERT_TRUE(p);
		EXPECT_EQ(ToString(*p), expect2);
	}

	{
		const auto p = ParsePlaylist(uri, cue3);
		ASSERT_TRUE(p);
		EXPECT_EQ(ToString(*p), expect3);
	}

	{
		const auto p = ParsePlaylist(uri, cue4);
		ASSERT_TRUE(p);
		EXPECT_EQ(ToString(*p), expect4);
	}
}
