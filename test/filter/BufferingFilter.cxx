// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "BufferingFilter.hxx"

#include <algorithm>
#include <cassert>
#include <utility>

void
BufferingFilter::Reset() noexcept
{
	assert(!flushed);

	fill = 0;
	returned = false;
	more = {};
}

std::span<const std::byte>
BufferingFilter::FilterPCM(std::span<const std::byte> src)
{
	assert(!flushed);

	/* the caller must have called ReadMore() until it returned
	   nothing */
	assert(more.empty());

	FreeReturned();

	if (!IsFillingBuffer())
		return src;

	const std::size_t space = buffer.size() - fill;
	if (src.size() >= space) {
		std::copy_n(src.begin(), space, std::next(buffer.begin(), fill));
		fill = buffer.size();

		more = src.subspan(space);
		returned = true;
		return buffer;
	}

	std::copy(src.begin(), src.end(), std::next(buffer.begin(), fill));
	fill += src.size();

	/* need more data */
	return {};
}

std::span<const std::byte>
BufferingFilter::ReadMore()
{
	assert(!flushed);

	FreeReturned();

	if (IsFillingBuffer())
		/* need more data */
		return {};

	return std::exchange(more, {});
}

std::span<const std::byte>
BufferingFilter::Flush()
{
	assert(more.empty());

	FreeReturned();

#ifndef NDEBUG
	flushed = true;
#endif

	if (IsFillingBuffer()) {
		/* return what we have so far */
		returned = true;
		return std::span{buffer}.first(fill);
	}

	return {};
}

void
BufferingFilter::FreeReturned() noexcept
{
	if (!returned)
		return;

	buffer = nullptr;
	returned = false;
}
