// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#pragma once

#include "input/Offset.hxx"
#include "util/DynamicFifoBuffer.hxx"

#include <cassert>

class DecoderClient;
class InputStream;

/**
 * This objects handles buffered reads in decoder plugins easily.  You
 * create a buffer object, and use its high-level methods to fill and
 * read it.  It will automatically handle shifting the buffer.
 */
class DecoderBuffer {
	DecoderClient *const client;
	InputStream &is;

	DynamicFifoBuffer<std::byte> buffer;

	/**
	 * The current position within buffer.Read().  Data before it
	 * has been consumed, but is kept until Fill() needs the
	 * space, to allow cheap seeking backwards.
	 */
	std::size_t position = 0;

public:
	/**
	 * Creates a new buffer.
	 *
	 * @param _client the decoder client, used for decoder_read(),
	 * may be nullptr
	 * @param _is the input stream object where we should read from
	 * @param _size the maximum size of the buffer
	 */
	DecoderBuffer(DecoderClient *_client, InputStream &_is,
		      size_t _size)
		:client(_client), is(_is), buffer(_size) {}

	const InputStream &GetStream() const noexcept {
		return is;
	}

	/**
	 * Returns the file offset at the start of the buffer.
	 */
	[[gnu::pure]]
	offset_type GetOffset() const noexcept;

	void Clear() noexcept {
		buffer.Clear();
		position = 0;
	}

	/**
	 * Read data from the #InputStream and append it to the buffer.
	 *
	 * @return true if data was appended; false if there is no
	 * data available (yet), end of file, I/O error or a decoder
	 * command was received
	 */
	bool Fill() noexcept;

	/**
	 * How many bytes are stored in the buffer?
	 */
	[[gnu::pure]]
	size_t GetAvailable() const noexcept {
		return buffer.GetAvailable() - position;
	}

	/**
	 * Reads data from the buffer.  This data is not yet consumed,
	 * you have to call Consume() to do that.  The returned buffer
	 * becomes invalid after a Fill() or a Consume() call.
	 */
	std::span<const std::byte> Read() const noexcept {
		return buffer.Read().subspan(position);
	}

	/**
	 * Wait until this number of bytes are available.  Returns nullptr on
	 * error.
	 */
	[[nodiscard]]
	std::span<const std::byte> Need(size_t min_size) noexcept;

	/**
	 * Consume (delete, invalidate) a part of the buffer.  The
	 * "nbytes" parameter must not be larger than the length
	 * returned by Read().
	 *
	 * @param nbytes the number of bytes to consume
	 */
	void Consume(size_t nbytes) noexcept {
		assert(nbytes <= GetAvailable());

		position += nbytes;
	}

	/**
	 * Skips the specified number of bytes, discarding its data.
	 *
	 * @param nbytes the number of bytes to skip
	 * @return true on success, false on error
	 */
	[[nodiscard]]
	bool Skip(size_t nbytes) noexcept;

	/**
	 * Seek to the specified offset.
	 *
	 * @param offset the new absolute stream offset
	 * @return true on success, false on error or decoder command
	 */
	[[nodiscard]]
	bool Seek(offset_type offset) noexcept;
};
