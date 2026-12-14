// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#pragma once

#include "util/AllocatedArray.hxx"

#include <cstddef>
#include <span>

class DecoderClient;
class InputStream;

/**
 * Loads an #InputStream into memory for DecoderPlugin::memory_decode()
 * and DecoderPlugin::scan_memory().  This is done only once, even if
 * multiple plugins are tried.
 */
class DecoderMemory {
	AllocatedArray<std::byte> buffer;
	bool loaded = false;

public:
	/**
	 * Read the whole #InputStream (from the current position),
	 * unless this has already been done.
	 *
	 * @return the file contents, or an empty span on error
	 */
	std::span<const std::byte> Get(DecoderClient *client,
				       InputStream &is) noexcept;
};
