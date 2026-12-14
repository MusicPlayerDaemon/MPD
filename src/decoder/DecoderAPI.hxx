// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#pragma once

/*! \file
 * \brief The MPD Decoder API
 *
 * This is the public API which is used by decoder plugins to
 * communicate with the mpd core.
 */

// IWYU pragma: begin_exports

#include "Client.hxx"
#include "input/Offset.hxx"
#include "input/Ptr.hxx"
#include "Command.hxx"
#include "DecoderPlugin.hxx"
#include "tag/ReplayGainInfo.hxx"
#include "tag/Tag.hxx"
#include "tag/MixRampInfo.hxx"
#include "pcm/AudioFormat.hxx"
#include "config/Block.hxx"
#include "Chrono.hxx"

// IWYU pragma: end_exports

#include <cstddef>
#include <cstdint>
#include <span>

class Domain;
template<class T> class AllocatedArray;

/**
 * Throw an instance of this class to stop decoding the current song
 * (successfully).  It can be used to jump out of all of a decoder's
 * stack frames.
 */
class StopDecoder {};

/**
 * Blocking read from the input stream.
 *
 * @param decoder the decoder object
 * @param is the input stream to read from
 * @param buffer the destination buffer
 * @param length the maximum number of bytes to read
 * @return the number of bytes read, or 0 if one of the following
 * occurs: end of file; error; command (like SEEK or STOP).
 */
[[nodiscard]]
size_t
decoder_read(DecoderClient *decoder, InputStream &is,
	     std::span<std::byte> dest) noexcept;

[[nodiscard]]
static inline size_t
decoder_read(DecoderClient &decoder, InputStream &is,
	     std::span<std::byte> dest) noexcept
{
	return decoder_read(&decoder, is, dest);
}

/**
 * Blocking read from the input stream.  Attempts to fill the buffer
 * as much as possible, until either end-of-file is reached or an
 * error occurs.
 *
 * @return the number of bytes read, or 0 if one of the following
 * occurs: end of file; error; command (like SEEK or STOP).
 */
[[nodiscard]]
size_t
decoder_read_much(DecoderClient *decoder, InputStream &is,
		  std::span<std::byte> dest) noexcept;

/**
 * Blocking read from the input stream.  Attempts to fill the buffer
 * completely; there is no partial result.
 *
 * @return true on success, false on error or command or not enough
 * data
 */
[[nodiscard]]
bool
decoder_read_full(DecoderClient *decoder, InputStream &is,
		  std::span<std::byte> dest) noexcept;

/**
 * Read the whole #InputStream into a newly allocated buffer.  Fails
 * if the stream is empty or too large.
 *
 * @param domain the #Domain for log messages
 * @return the buffer, or nullptr on error (which has already been
 * logged)
 */
AllocatedArray<std::byte>
decoder_read_all(const Domain &domain, DecoderClient *client,
		 InputStream &is) noexcept;

/**
 * Skip data on the #InputStream.
 *
 * @return true on success, false on error or command
 */
[[nodiscard]]
bool
decoder_skip(DecoderClient *decoder, InputStream &is, offset_type delta) noexcept;

/**
 * Wrapper for InputStream::LockSeek().
 *
 * @return true on success, false on error or command
 */
[[nodiscard]]
bool
decoder_seek(DecoderClient *decoder, InputStream &is, offset_type new_offset) noexcept;
