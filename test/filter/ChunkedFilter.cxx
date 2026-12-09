// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "ChunkedFilter.hxx"

#include <cassert>

void
ChunkedFilter::Reset() noexcept
{
	assert(!flushed);

	input = {};
}

std::span<const std::byte>
ChunkedFilter::FilterPCM(std::span<const std::byte> src)
{
	assert(!flushed);

	/* the caller must have called ReadMore() until it returned
	   nothing */
	assert(input.empty());

	if (copy_input) {
		input_copy = src;
		input = input_copy;
	} else
		input = src;

	return Next();
}

std::span<const std::byte>
ChunkedFilter::ReadMore()
{
	assert(!flushed);

	return Next();
}

std::span<const std::byte>
ChunkedFilter::Flush()
{
#ifndef NDEBUG
	flushed = true;
#endif

	if (input.empty() && !tail_started) {
		tail_started = true;
		input = tail;
	}

	return Next();
}

std::span<const std::byte>
ChunkedFilter::Next()
{
	const auto n = std::min(chunk_size, input.size());
	output = input.first(n);
	input = input.subspan(n);
	return output;
}
