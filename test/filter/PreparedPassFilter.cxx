// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "PreparedPassFilter.hxx"
#include "filter/NullFilter.hxx"

std::unique_ptr<Filter>
PreparedPassFilter::Open(AudioFormat &audio_format)
{
	if (in_audio_format.IsDefined())
		audio_format = in_audio_format;

	opened_with = audio_format;

	return std::make_unique<NullFilter>(out_audio_format.IsDefined()
					    ? out_audio_format
					    : audio_format);
}
