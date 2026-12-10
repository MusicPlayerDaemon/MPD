// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "PlaylistUtil.hxx"
#include "playlist/PlaylistRegistry.hxx"
#include "playlist/SongEnumerator.hxx"
#include "config/Data.hxx"

#include <gtest/gtest.h>

using std::string_view_literals::operator""sv;

static constexpr auto asx1 = R"(<asx version="3.0">
  <entry>
    <title>Rejected</title>
    <author>Leaked</author>
  </entry>
  <entry>
    <ref href="http://example.com/a"/>
  </entry>
  <entry>
    <title>B</title>
    <ref href="http://example.com/primary"/>
    <ref href="http://example.com/fallback"/>
  </entry>
</asx>
)"sv;

static constexpr auto expect1 = R"(
song_begin: http://example.com/a
song_end

song_begin: http://example.com/primary
Title: B
song_end

)"sv;

TEST(PlaylistPlugins, Asx)
{
	const ConfigData config;
	ScopePlaylistPluginsInit playlist_plugins_init{config};

	const auto p = ParsePlaylist("dummy.asx", asx1);
	ASSERT_TRUE(p);
	EXPECT_EQ(ToString(*p), expect1);
}
