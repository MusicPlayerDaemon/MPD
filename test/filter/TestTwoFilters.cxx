// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "ChunkedFilter.hxx"
#include "BufferingFilter.hxx"
#include "ThrowingFilter.hxx"
#include "PreparedPassFilter.hxx"
#include "filter/NullFilter.hxx"
#include "filter/plugins/TwoFilters.hxx"

#include <gtest/gtest.h>

#include <memory>
#include <stdexcept>
#include <string_view>

inline constexpr AudioFormat test_audio_format{44100, SampleFormat::S8, 1};

static constexpr AudioFormat format_s8 = test_audio_format;
static constexpr AudioFormat format_s16{48000, SampleFormat::S16, 2};

static AllocatedArray<std::byte>
MakeData(std::size_t begin, std::size_t end) noexcept
{
	assert(begin < end);
	AllocatedArray<std::byte> result{end - begin};
	for (std::size_t i = 0; i < result.size(); ++i)
		result[i] = std::byte(begin + i);
	return result;
}

static AllocatedArray<std::byte>
Concat(std::span<const std::byte> a, std::span<const std::byte> b) noexcept
{
	AllocatedArray<std::byte> result{a.size() + b.size()};
	auto i = result.begin();
	i = std::copy(a.begin(), a.end(), i);
	i = std::copy(b.begin(), b.end(), i);
	assert(i == result.end());
	return result;
}

static constexpr bool
operator==(const std::vector<std::byte> &a, std::span<const std::byte> b) noexcept
{
	return std::equal(a.begin(), a.end(), b.begin(), b.end());
}

static std::vector<std::byte>
ToVector(std::span<const std::byte> src) noexcept
{
	return {src.begin(), src.end()};
}

static void
Append(std::vector<std::byte> &dest, std::span<const std::byte> src)
{
	dest.insert(dest.end(), src.begin(), src.end());
}

/**
 * Call FilterPCM() and, if it returned something, ReadMore() until
 * it returns nothing, like the Filter API documents it, and return
 * all output.
 */
static std::vector<std::byte>
FilterAll(Filter &filter, std::span<const std::byte> src)
{
	std::vector<std::byte> result;

	const auto first = filter.FilterPCM(src);
	if (first.empty())
		return result;

	Append(result, first);
	while (true) {
		const auto dest = filter.ReadMore();
		if (dest.empty())
			break;
		Append(result, dest);
	}

	return result;
}

/**
 * Call Flush() until it returns nothing and return all output.
 */
static std::vector<std::byte>
FlushAll(Filter &filter)
{
	std::vector<std::byte> result;

	while (true) {
		const auto dest = filter.Flush();
		if (dest.empty())
			break;
		Append(result, dest);
	}

	return result;
}

TEST(TwoFilters, OutAudioFormat)
{
	const TwoFilters filter{
		std::make_unique<NullFilter>(format_s8),
		std::make_unique<NullFilter>(format_s16),
	};

	EXPECT_EQ(filter.GetOutAudioFormat(), format_s16);
}

TEST(TwoFilters, PassThrough)
{
	/* both filters return data in chunks of different sizes,
	   and the second one does not copy its input */
	TwoFilters filter{
		std::make_unique<ChunkedFilter>(test_audio_format, 3, true, MakeData(10, 15)),
		std::make_unique<ChunkedFilter>(test_audio_format, 2, false, MakeData(15, 17)),
	};

	EXPECT_EQ(FilterAll(filter, MakeData(0, 10)), MakeData(0, 10));
	EXPECT_EQ(FlushAll(filter), MakeData(10, 17));
}

TEST(TwoFilters, FilterPCMFirstEmpty)
{
	/* the first filter holds back all data until it is
	   flushed */
	TwoFilters filter{
		std::make_unique<BufferingFilter>(format_s8, 100),
		std::make_unique<ChunkedFilter>(test_audio_format, 2, false),
	};

	EXPECT_TRUE(FilterAll(filter, MakeData(0, 5)).empty());
	EXPECT_EQ(FlushAll(filter), MakeData(0, 5));
}

