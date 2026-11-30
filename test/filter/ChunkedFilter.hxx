// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#pragma once

#include "filter/Filter.hxx"
#include "util/AllocatedArray.hxx"

/**
 * Passes data through unmodified, but returns it in small chunks,
 * the rest via ReadMore().  Flush() returns a tail in small chunks.
 * Each returned buffer is invalidated by the next call, like the
 * Filter API allows.
 */
class ChunkedFilter final : public Filter {
	const std::size_t chunk_size;

	/**
	 * If false, then FilterPCM() does not copy its input, but
	 * refers to it until it has been returned completely; if the
	 * caller does not keep it valid until ReadMore() returns
	 * nothing, this filter returns wrong data.
	 */
	const bool copy_input;

	const AllocatedArray<std::byte> tail;
	bool tail_started = false;

#ifndef NDEBUG
	bool flushed = false;
#endif

	AllocatedArray<std::byte> input_copy;
	std::span<const std::byte> input;

	AllocatedArray<std::byte> output;

public:
	ChunkedFilter(AudioFormat _out_audio_format,
		      std::size_t _chunk_size, bool _copy_input,
		      AllocatedArray<std::byte> &&_tail={}) noexcept
		:Filter(_out_audio_format),
		 chunk_size(_chunk_size), copy_input(_copy_input),
		 tail(std::move(_tail)) {}

	void Reset() noexcept override;
	std::span<const std::byte> FilterPCM(std::span<const std::byte> src) override;
	std::span<const std::byte> ReadMore() override;
	std::span<const std::byte> Flush() override;

private:
	std::span<const std::byte> Next();
};
