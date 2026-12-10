// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

/** \file
 *
 * Playlist plugin that reads embedded cue sheets from the "CUESHEET"
 * tag of a music file.
 */

#include "FlacPlaylistPlugin.hxx"
#include "../PlaylistPlugin.hxx"
#include "../MemorySongEnumerator.hxx"
#include "lib/xiph/FlacMetadataChain.hxx"
#include "lib/xiph/FlacMetadataIterator.hxx"
#include "lib/fmt/RuntimeError.hxx"
#include "song/DetachedSong.hxx"
#include "input/InputStream.hxx"

#include <FLAC/metadata.h>

/**
 * Determine the start of a track: its INDEX 01; INDEX 00 (the
 * pregap) belongs to the previous track, like in the CUE parser.
 */
[[gnu::pure]]
static FLAC__uint64
GetTrackStart(const FLAC__StreamMetadata_CueSheet_Track &track) noexcept
{
	for (unsigned i = 0; i < track.num_indices; ++i)
		if (track.indices[i].number == 1)
			return track.offset + track.indices[i].offset;

	return track.offset;
}

static auto
ToSongEnumerator(const char *uri,
		 const FLAC__StreamMetadata_CueSheet &c,
		 const unsigned sample_rate) noexcept
{
	std::forward_list<DetachedSong> songs;
	auto tail = songs.before_begin();

	/* the last track is the lead-out, which marks the end of the
	   previous track */
	for (unsigned i = 0; i + 1 < c.num_tracks; ++i) {
		const auto &track = c.tracks[i];
		if (track.type != 0)
			continue;

		const FLAC__uint64 start = GetTrackStart(track);
		const FLAC__uint64 end = GetTrackStart(c.tracks[i + 1]);

		tail = songs.emplace_after(tail, uri);
		auto &song = *tail;
		song.SetStartTime(SongTime::FromScale(start, sample_rate));
		song.SetEndTime(SongTime::FromScale(end, sample_rate));
	}

	return std::make_unique<MemorySongEnumerator>(std::move(songs));
}

static std::unique_ptr<SongEnumerator>
flac_playlist_open_stream(InputStreamPtr &&is)
{
	FlacMetadataChain chain;
	if (!chain.Read(*is))
		throw FmtRuntimeError("Failed to read FLAC metadata: {}",
				      chain.GetStatusString());

	FlacMetadataIterator iterator((FLAC__Metadata_Chain *)chain);

	unsigned sample_rate = 0;

	do {
		auto &block = *iterator.GetBlock();
		switch (block.type) {
		case FLAC__METADATA_TYPE_STREAMINFO:
			sample_rate = block.data.stream_info.sample_rate;
			break;

		case FLAC__METADATA_TYPE_CUESHEET:
			if (sample_rate == 0)
				break;

			return ToSongEnumerator("", block.data.cue_sheet,
						sample_rate);

		default:
			break;
		}
	} while (iterator.Next());

	return nullptr;
}

static constexpr const char *flac_playlist_suffixes[] = {
	"flac",
	nullptr
};

const PlaylistPlugin flac_playlist_plugin =
	PlaylistPlugin("flac", flac_playlist_open_stream)
	.WithSuffixes(flac_playlist_suffixes);