TEST(TwoFilters, FilterPCMSecondEmpty)
{
	/* the second filter holds back all data until it is
	   flushed */
	TwoFilters filter{
		std::make_unique<ChunkedFilter>(test_audio_format, 100, true),
		std::make_unique<BufferingFilter>(format_s8, 100),
	};

	EXPECT_TRUE(FilterAll(filter, MakeData(0, 5)).empty());
	EXPECT_TRUE(FilterAll(filter, MakeData(5, 10)).empty());
	EXPECT_EQ(FlushAll(filter), MakeData(0, 10));
}

TEST(TwoFilters, FilterPCMSecondEmptyFirstMore)
{
	/* the second filter returns nothing for the first chunk of
	   the first filter's FilterPCM() output; FilterPCM() must
	   not return nothing, because the caller would then not
	   call ReadMore() */
	TwoFilters filter{
		std::make_unique<ChunkedFilter>(test_audio_format, 4, true),
		std::make_unique<BufferingFilter>(format_s8, 10),
	};

	EXPECT_EQ(ToVector(filter.FilterPCM(MakeData(0, 20))), MakeData(0, 10));
	EXPECT_EQ(ToVector(filter.ReadMore()), MakeData(10, 12));
	EXPECT_EQ(ToVector(filter.ReadMore()), MakeData(12, 16));
	EXPECT_EQ(ToVector(filter.ReadMore()), MakeData(16, 20));
	EXPECT_TRUE(filter.ReadMore().empty());
	EXPECT_TRUE(FlushAll(filter).empty());
}

TEST(TwoFilters, FilterPCMSecondEmptyFirstDrained)
{
	/* FilterPCM() returns nothing, but only after all of the
	   first filter's output has been passed to the second
	   filter, so the next FilterPCM() call is legal */
	TwoFilters filter{
		std::make_unique<ChunkedFilter>(test_audio_format, 4, false),
		std::make_unique<BufferingFilter>(format_s8, 10),
	};

	EXPECT_TRUE(FilterAll(filter, MakeData(0, 6)).empty());
	EXPECT_EQ(FilterAll(filter, MakeData(6, 20)), MakeData(0, 20));
	EXPECT_TRUE(FlushAll(filter).empty());
}

TEST(TwoFilters, Nested)
{
	/* a TwoFilters inside a TwoFilters, as created by filter
	   chains */
	TwoFilters filter{
		std::make_unique<TwoFilters>(
			std::make_unique<ChunkedFilter>(test_audio_format, 3, true),
			std::make_unique<BufferingFilter>(format_s8, 7)),
		std::make_unique<ChunkedFilter>(test_audio_format, 2, false),
	};

	EXPECT_TRUE(FilterAll(filter, MakeData(0, 5)).empty());
	EXPECT_EQ(FilterAll(filter, MakeData(5, 20)), MakeData(0, 20));
	EXPECT_EQ(FilterAll(filter, MakeData(20, 30)), MakeData(20, 30));
	EXPECT_TRUE(FlushAll(filter).empty());
}

TEST(TwoFilters, ReadMoreKeepsInputValid)
{
	/* the second filter refers to the first filter's output,
	   which must stay valid until the second filter has
	   returned all of it */
	TwoFilters filter{
		std::make_unique<ChunkedFilter>(test_audio_format, 4, true),
		std::make_unique<ChunkedFilter>(test_audio_format, 2, false),
	};

	EXPECT_EQ(FilterAll(filter, MakeData(0, 8)), MakeData(0, 8));
	EXPECT_TRUE(FlushAll(filter).empty());
}

