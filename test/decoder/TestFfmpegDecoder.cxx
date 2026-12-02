// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "DecoderUtil.hxx"
#include "FfmpegFixture.hxx"
#include "decoder/plugins/FfmpegDecoderPlugin.hxx"

extern "C" {
#include <libavformat/avformat.h>
}

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

namespace {

constexpr size_t TEST_FRAMES = 4096;
constexpr int16_t MONO_SAMPLE = 0x1111;
constexpr int16_t STEREO_LEFT = 0x2233;
constexpr int16_t STEREO_RIGHT = 0x4455;

std::vector<int16_t>
MakeMonoSamples(size_t frames, int16_t value)
{
	return std::vector<int16_t>(frames, value);
}

std::vector<int16_t>
MakeStereoSamples(size_t frames, int16_t left, int16_t right)
{
	std::vector<int16_t> samples;
	samples.reserve(frames * 2);
	for (size_t i = 0; i < frames; ++i) {
		samples.push_back(left);
		samples.push_back(right);
	}
	return samples;
}

FfmpegAudioTrackSpec
MakeMonoTrack(int disposition, const char *title)
{
	FfmpegAudioTrackSpec track;
	track.sample_rate = 44100;
	track.channels = 1;
	track.disposition = disposition;
	track.metadata = {{"title", title}};
	track.samples = MakeMonoSamples(TEST_FRAMES, MONO_SAMPLE);
	return track;
}

FfmpegAudioTrackSpec
MakeStereoTrack(int disposition, const char *title)
{
	FfmpegAudioTrackSpec track;
	track.sample_rate = 48000;
	track.channels = 2;
	track.disposition = disposition;
	track.metadata = {{"title", title}};
	track.samples = MakeStereoSamples(TEST_FRAMES, STEREO_LEFT, STEREO_RIGHT);
	return track;
}

void
ExpectMonoDecoded(const CaptureDecoderClient &client)
{
	ASSERT_TRUE(client.initialized);
	EXPECT_EQ(client.audio_format,
		  AudioFormat(44100, SampleFormat::S16, 1));

	const auto samples = client.GetAudioSamplesS16();
	ASSERT_EQ(samples.size(), TEST_FRAMES);
	for (const int16_t s : samples)
		ASSERT_EQ(s, MONO_SAMPLE);
}

void
ExpectStereoDecoded(const CaptureDecoderClient &client)
{
	ASSERT_TRUE(client.initialized);
	EXPECT_EQ(client.audio_format,
		  AudioFormat(48000, SampleFormat::S16, 2));

	const auto samples = client.GetAudioSamplesS16();
	ASSERT_EQ(samples.size(), TEST_FRAMES * 2);
	for (size_t i = 0; i < TEST_FRAMES; ++i) {
		ASSERT_EQ(samples[2 * i], STEREO_LEFT);
		ASSERT_EQ(samples[2 * i + 1], STEREO_RIGHT);
	}
}

} // namespace

TEST(FfmpegDecoder, DefaultAudioStreamFirst)
{
	ScopeDecoderPluginInit init{ffmpeg_decoder_plugin};
	ASSERT_TRUE(init.IsInitialized());

	FfmpegContainerSpec spec;
	spec.format_name = "matroska";
	spec.muxer_options = {{"default_mode", "passthrough"}};
	spec.metadata = {{"album", "Multi-Stream Test"}};
	spec.audio_tracks = {
		MakeMonoTrack(AV_DISPOSITION_DEFAULT, "Default First"),
		MakeStereoTrack(0, "Non-Default Second"),
	};

	const auto data = SynthesizeFfmpegContainer(spec);
	if (!data)
		GTEST_SKIP() << "FFmpeg was built without matroska muxer";

	const auto scan = ScanMemoryStream(ffmpeg_decoder_plugin,
					   "default_first.mka", *data);
	ASSERT_TRUE(scan.recognized);
	EXPECT_EQ(scan.audio_format, AudioFormat(44100, SampleFormat::S16, 1));
	EXPECT_STREQ(scan.tag.GetValue(TAG_ALBUM), "Multi-Stream Test");
	EXPECT_STREQ(scan.tag.GetValue(TAG_TITLE), "Default First");

	const auto client = DecodeMemoryStream(ffmpeg_decoder_plugin,
					       "default_first.mka", *data);
	ExpectMonoDecoded(client);
}

