// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#pragma once

extern "C" {
#include <libavcodec/codec_id.h>
}

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

struct FfmpegAudioTrackSpec {
	int sample_rate = 44100;
	int channels = 1;
	int disposition = 0;
	std::vector<std::pair<std::string, std::string>> metadata;

	/**
	 * Interleaved signed 16-bit PCM samples (size must be a
	 * multiple of @c channels).
	 */
	std::vector<int16_t> samples;
};

struct FfmpegVideoTrackSpec {
	AVCodecID codec_id = AV_CODEC_ID_MJPEG;
	int width = 16;
	int height = 16;
	int disposition = 0;
	unsigned frames = 8;
};

struct FfmpegContainerSpec {
	const char *format_name = "matroska";
	std::vector<std::pair<std::string, std::string>> muxer_options;
	std::vector<std::pair<std::string, std::string>> metadata;

	/**
	 * Video streams are added before audio streams so tests can
	 * exercise non-zero audio stream indices and discarded video
	 * packets.
	 */
	std::vector<FfmpegVideoTrackSpec> video_tracks;
	std::vector<FfmpegAudioTrackSpec> audio_tracks;
};

/**
 * Synthesize an audio/media container on the fly in memory using
 * libavformat (muxing signed 16-bit little-endian PCM audio tracks
 * without requiring any audio encoders).
 *
 * Returns std::nullopt if FFmpeg was built without the requested
 * muxer, allowing callers to skip cleanly via GTEST_SKIP().
 */
std::optional<std::vector<std::byte>>
SynthesizeFfmpegContainer(const FfmpegContainerSpec &spec);
