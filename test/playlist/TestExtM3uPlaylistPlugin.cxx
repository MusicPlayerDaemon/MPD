// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "PlaylistUtil.hxx"
#include "playlist/PlaylistRegistry.hxx"
#include "playlist/SongEnumerator.hxx"
#include "config/Data.hxx"

#include <gtest/gtest.h>

using std::string_view_literals::operator""sv;

static constexpr auto extm3u1 = R"(#EXTM3U
#EXTINF:-1,Radio
http://example.com/radio
#EXTINF:123.5,Fractional
http://example.com/fractional
#EXTINF:-1 tvg-logo="http://example.com/a,b.png" group-title="G",Attributes
http://example.com/attributes
#EXTINF:200,Artist - Title
http://example.com/title
#EXTINF:nan,NaN
http://example.com/nan
#EXTINF:1e30,Huge
http://example.com/huge
#EXTINF:42 a="unterminated,Malformed
http://example.com/malformed
)"sv;

static constexpr auto expect1 = R"(
song_begin: http://example.com/radio
Name: Radio
song_end

song_begin: http://example.com/fractional
Time: 123.5
Name: Fractional
song_end

song_begin: http://example.com/attributes
Name: Attributes
song_end

song_begin: http://example.com/title
Time: 200
Name: Artist - Title
song_end

song_begin: http://example.com/nan
Name: NaN
song_end

song_begin: http://example.com/huge
Name: Huge
song_end

song_begin: http://example.com/malformed
song_end

)"sv;

TEST(PlaylistPlugins, ExtM3u)
{
	const ConfigData config;
	ScopePlaylistPluginsInit playlist_plugins_init{config};

	const auto p = ParsePlaylist("dummy.m3u", extm3u1);
	ASSERT_TRUE(p);
	EXPECT_EQ(ToString(*p), expect1);
}
