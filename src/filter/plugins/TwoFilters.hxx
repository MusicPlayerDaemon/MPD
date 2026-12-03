// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#pragma once

#include "filter/Filter.hxx"
#include "filter/Prepared.hxx"

#include <memory>
#include <string>

/**
 * A #Filter implementation which chains two other filters.
 */
class TwoFilters final : public Filter {
	std::unique_ptr<Filter> first, second;

	/**
	 * Has the first filter been flushed completely?  It is not
	 * destroyed then, because other objects (e.g. the software
	 * mixer) may still refer to it.
	 */
	bool first_flushed = false;

public:
	template<typename F, typename S>
	TwoFilters(F &&_first, S &&_second) noexcept
		:Filter(_second->GetOutAudioFormat()),
		 first(std::forward<F>(_first)),
		 second(std::forward<S>(_second)) {}

	// virtual methods from class Filter
	void Reset() noexcept override;
	std::span<const std::byte> FilterPCM(std::span<const std::byte> src) override;
	std::span<const std::byte> ReadMore() override;
	std::span<const std::byte> Flush() override;

private:
	std::span<const std::byte> FlushFirst();
};

/**
 * Like #TwoFilters, but implements the #PreparedFilter interface.
 */
class PreparedTwoFilters final : public PreparedFilter {
	std::unique_ptr<PreparedFilter> first, second;
	std::string second_name;

public:
	template<typename F, typename S, typename N>
	PreparedTwoFilters(F &&_first, S &&_second, N &&_second_name) noexcept
		:first(std::forward<F>(_first)),
		 second(std::forward<S>(_second)),
		 second_name(std::forward<N>(_second_name)) {}

	std::unique_ptr<Filter> Open(AudioFormat &audio_format) override;
};

/**
 * Create a #PreparedTwoFilters instance, but only if both parameters
 * are not nullptr.
 */
template<typename F, typename S, typename N>
static inline std::unique_ptr<PreparedFilter>
ChainFilters(F &&first, S &&second, N &&second_name) noexcept
{
	if (!second)
		return std::forward<F>(first);

	if (!first)
		return std::forward<S>(second);

	return std::make_unique<PreparedTwoFilters>(std::forward<F>(first),
						    std::forward<S>(second),
						    std::forward<N>(second_name));
}
