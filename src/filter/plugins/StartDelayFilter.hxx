// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#pragma once

#include "filter/Filter.hxx"
#include "util/AllocatedArray.hxx"

#include <chrono>
#include <cstddef>
#include <span>

struct AudioFormat;

/**
 * A #Filter to insert a preliminary burst of low-level noise or silence at
 * the start of a stream. Useful for use with output devices that drop initial
 * audio samples whilst performing protocol handshakes or powering up idle
 * circuits (for example some HDMI devices).
 */
class StartDelayFilter final : public Filter {

	const std::size_t delay_bytes;
	AllocatedArray<std::byte> prelude;
	std::span<const std::byte> initial_data;
	std::size_t delay_bytes_read = 0;
	const bool on_reset;

public:
	/**
	 * @param duration the duration of the delay
	 * @param noise true fills the delay with noise where supported
	 * @param on_reset true inserts delay after reset also.
	 */
	StartDelayFilter(const AudioFormat &audio_format,
			 std::chrono::steady_clock::duration duration,
			 bool noise,
			 bool on_reset) noexcept;

	/* virtual methods from class Filter */
	std::span<const std::byte> FilterPCM(std::span<const std::byte> src) override;
	std::span<const std::byte> ReadMore() override;
	std::span<const std::byte> Flush() override;
	void Reset() noexcept override;

private:
	void CreateNoise(const AudioFormat &format) noexcept;
	std::span<const std::byte> NextDelayChunk() noexcept;
};
