// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "StartDelayFilter.hxx"
#include "pcm/AudioFormat.hxx"
#include "pcm/Prng.hxx"
#include "pcm/Silence.hxx"
#include "pcm/Traits.hxx"
#include "util/ByteSizes.hxx"
#include "util/SpanCast.hxx"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <type_traits>
#include <utility>

/* To limit resource usage */
static constexpr std::size_t PRELUDE_MAX_SIZE{300_KiB};

static constexpr bool
NoiseIsSupported(SampleFormat format) noexcept
{
	switch (format) {
	case SampleFormat::S16:
	case SampleFormat::S24_P32:
	case SampleFormat::S32:
	case SampleFormat::FLOAT:
		return true;

	case SampleFormat::S8:
	case SampleFormat::DSD:
	case SampleFormat::UNDEFINED:
		break;
	}

	return false;
}

template<SampleFormat SF>
static void
FillWithNoise(std::span<std::byte> buffer, uint8_t channels) noexcept
{
	using value_type = typename SampleTraits<SF>::value_type;

	static_assert(std::is_signed_v<value_type>, "Unsupported noise format");

	/* amplitude is chosen to result in noise at approx -90.3dBFS */
	value_type amplitude;
	if constexpr (std::is_integral_v<value_type>) {
		static_assert(SampleTraits<SF>::BITS >= 16, "Unsupported noise format");
		amplitude = 1 << (SampleTraits<SF>::BITS - 16);
	}
	else if constexpr (std::is_floating_point_v<value_type>)
		amplitude = 1.0f / 32768.0f;

	const auto typed_data(FromBytesStrict<value_type>(buffer));
	unsigned long randval{0};

	auto p = typed_data.begin();
	for (std::size_t frame = 0; frame < typed_data.size() / channels; ++frame) {
		randval = pcm_prng(randval);
		p = std::fill_n(p, channels, randval & 0x10000 ? -amplitude : amplitude);
	}
}

StartDelayFilter::StartDelayFilter(const AudioFormat &format,
				   std::chrono::steady_clock::duration duration,
				   bool noise,
				   bool _on_reset) noexcept
	:Filter(format),
	 delay_bytes(format.TimeToSize(duration)),
	 on_reset(_on_reset)
{
	/* Round down the prelude size to a whole number of audio frames */
	const auto prelude_max_size = std::min(delay_bytes, PRELUDE_MAX_SIZE);
	const auto frame_size = format.GetFrameSize();
	const std::size_t prelude_frames = (prelude_max_size / frame_size);
	prelude = AllocatedArray<std::byte>(prelude_frames * frame_size);

	/* This filter requires that the prelude must not be zero length. */
	assert(prelude.capacity() > 0);

	if (noise && NoiseIsSupported(format.format))
		CreateNoise(format);
	else
		PcmSilence(prelude, format.format);
}

void
StartDelayFilter::CreateNoise(const AudioFormat &format) noexcept
{
	switch (format.format) {
	case SampleFormat::S16:
		FillWithNoise<SampleFormat::S16>(prelude, format.channels);
		break;
	case SampleFormat::S24_P32:
		FillWithNoise<SampleFormat::S24_P32>(prelude, format.channels);
		break;
	case SampleFormat::S32:
		FillWithNoise<SampleFormat::S32>(prelude, format.channels);
		break;
	case SampleFormat::FLOAT:
		FillWithNoise<SampleFormat::FLOAT>(prelude, format.channels);
		break;
	case SampleFormat::S8:
	case SampleFormat::DSD:
	case SampleFormat::UNDEFINED:
		std::unreachable();
	}
}

std::span<const std::byte>
StartDelayFilter::NextDelayChunk() noexcept
{
	auto next_chunk_size = std::min(delay_bytes - delay_bytes_read,
					prelude.size());
	delay_bytes_read += next_chunk_size;
	return std::span{prelude}.first(next_chunk_size);
}

std::span<const std::byte>
StartDelayFilter::FilterPCM(std::span<const std::byte> src)
{
	if (delay_bytes_read < delay_bytes)
	{
		initial_data = src;
		return NextDelayChunk();
	}

	return src;
}

std::span<const std::byte>
StartDelayFilter::ReadMore()
{
	if (delay_bytes_read < delay_bytes)
		return NextDelayChunk();

	return std::exchange(initial_data, {});
}

std::span<const std::byte>
StartDelayFilter::Flush()
{
	if (!initial_data.empty())
		return ReadMore();
	return {};
}

void
StartDelayFilter::Reset() noexcept
{
	initial_data = {};
	if (on_reset)
		delay_bytes_read = 0;
}
