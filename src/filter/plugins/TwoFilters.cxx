// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "TwoFilters.hxx"
#include "pcm/AudioFormat.hxx"
#include "lib/fmt/AudioFormatFormatter.hxx"
#include "lib/fmt/RuntimeError.hxx"
#include "util/StringBuffer.hxx"

void
TwoFilters::Reset() noexcept
{
	assert(first);
	assert(second);

	first->Reset();
	second->Reset();
}

std::span<const std::byte>
TwoFilters::FilterPCM(std::span<const std::byte> src)
{
	assert(first);
	assert(second);

	if (const auto dest = first->FilterPCM(src); dest.empty()) [[unlikely]]
		/* no output from the first filter; pass the empty
                   buffer on, do not call the second filter */
		return dest;
	else if (auto result = second->FilterPCM(dest); !result.empty()) [[likely]]
		/* pass output from the first filter to the second
                   filter and return its result */
		return result;
	else
		/* the second filter returned nothing, but the first
		   filter may have more data */
		return ReadMore();
}

std::span<const std::byte>
TwoFilters::ReadMore()
{
	assert(first);
	assert(second);

	while (true) {
		/* first read all remaining data from the second
		   filter */
		if (auto result = second->ReadMore(); !result.empty())
			return result;

		/* now read more data from the first filter and
		   process it with the second filter */
		const auto result = first->ReadMore();
		if (result.empty())
			/* both filters have been queried and there's
			   no more data */
			return {};

		/* output from the first Filter must be filtered by
		   the second Filter; if that returns nothing, try
		   again, because the first filter may have yet more
		   data */
		if (auto dest = second->FilterPCM(result); !dest.empty())
			return dest;
	}
}

inline std::span<const std::byte>
TwoFilters::FlushFirst()
{
	assert(!first_flushed);

	while (true) {
		/* first read all remaining data from the second
		   filter */
		if (auto result = second->ReadMore(); !result.empty())
			return result;

		/* now flush the first filter and process it with the
		   second filter */
		const auto result = first->Flush();
		if (result.empty())
			return {};

		/* output from the first Filter must be filtered by
		   the second Filter; if that returns nothing, try
		   again, because returning an empty span would make
		   the caller stop calling Flush() */
		if (auto dest = second->FilterPCM(result); !dest.empty())
			return dest;
	}
}

std::span<const std::byte>
TwoFilters::Flush()
{
	assert(second);

	if (!first_flushed) {
		if (auto result = FlushFirst(); !result.empty())
			return result;

		/* the first filter is flushed completely and we don't
		   need it anymore; any further method calls that
		   would use it are illegal according to the Filter
		   API docs */
		first_flushed = true;
	}

	/* finally flush the second filter */
	return second->Flush();
}

std::unique_ptr<Filter>
PreparedTwoFilters::Open(AudioFormat &audio_format)
{
	auto a = first->Open(audio_format);

	const auto &a_out_format = a->GetOutAudioFormat();
	auto b_in_format = a_out_format;
	auto b = second->Open(b_in_format);

	if (b_in_format != a_out_format)
		throw FmtRuntimeError("Audio format not supported by filter {:?}: {}",
				      second_name, a_out_format);

	return std::make_unique<TwoFilters>(std::move(a),
					    std::move(b));
}
