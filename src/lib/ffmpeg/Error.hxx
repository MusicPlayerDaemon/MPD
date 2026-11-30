// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#pragma once

extern "C" {
#include <libavutil/error.h>
}

#include <stdexcept>

/**
 * Convenience wrapper for av_strerror() which owns the buffer.
 */
class FfmpegErrorString {
	char buffer[AV_ERROR_MAX_STRING_SIZE];

public:
	[[nodiscard]]
	explicit FfmpegErrorString(int errnum) noexcept {
		av_strerror(errnum, buffer, sizeof(buffer));
	}

	const char *c_str() const noexcept {
		return buffer;
	}
};

std::runtime_error
MakeFfmpegError(int errnum);

std::runtime_error
MakeFfmpegError(int errnum, const char *prefix);
