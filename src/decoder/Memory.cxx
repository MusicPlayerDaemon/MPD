// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "Memory.hxx"
#include "DecoderAPI.hxx"
#include "Domain.hxx"

#include <cassert>

std::span<const std::byte>
DecoderMemory::Get(DecoderClient *client, InputStream &is) noexcept
{
	if (!loaded) {
		assert(buffer == nullptr);

		loaded = true;
		buffer = decoder_read_all(decoder_domain, client, is);
	}

	return buffer;
}
