// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#pragma once

#include "filter/Filter.hxx"
#include "util/AllocatedArray.hxx"

#include <cstddef>
#include <span>

/**
 * Holds back data until its buffer is full and returns it as one
 * block; after that, the buffer is freed and all data is passed
 * through as-is.
 */
class BufferingFilter final : public Filter {
	/**
	 * Freed (nullptr) after it was full and has been returned.
	 */
	AllocatedArray<std::byte> buffer;

	/**
	 * The number of bytes in #buffer.
	 */
	std::size_t fill = 0;

	/**
	 * Was #buffer returned by the previous call?  Then it gets
	 * freed by the next call.
	 */
	bool returned = false;

#ifndef NDEBUG
	bool flushed = false;
#endif

	/**
	 * Input which did not fit into #buffer; ReadMore() returns
	 * it as-is.
	 */
	std::span<const std::byte> more;

public:
	BufferingFilter(AudioFormat _audio_format, std::size_t size) noexcept
		:Filter(_audio_format), buffer(size) {}

	void Reset() noexcept override;
	std::span<const std::byte> FilterPCM(std::span<const std::byte> src) override;
	std::span<const std::byte> ReadMore() override;
	std::span<const std::byte> Flush() override;

private:
	bool IsFillingBuffer() const noexcept {
		return buffer != nullptr;
	}

	/**
	 * Free the buffer if it was returned by the previous call.
	 */
	void FreeReturned() noexcept;
};
