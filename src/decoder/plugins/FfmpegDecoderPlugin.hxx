// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#ifndef MPD_DECODER_FFMPEG_HXX
#define MPD_DECODER_FFMPEG_HXX

struct AVFormatContext;
class DecoderClient;
class InputStream;

extern const struct DecoderPlugin ffmpeg_decoder_plugin;

void
FfmpegSetInterruptCallback(AVFormatContext &format_context,
			   DecoderClient &client) noexcept;

void
FfmpegDecode(DecoderClient &client, InputStream *input,
	     AVFormatContext &format_context);

#endif