TEST(FfmpegDecoder, DefaultAudioStreamSecond)
{
	ScopeDecoderPluginInit init{ffmpeg_decoder_plugin};
	ASSERT_TRUE(init.IsInitialized());

	FfmpegContainerSpec spec;
	spec.format_name = "matroska";
	spec.muxer_options = {{"default_mode", "passthrough"}};
	spec.metadata = {{"album", "Multi-Stream Test"}};
	spec.audio_tracks = {
		MakeMonoTrack(0, "Commentary Track"),
		MakeStereoTrack(AV_DISPOSITION_DEFAULT, "Main Stereo Track"),
	};

	const auto data = SynthesizeFfmpegContainer(spec);
	if (!data)
		GTEST_SKIP() << "FFmpeg was built without matroska muxer";

	const auto scan = ScanMemoryStream(ffmpeg_decoder_plugin,
					   "default_second.mka", *data);
	ASSERT_TRUE(scan.recognized);
	EXPECT_EQ(scan.audio_format, AudioFormat(48000, SampleFormat::S16, 2));
	EXPECT_STREQ(scan.tag.GetValue(TAG_ALBUM), "Multi-Stream Test");
	EXPECT_STREQ(scan.tag.GetValue(TAG_TITLE), "Main Stereo Track");

	const auto client = DecodeMemoryStream(ffmpeg_decoder_plugin,
					       "default_second.mka", *data);
	ExpectStereoDecoded(client);
}

TEST(FfmpegDecoder, NoDefaultAudioStreamFallback)
{
	ScopeDecoderPluginInit init{ffmpeg_decoder_plugin};
	ASSERT_TRUE(init.IsInitialized());

	FfmpegContainerSpec spec;
	spec.format_name = "matroska";
	spec.muxer_options = {{"default_mode", "passthrough"}};
	spec.audio_tracks = {
		MakeMonoTrack(0, "First Audio"),
		MakeStereoTrack(0, "Second Audio"),
	};

	const auto data = SynthesizeFfmpegContainer(spec);
	if (!data)
		GTEST_SKIP() << "FFmpeg was built without matroska muxer";

	const auto scan = ScanMemoryStream(ffmpeg_decoder_plugin,
					   "no_default.mka", *data);
	ASSERT_TRUE(scan.recognized);
	EXPECT_EQ(scan.audio_format, AudioFormat(44100, SampleFormat::S16, 1));
	EXPECT_STREQ(scan.tag.GetValue(TAG_TITLE), "First Audio");

	const auto client = DecodeMemoryStream(ffmpeg_decoder_plugin,
					       "no_default.mka", *data);
	ExpectMonoDecoded(client);
}

TEST(FfmpegDecoder, VideoPlusTwoAudioStreams)
{
	ScopeDecoderPluginInit init{ffmpeg_decoder_plugin};
	ASSERT_TRUE(init.IsInitialized());

	FfmpegContainerSpec spec;
	spec.format_name = "matroska";
	spec.muxer_options = {{"default_mode", "passthrough"}};
	spec.video_tracks = {
		FfmpegVideoTrackSpec{
			.codec_id = AV_CODEC_ID_MJPEG,
			.width = 16,
			.height = 16,
			.disposition = AV_DISPOSITION_DEFAULT,
			.frames = 16,
		},
	};
	spec.audio_tracks = {
		MakeMonoTrack(0, "Secondary Audio"),
		MakeStereoTrack(AV_DISPOSITION_DEFAULT, "Primary Audio"),
	};

	const auto data = SynthesizeFfmpegContainer(spec);
	if (!data)
		GTEST_SKIP() << "FFmpeg was built without matroska muxer";

	const auto scan = ScanMemoryStream(ffmpeg_decoder_plugin,
					   "video_plus_two_audio.mkv", *data);
	ASSERT_TRUE(scan.recognized);
	EXPECT_EQ(scan.audio_format, AudioFormat(48000, SampleFormat::S16, 2));
	EXPECT_STREQ(scan.tag.GetValue(TAG_TITLE), "Primary Audio");

	const auto client = DecodeMemoryStream(ffmpeg_decoder_plugin,
					       "video_plus_two_audio.mkv", *data);
	ExpectStereoDecoded(client);
}
