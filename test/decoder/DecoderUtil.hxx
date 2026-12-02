// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#pragma once

#include "decoder/Client.hxx"
#include "decoder/DecoderPlugin.hxx"
#include "config/Block.hxx"
#include "pcm/AudioFormat.hxx"
#include "tag/MixRampInfo.hxx"
#include "tag/ReplayGainInfo.hxx"
#include "tag/Tag.hxx"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

/**
 * RAII helper to initialize and deinitialize a single #DecoderPlugin
 * for unit tests without initializing unrelated plugins.
 */
class ScopeDecoderPluginInit {
	const DecoderPlugin &plugin;
	bool initialized;

public:
	explicit ScopeDecoderPluginInit(const DecoderPlugin &_plugin,
					const ConfigBlock &block=ConfigBlock{})
		:plugin(_plugin), initialized(plugin.Init(block)) {}

	~ScopeDecoderPluginInit() noexcept {
		if (initialized)
			plugin.Finish();
	}

	ScopeDecoderPluginInit(const ScopeDecoderPluginInit &) = delete;
	ScopeDecoderPluginInit &operator=(const ScopeDecoderPluginInit &) = delete;

	bool IsInitialized() const noexcept {
		return initialized;
	}
};

/**
 * A reusable #DecoderClient implementation for unit tests that
 * captures the decoded audio format, metadata, timestamps, and raw
 * audio output in memory.
 */
class CaptureDecoderClient final : public DecoderClient {
	std::deque<SongTime> pending_seeks;
	bool stop_requested = false;

public:
	bool initialized = false;
	AudioFormat audio_format = AudioFormat::Undefined();
	bool seekable = false;
	SignedSongTime duration = SignedSongTime::Negative();

	std::vector<std::byte> audio;
	std::vector<Tag> tags;
	std::vector<FloatDuration> timestamps;
	std::optional<ReplayGainInfo> replay_gain;
	std::optional<MixRampInfo> mix_ramp;

	std::exception_ptr seek_error;
	unsigned seeks_completed = 0;

	/**
	 * Schedule a seek command to be delivered to the decoder
	 * plugin once decoding is underway.
	 */
	void QueueSeek(SongTime t) {
		pending_seeks.push_back(t);
	}

	void RequestStop() noexcept {
		stop_requested = true;
	}

	/**
	 * Copy the captured raw audio bytes into a host-endian
	 * int16_t sample vector.
	 */
	std::vector<int16_t> GetAudioSamplesS16() const;

	/* virtual methods from DecoderClient */
	void Ready(AudioFormat _audio_format,
		   bool _seekable,
		   SignedSongTime _duration) noexcept override;
	DecoderCommand GetCommand() noexcept override;
	bool IsStopRequested() const noexcept override;
	void CommandFinished() noexcept override;
	SongTime GetSeekTime() noexcept override;
	uint64_t GetSeekFrame() noexcept override;
	void SeekError(std::exception_ptr &&error) noexcept override;
	InputStreamPtr OpenUri(std::string_view uri) override;
	bool Seek(InputStream &is, offset_type new_offset) noexcept override;
	size_t Read(InputStream &is,
		    std::span<std::byte> dest) noexcept override;
	void SubmitTimestamp(FloatDuration t) noexcept override;
	DecoderCommand SubmitAudio(InputStream *is,
				   std::span<const std::byte> _audio,
				   uint16_t kbit_rate) noexcept override;
	DecoderCommand SubmitTag(InputStream *is, Tag &&tag) noexcept override;
	void SubmitReplayGain(const ReplayGainInfo *replay_gain_info) noexcept override;
	void SubmitMixRamp(MixRampInfo &&_mix_ramp) noexcept override;
};

struct DecoderScanResult {
	bool recognized = false;
	AudioFormat audio_format = AudioFormat::Undefined();
	SignedSongTime duration = SignedSongTime::Negative();
	Tag tag;
	std::vector<std::pair<std::string, std::string>> pairs;
};

/**
 * Decode an in-memory stream using @p plugin into @p client.
 */
void
DecodeMemoryStream(const DecoderPlugin &plugin,
		   const char *uri,
		   std::span<const std::byte> data,
		   CaptureDecoderClient &client,
		   const char *mime_type=nullptr);

/**
 * Convenience overload returning a fresh #CaptureDecoderClient.
 */
CaptureDecoderClient
DecodeMemoryStream(const DecoderPlugin &plugin,
		   const char *uri,
		   std::span<const std::byte> data,
		   const char *mime_type=nullptr);

/**
 * Scan metadata and audio format of an in-memory stream using @p plugin.
 */
DecoderScanResult
ScanMemoryStream(const DecoderPlugin &plugin,
		 const char *uri,
		 std::span<const std::byte> data,
		 const char *mime_type=nullptr);
