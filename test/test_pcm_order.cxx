// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "pcm/Order.hxx"
#include "pcm/Buffer.hxx"

#include <gtest/gtest.h>

#include <array>
#include <vector>

/* two frames; the value encodes frame number and channel position */

TEST(PcmOrder, FaadToFlac30)
{
	/* center, left, right */
	static constexpr std::array<float, 6> src{
		10, 11, 12,
		20, 21, 22,
	};

	PcmBuffer buffer;
	const auto dest = FaadToFlacChannelOrder(buffer, src, 3);
	EXPECT_EQ(std::vector<float>(dest.begin(), dest.end()),
		  (std::vector<float>{
			  11, 12, 10,
			  21, 22, 20,
		  }));
}

TEST(PcmOrder, FaadToFlac50)
{
	/* center, left, right, back left, back right */
	static constexpr std::array<float, 10> src{
		10, 11, 12, 13, 14,
		20, 21, 22, 23, 24,
	};

	PcmBuffer buffer;
	const auto dest = FaadToFlacChannelOrder(buffer, src, 5);
	EXPECT_EQ(std::vector<float>(dest.begin(), dest.end()),
		  (std::vector<float>{
			  11, 12, 10, 13, 14,
			  21, 22, 20, 23, 24,
		  }));
}

TEST(PcmOrder, FaadToFlac51)
{
	/* center, left, right, back left, back right, LFE */
	static constexpr std::array<float, 12> src{
		10, 11, 12, 13, 14, 15,
		20, 21, 22, 23, 24, 25,
	};

	PcmBuffer buffer;
	const auto dest = FaadToFlacChannelOrder(buffer, src, 6);
	EXPECT_EQ(std::vector<float>(dest.begin(), dest.end()),
		  (std::vector<float>{
			  11, 12, 10, 15, 13, 14,
			  21, 22, 20, 25, 23, 24,
		  }));
}

TEST(PcmOrder, FaadToFlacUnchanged)
{
	static constexpr std::array<float, 4> src{1, 2, 3, 4};

	PcmBuffer buffer;
	for (unsigned channels : {1U, 2U, 4U}) {
		const auto dest = FaadToFlacChannelOrder(buffer, src, channels);
		EXPECT_EQ(dest.data(), src.data());
		EXPECT_EQ(dest.size(), src.size());
	}
}