TEST(TwoFilters, ReadMoreSecondEmpty)
{
	/* the second filter returns nothing for some of the first
	   filter's ReadMore() chunks; all data must arrive
	   nonetheless */
	TwoFilters filter{
		std::make_unique<ChunkedFilter>(test_audio_format, 4, true),
		std::make_unique<BufferingFilter>(format_s8, 10),
	};

	EXPECT_EQ(FilterAll(filter, MakeData(0, 20)), MakeData(0, 20));
	EXPECT_TRUE(FlushAll(filter).empty());
}

TEST(TwoFilters, ReadMoreEmpty)
{
	/* nothing was submitted */
	TwoFilters filter{
		std::make_unique<ChunkedFilter>(test_audio_format, 4, true),
		std::make_unique<ChunkedFilter>(test_audio_format, 4, true),
	};

	EXPECT_TRUE(filter.ReadMore().empty());
}

TEST(TwoFilters, FlushKeepsInputValid)
{
	/* the second filter refers to the first filter's Flush()
	   output, which must stay valid until the second filter has
	   returned all of it */
	TwoFilters filter{
		std::make_unique<ChunkedFilter>(test_audio_format, 4, true, MakeData(4, 8)),
		std::make_unique<ChunkedFilter>(test_audio_format, 2, false, MakeData(8, 10)),
	};

	EXPECT_EQ(FilterAll(filter, MakeData(0, 4)), MakeData(0, 4));
	EXPECT_EQ(FlushAll(filter), MakeData(4, 10));

	/* calling Flush() again is harmless */
	EXPECT_TRUE(filter.Flush().empty());
}

TEST(TwoFilters, FlushSecondEmpty)
{
	/* the second filter returns nothing for some of the first
	   filter's Flush() chunks; all data must arrive
	   nonetheless */
	TwoFilters filter{
		std::make_unique<ChunkedFilter>(test_audio_format, 4, true, MakeData(20, 40)),
		std::make_unique<BufferingFilter>(format_s8, 10),
	};

	EXPECT_TRUE(FilterAll(filter, MakeData(0, 4)).empty());
	EXPECT_EQ(FlushAll(filter), Concat(MakeData(0, 4), MakeData(20, 40)));
}

TEST(TwoFilters, FlushEmpty)
{
	/* nothing was submitted */
	TwoFilters filter{
		std::make_unique<BufferingFilter>(format_s8, 4),
		std::make_unique<BufferingFilter>(format_s8, 4),
	};

	EXPECT_TRUE(FlushAll(filter).empty());
}

TEST(TwoFilters, Reset)
{
	/* Reset() resets both filters, i.e. data held back by
	   either one is dropped */
	TwoFilters filter{
		std::make_unique<BufferingFilter>(format_s8, 4),
		std::make_unique<BufferingFilter>(format_s8, 100),
	};

	/* the first filter holds back data */
	EXPECT_TRUE(FilterAll(filter, MakeData(0, 3)).empty());
	filter.Reset();

	/* the first filter passes data through now, and the second
	   one holds it back */
	EXPECT_TRUE(FilterAll(filter, MakeData(10, 16)).empty());
	filter.Reset();

	EXPECT_TRUE(FilterAll(filter, MakeData(20, 23)).empty());
	EXPECT_EQ(FlushAll(filter), MakeData(20, 23));
}

TEST(TwoFilters, Exceptions)
{
	TwoFilters first_throws{
		std::make_unique<ThrowingFilter>(test_audio_format),
		std::make_unique<ChunkedFilter>(test_audio_format, 4, true),
	};

	EXPECT_THROW(first_throws.FilterPCM(MakeData(0, 4)), std::runtime_error);
	EXPECT_THROW(first_throws.ReadMore(), std::runtime_error);
	EXPECT_THROW(first_throws.Flush(), std::runtime_error);

	TwoFilters second_throws{
		std::make_unique<ChunkedFilter>(test_audio_format, 4, true),
		std::make_unique<ThrowingFilter>(test_audio_format),
	};

	EXPECT_THROW(second_throws.FilterPCM(MakeData(0, 4)), std::runtime_error);
	EXPECT_THROW(second_throws.ReadMore(), std::runtime_error);
	EXPECT_THROW(second_throws.Flush(), std::runtime_error);
}

