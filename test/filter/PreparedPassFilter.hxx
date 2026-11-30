// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#pragma once

#include "filter/Prepared.hxx"
#include "pcm/AudioFormat.hxx"

/**
 * Creates a #NullFilter.
 */
class PreparedPassFilter final : public PreparedFilter {
	/**
	 * If defined, then Open() requests this input format.
	 */
	const AudioFormat in_audio_format;

	/**
	 * If defined, then the #Filter produces this format;
	 * otherwise its input format.
	 */
	const AudioFormat out_audio_format;

	/**
	 * Open() stores the input format here.
	 */
	AudioFormat &opened_with;

public:
	PreparedPassFilter(AudioFormat _in_audio_format,
			   AudioFormat _out_audio_format,
			   AudioFormat &_opened_with) noexcept
		:in_audio_format(_in_audio_format),
		 out_audio_format(_out_audio_format),
		 opened_with(_opened_with) {}

	std::unique_ptr<Filter> Open(AudioFormat &audio_format) override;
};
