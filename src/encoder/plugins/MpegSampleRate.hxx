// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#pragma once

/**
 * MPEG audio supports at most 48 kHz; choose a sample rate which MPD
 * shall resample higher rates to (preferring the 44.1 kHz family
 * where it fits).
 */
constexpr unsigned
LimitMpegSampleRate(unsigned sample_rate) noexcept
{
	if (sample_rate <= 48000)
		return sample_rate;

	return sample_rate % 44100 == 0 ? 44100 : 48000;
}
