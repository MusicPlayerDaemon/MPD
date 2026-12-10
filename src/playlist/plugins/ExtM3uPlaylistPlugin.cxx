// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "ExtM3uPlaylistPlugin.hxx"
#include "../PlaylistPlugin.hxx"
#include "../SongEnumerator.hxx"
#include "song/DetachedSong.hxx"
#include "tag/Tag.hxx"
#include "tag/Builder.hxx"
#include "util/CharUtil.hxx"
#include "util/CNumberParser.hxx"
#include "util/StringStrip.hxx"
#include "util/StringCompare.hxx"
#include "input/TextInputStream.hxx"
#include "input/InputStream.hxx"

#include <string.h>

class ExtM3uPlaylist final : public SongEnumerator {
	TextInputStream tis;

public:
	explicit ExtM3uPlaylist(InputStreamPtr &&is)
		:tis(std::move(is)) {
	}

	/**
	 * @return nullptr if ExtM3U was recognized, or the original
	 * InputStream on error
	 */
	InputStreamPtr CheckFirstLine() {
		char *line = tis.ReadLine();
		if (line == nullptr)
			return tis.StealInputStream();

		StripRight(line);
		if (strcmp(line, "#EXTM3U") != 0)
			return tis.StealInputStream();

		return nullptr;
	}

	std::unique_ptr<DetachedSong> NextSong() override;
};

static std::unique_ptr<SongEnumerator>
extm3u_open_stream(InputStreamPtr &&is)
{
	auto playlist = std::make_unique<ExtM3uPlaylist>(std::move(is));

	is = playlist->CheckFirstLine();
	if (is)
		/* no EXTM3U header: fall back to the plain m3u
		   plugin */
		playlist.reset();

	return playlist;
}

/**
 * Parse a EXTINF line.
 *
 * @param line the rest of the input line after the colon
 */
static Tag
extm3u_parse_tag(const char *line)
{
	double duration;
	char *endptr;
	const char *name;

	/* the duration may be fractional (e.g. in HLS playlists);
	   parse only decimal numbers, not "nan" or "inf", because
	   -ffast-math breaks checks for these */
	if (const char *p = line + (*line == '-' || *line == '+');
	    IsDigitASCII(*p) || (*p == '.' && IsDigitASCII(p[1]))) {
		duration = ParseDouble(line, &endptr);
	} else {
		duration = 0;
		endptr = const_cast<char *>(line);
	}

	/* skip attributes (e.g. 'tvg-logo="..."') up to the comma
	   which separates the title; quoted values may contain
	   commas */
	bool quoted = false;
	for (; *endptr != 0 && (quoted || *endptr != ','); ++endptr)
		if (*endptr == '"')
			quoted = !quoted;

	if (endptr[0] != ',')
		/* malformed line */
		return {};

	if (!(duration > 0 &&
	      duration < SignedSongTime::max().count() / 1000.))
		/* negative means unknown; also catches values
		   which would overflow SignedSongTime */
		duration = 0;

	name = StripLeft(endptr + 1);
	if (*name == 0 && duration == 0)
		/* no information available; don't allocate a tag
		   object */
		return {};

	TagBuilder tag;
	if (duration > 0)
		tag.SetDuration(SignedSongTime::FromS(duration));

	/* unfortunately, there is no real specification for the
	   EXTM3U format, so we must assume that the string after the
	   comma is opaque, and is just the song name*/
	if (*name != 0)
		tag.AddItem(TAG_NAME, name);

	return tag.Commit();
}

std::unique_ptr<DetachedSong>
ExtM3uPlaylist::NextSong()
{
	Tag tag;
	char *line_s;

	do {
		line_s = tis.ReadLine();
		if (line_s == nullptr)
			return nullptr;

		StripRight(line_s);

		if (StringStartsWith(line_s, "#EXTINF:")) {
			tag = extm3u_parse_tag(line_s + 8);
			continue;
		}

		line_s = StripLeft(line_s);
	} while (line_s[0] == '#' || *line_s == 0);

	return std::make_unique<DetachedSong>(line_s, std::move(tag));
}

static const char *const extm3u_suffixes[] = {
	"m3u",
	"m3u8",
	nullptr
};

static const char *const extm3u_mime_types[] = {
	"audio/x-mpegurl",
	"audio/mpegurl",
	nullptr
};

constexpr PlaylistPlugin extm3u_playlist_plugin =
	PlaylistPlugin("extm3u", extm3u_open_stream)
	.WithSuffixes(extm3u_suffixes)
	.WithMimeTypes(extm3u_mime_types);
