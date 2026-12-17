// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "StartDelayFilterPlugin.hxx"
#include "StartDelayFilter.hxx"
#include "config/Block.hxx"
#include "filter/FilterPlugin.hxx"
#include "filter/Prepared.hxx"
#include "lib/fmt/RuntimeError.hxx"

#include <chrono>
#include <memory>
#include <stdexcept>

static constexpr std::chrono::milliseconds minimum_duration{1};
static constexpr std::chrono::seconds maximum_duration{10};

class PreparedStartDelayFilter final : public PreparedFilter {
	const std::chrono::steady_clock::duration duration;
	const bool noise;
	const bool on_reset;

public:
	explicit PreparedStartDelayFilter(std::chrono::steady_clock::duration _duration,
					  bool _noise,
					  bool _on_reset) noexcept
		:duration(_duration),
		 noise(_noise),
		 on_reset(_on_reset)
		{}

	/* virtual methods from class PreparedFilter */
	std::unique_ptr<Filter> Open(AudioFormat &af) override;
};

std::unique_ptr<Filter>
PreparedStartDelayFilter::Open(AudioFormat &audio_format)
{
	return std::make_unique<StartDelayFilter>(
				audio_format,
				duration,
				noise,
				on_reset);
}

static std::unique_ptr<PreparedFilter>
startdelay_filter_init(const ConfigBlock &block)
{
	auto bp = block.GetBlockParam("duration");
	if (bp == nullptr)
		throw FmtRuntimeError("Error on line {}; "
				      "Missing \"duration\" configuration",
				      block.line);

	const auto noise = block.GetBlockValue("noise", false);
	const auto on_reset = block.GetBlockValue("on_reset", false);
	const auto duration = bp->GetDuration(minimum_duration, maximum_duration);

	return std::make_unique<PreparedStartDelayFilter>(duration, noise, on_reset);
}

const FilterPlugin startdelay_filter_plugin = {
	"startdelay",
	startdelay_filter_init,
};
