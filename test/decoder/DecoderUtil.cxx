// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "DecoderUtil.hxx"
#include "input/MemoryInputStream.hxx"
#include "tag/Builder.hxx"
#include "tag/Handler.hxx"
#include "thread/Mutex.hxx"
#include "uri/Extract.hxx"

#include <cassert>
#include <cstring>
#include <stdexcept>

namespace {

class CaptureTagHandler final : public FullTagHandler {
public:
	AudioFormat audio_format = AudioFormat::Undefined();
	SignedSongTime duration = SignedSongTime::Negative();
	std::vector<std::pair<std::string, std::string>> pairs;

	explicit CaptureTagHandler(TagBuilder &_tag) noexcept
		:FullTagHandler(_tag) {}

	void OnDuration(SongTime _duration) noexcept override {
		duration = _duration;
		FullTagHandler::OnDuration(_duration);
	}

	void OnPair(std::string_view key, std::string_view value) noexcept override {
		pairs.emplace_back(key, value);
	}

	void OnAudioFormat(AudioFormat af) noexcept override {
		audio_format = af;
	}
};

} // namespace

std::vector<int16_t>
CaptureDecoderClient::GetAudioSamplesS16() const
{
	assert(audio.size() % sizeof(int16_t) == 0);

	std::vector<int16_t> samples(audio.size() / sizeof(int16_t));
	if (!samples.empty())
		std::memcpy(samples.data(), audio.data(), audio.size());
	return samples;
}

void
CaptureDecoderClient::Ready(const AudioFormat _audio_format,
			    bool _seekable,
			    SignedSongTime _duration) noexcept
{
	assert(!initialized);
	assert(_audio_format.IsValid());

	initialized = true;
	audio_format = _audio_format;
	seekable = _seekable;
	duration = _duration;
}

DecoderCommand
CaptureDecoderClient::GetCommand() noexcept
{
	if (stop_requested)
		return DecoderCommand::STOP;

	if (!pending_seeks.empty())
		return DecoderCommand::SEEK;

	return DecoderCommand::NONE;
}

bool
CaptureDecoderClient::IsStopRequested() const noexcept
{
	return stop_requested;
}

void
CaptureDecoderClient::CommandFinished() noexcept
{
	if (!pending_seeks.empty()) {
		pending_seeks.pop_front();
		++seeks_completed;
	}
}

SongTime
CaptureDecoderClient::GetSeekTime() noexcept
{
	assert(!pending_seeks.empty());
	return pending_seeks.front();
}

uint64_t
CaptureDecoderClient::GetSeekFrame() noexcept
{
	assert(initialized);
	return GetSeekTime().ToScale<uint64_t>(audio_format.sample_rate);
}

void
CaptureDecoderClient::SeekError(std::exception_ptr &&error) noexcept
{
	seek_error = std::move(error);
	if (!pending_seeks.empty())
		pending_seeks.pop_front();
}

InputStreamPtr
CaptureDecoderClient::OpenUri([[maybe_unused]] std::string_view uri)
{
	throw std::runtime_error("OpenUri() is not supported in memory decoder tests");
}

bool
CaptureDecoderClient::Seek(InputStream &is, offset_type new_offset) noexcept
try {
	is.LockSeek(new_offset);
	return true;
} catch (...) {
	return false;
}

size_t
CaptureDecoderClient::Read(InputStream &is, std::span<std::byte> dest) noexcept
{
	try {
		return is.LockRead(dest);
	} catch (...) {
		return 0;
	}
}

void
CaptureDecoderClient::SubmitTimestamp(FloatDuration t) noexcept
{
	timestamps.push_back(t);
}

DecoderCommand
CaptureDecoderClient::SubmitAudio([[maybe_unused]] InputStream *is,
				  std::span<const std::byte> _audio,
				  [[maybe_unused]] uint16_t kbit_rate) noexcept
{
	audio.insert(audio.end(), _audio.begin(), _audio.end());
	return GetCommand();
}

DecoderCommand
CaptureDecoderClient::SubmitTag([[maybe_unused]] InputStream *is,
				Tag &&tag) noexcept
{
	tags.push_back(std::move(tag));
	return GetCommand();
}

void
CaptureDecoderClient::SubmitReplayGain(const ReplayGainInfo *replay_gain_info) noexcept
{
	if (replay_gain_info != nullptr)
		replay_gain = *replay_gain_info;
	else
		replay_gain.reset();
}

void
CaptureDecoderClient::SubmitMixRamp(MixRampInfo &&_mix_ramp) noexcept
{
	mix_ramp = std::move(_mix_ramp);
}

void
DecodeMemoryStream(const DecoderPlugin &plugin,
		   const char *uri,
		   std::span<const std::byte> data,
		   CaptureDecoderClient &client,
		   const char *mime_type)
{
	if (plugin.stream_decode == nullptr) {
		plugin.MemoryDecode(client, data, UriGetSuffix(uri));
		return;
	}

	Mutex mutex;
	MemoryInputStream is{uri, mutex, data, mime_type};

	plugin.StreamDecode(client, is);
}

CaptureDecoderClient
DecodeMemoryStream(const DecoderPlugin &plugin,
		   const char *uri,
		   std::span<const std::byte> data,
		   const char *mime_type)
{
	CaptureDecoderClient client;
	DecodeMemoryStream(plugin, uri, data, client, mime_type);
	return client;
}

DecoderScanResult
ScanMemoryStream(const DecoderPlugin &plugin,
		 const char *uri,
		 std::span<const std::byte> data,
		 const char *mime_type)
{
	Mutex mutex;
	MemoryInputStream is{uri, mutex, data, mime_type};

	TagBuilder tag_builder;
	CaptureTagHandler handler{tag_builder};

	DecoderScanResult result;
	result.recognized = plugin.scan_stream != nullptr
		? plugin.ScanStream(is, handler)
		: plugin.ScanMemory(data, UriGetSuffix(uri), handler);
	result.audio_format = handler.audio_format;
	result.duration = handler.duration;
	result.tag = tag_builder.Commit();
	result.pairs = std::move(handler.pairs);
	return result;
}
