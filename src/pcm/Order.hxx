// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#pragma once

#include "SampleFormat.hxx"

#include <span>

class PcmBuffer;

/**
 * Convert the given buffer from FLAC channel order
 * (https://xiph.org/flac/format.html) to ALSA channel order.
 */
std::span<const std::byte>
ToAlsaChannelOrder(PcmBuffer &buffer, std::span<const std::byte> src,
		   SampleFormat sample_format, unsigned channels) noexcept;

/**
 * Convert the given buffer from libfaad's channel order (front
 * center first) to FLAC channel order.  Only 3 (3.0), 5 (5.0) and 6
 * (5.1) channels are converted; other buffers are returned as-is.
 */
std::span<const float>
FaadToFlacChannelOrder(PcmBuffer &buffer, std::span<const float> src,
		       unsigned channels) noexcept;
