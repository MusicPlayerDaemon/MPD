// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#pragma once

#include "filter/Filter.hxx"

#include <stdexcept>

/**
 * Throws in all methods.
 */
class ThrowingFilter final : public Filter {
public:
	explicit ThrowingFilter(AudioFormat _out_audio_format) noexcept
		:Filter(_out_audio_format) {}

	std::span<const std::byte> FilterPCM(std::span<const std::byte>) override {
		throw std::runtime_error("FilterPCM");
	}

	std::span<const std::byte> ReadMore() override {
		throw std::runtime_error("ReadMore");
	}

	std::span<const std::byte> Flush() override {
		throw std::runtime_error("Flush");
	}
};