TEST(PreparedTwoFilters, Open)
{
	/* the first filter changes the input format and produces a
	   different output format, which is the second filter's
	   input format */
	auto first_opened_with = AudioFormat::Undefined();
	auto second_opened_with = AudioFormat::Undefined();

	PreparedTwoFilters prepared{
		std::make_unique<PreparedPassFilter>(format_s16, format_s8,
						     first_opened_with),
		std::make_unique<PreparedPassFilter>(AudioFormat::Undefined(),
						     format_s16,
						     second_opened_with),
		"second",
	};

	AudioFormat audio_format{44100, SampleFormat::FLOAT, 2};
	const auto filter = prepared.Open(audio_format);

	EXPECT_EQ(audio_format, format_s16);
	EXPECT_EQ(first_opened_with, format_s16);
	EXPECT_EQ(second_opened_with, format_s8);
	EXPECT_EQ(filter->GetOutAudioFormat(), format_s16);
}

TEST(PreparedTwoFilters, OpenMismatch)
{
	/* the second filter does not accept the first filter's
	   output format */
	auto first_opened_with = AudioFormat::Undefined();
	auto second_opened_with = AudioFormat::Undefined();

	PreparedTwoFilters prepared{
		std::make_unique<PreparedPassFilter>(AudioFormat::Undefined(),
						     format_s8,
						     first_opened_with),
		std::make_unique<PreparedPassFilter>(format_s16,
						     AudioFormat::Undefined(),
						     second_opened_with),
		"second",
	};

	AudioFormat audio_format = format_s8;

	try {
		prepared.Open(audio_format);
		FAIL() << "Open() did not throw";
	} catch (const std::runtime_error &e) {
		EXPECT_NE(std::string_view{e.what()}.find("\"second\""),
			  std::string_view::npos) << e.what();
	}
}

TEST(ChainFilters, Null)
{
	auto opened_with = AudioFormat::Undefined();
	const auto make = [&opened_with]() -> std::unique_ptr<PreparedFilter> {
		return std::make_unique<PreparedPassFilter>(AudioFormat::Undefined(),
							    AudioFormat::Undefined(),
							    opened_with);
	};

	/* both nullptr */
	EXPECT_EQ(ChainFilters(std::unique_ptr<PreparedFilter>{},
			       std::unique_ptr<PreparedFilter>{},
			       "second"),
		  nullptr);

	/* only one of them is nullptr: return the other one */
	auto first = make();
	const auto *const first_ptr = first.get();
	EXPECT_EQ(ChainFilters(std::move(first),
			       std::unique_ptr<PreparedFilter>{},
			       "second").get(),
		  first_ptr);

	auto second = make();
	const auto *const second_ptr = second.get();
	EXPECT_EQ(ChainFilters(std::unique_ptr<PreparedFilter>{},
			       std::move(second),
			       "second").get(),
		  second_ptr);

	/* both non-nullptr: chain them */
	auto first_opened_with = AudioFormat::Undefined();
	auto second_opened_with = AudioFormat::Undefined();
	const auto chained =
		ChainFilters(std::make_unique<PreparedPassFilter>(AudioFormat::Undefined(),
								  format_s8,
								  first_opened_with),
			     std::make_unique<PreparedPassFilter>(AudioFormat::Undefined(),
								  format_s16,
								  second_opened_with),
			     "second");

	AudioFormat audio_format = format_s16;
	const auto filter = chained->Open(audio_format);
	EXPECT_EQ(first_opened_with, format_s16);
	EXPECT_EQ(second_opened_with, format_s8);
	EXPECT_EQ(filter->GetOutAudioFormat(), format_s16);
}
