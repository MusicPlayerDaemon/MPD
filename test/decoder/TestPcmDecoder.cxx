// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "DecoderUtil.hxx"
#include "decoder/plugins/PcmDecoderPlugin.hxx"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>

TEST(DecoderPlugins, PcmL16)
{
	ScopeDecoderPluginInit init{pcm_decoder_plugin};
	ASSERT_TRUE(init.IsInitialized());

	/* RFC 2586 audio/L16 is big-endian signed 16-bit PCM */
	static constexpr std::array<std::byte, 8> raw_be{
		std::byte{0x12}, std::byte{0x34},
		std::byte{0x56}, std::byte{0x78},
		std::byte{0xfe}, std::byte{0xdc},
		std::byte{0x00}, std::byte{0x01},
	};

	const auto client =
		DecodeMemoryStream(pcm_decoder_plugin, "test.pcm", raw_be,
				   "audio/L16;rate=48000;channels=2");

	ASSERT_TRUE(client.initialized);
	EXPECT_EQ(client.audio_format,
		  AudioFormat(48000, SampleFormat::S16, 2));

	const auto samples = client.GetAudioSamplesS16();
	ASSERT_EQ(samples.size(), 4U);
	EXPECT_EQ(samples[0], static_cast<int16_t>(0x1234));
	EXPECT_EQ(samples[1], static_cast<int16_t>(0x5678));
	EXPECT_EQ(samples[2], static_cast<int16_t>(-0x0124));
	EXPECT_EQ(samples[3], static_cast<int16_t>(0x0001));
}

TEST(DecoderPlugins, PcmL16Seek)
{
	ScopeDecoderPluginInit init{pcm_decoder_plugin};
	ASSERT_TRUE(init.IsInitialized());

	/* 1000 mono frames at 10000 Hz = 100 ms (10 frames/ms) */
	static constexpr size_t FRAMES = 1000;
	std::vector<std::byte> raw_be(FRAMES * 2);
	for (size_t i = 0; i < FRAMES; ++i) {
		const uint16_t v = static_cast<uint16_t>(i);
		raw_be[2 * i] = std::byte{static_cast<uint8_t>((v >> 8) & 0xffU)};
		raw_be[2 * i + 1] = std::byte{static_cast<uint8_t>(v & 0xffU)};
	}

	/* Seek to 50 ms = frame 500 */
	static constexpr size_t SEEK_FRAME = 500;
	CaptureDecoderClient client;
	client.QueueSeek(SongTime::FromMS(50));
	DecodeMemoryStream(pcm_decoder_plugin, "seek.pcm", raw_be, client,
			   "audio/L16;rate=10000;channels=1");

	ASSERT_TRUE(client.initialized);
	EXPECT_TRUE(client.seekable);
	EXPECT_EQ(client.seeks_completed, 1U);
	EXPECT_FALSE(client.seek_error);

	/* PcmDecoderPlugin submits its first chunk before handling SEEK,
	   so verify that the tail after seeking ends cleanly at the last
	   frame and that the seek landed at frame 500. */
	const auto samples = client.GetAudioSamplesS16();
	ASSERT_GE(samples.size(), FRAMES - SEEK_FRAME);
	EXPECT_EQ(samples.back(), static_cast<int16_t>(FRAMES - 1));
	EXPECT_EQ(samples[samples.size() - (FRAMES - SEEK_FRAME)],
		  static_cast<int16_t>(SEEK_FRAME));
}
