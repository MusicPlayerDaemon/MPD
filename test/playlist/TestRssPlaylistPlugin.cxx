// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "PlaylistUtil.hxx"
#include "playlist/PlaylistRegistry.hxx"
#include "playlist/SongEnumerator.hxx"
#include "config/Data.hxx"

#include <gtest/gtest.h>

using std::string_view_literals::operator""sv;

static constexpr auto rss1 = R"(<?xml version="1.0"?>
<rss version="2.0">
  <channel>
    <title>Channel</title>
    <item>
      <title>No enclosure</title>
    </item>
    <item>
      <title>Foo &amp; Bar</title>
      <enclosure url="http://example.com/a.mp3" type="audio/mpeg"/>
    </item>
  </channel>
</rss>
)"sv;

static constexpr auto expect1 = R"(
song_begin: http://example.com/a.mp3
Title: Foo & Bar
song_end

)"sv;

TEST(PlaylistPlugins, Rss)
{
	const ConfigData config;
	ScopePlaylistPluginsInit playlist_plugins_init{config};

	const auto p = ParsePlaylist("dummy.rss", rss1);
	ASSERT_TRUE(p);
	EXPECT_EQ(ToString(*p), expect1);
}
