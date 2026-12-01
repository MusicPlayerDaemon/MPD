// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

/* necessary because libavutil/common.h uses UINT64_C */
#define __STDC_CONSTANT_MACROS

#include "FfmpegFixture.hxx"
#include "lib/ffmpeg/ChannelLayout.hxx"
#include "lib/ffmpeg/Error.hxx"
#include "util/ScopeExit.hxx"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavformat/avio.h>
#include <libavutil/dict.h>
#include <libavutil/mathematics.h>
#include <libavutil/mem.h>
#include <libavutil/version.h>
}

#include <algorithm>
#include <cassert>
#include <cstring>
#include <new>

namespace {

void
ApplyMetadata(AVDictionary *&dict,
	      const std::vector<std::pair<std::string, std::string>> &entries)
{
	for (const auto &[k, v] : entries)
		av_dict_set(&dict, k.c_str(), v.c_str(), 0);
}

void
SetAudioChannels(AVCodecParameters &par, int channels)
{
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 25, 100)
	av_channel_layout_default(&par.ch_layout, channels);
#else
	par.channels = channels;
	par.channel_layout = ToFfmpegChannelLayout(channels);
#endif
}

void
WritePcmS16LePackets(AVFormatContext &oc, AVStream &st,
		     const FfmpegAudioTrackSpec &track,
		     AVPacket &pkt)
{
	assert(track.channels > 0);
	assert(track.samples.size() % static_cast<size_t>(track.channels) == 0);

	const size_t total_frames =
		track.samples.size() / static_cast<size_t>(track.channels);
	const AVRational sample_tb{1, track.sample_rate};

	static constexpr size_t CHUNK_FRAMES = 1024;
	size_t frame_offset = 0;

	while (frame_offset < total_frames) {
		const size_t chunk_frames =
			std::min(CHUNK_FRAMES, total_frames - frame_offset);
		const size_t chunk_samples =
			chunk_frames * static_cast<size_t>(track.channels);
		const int byte_size =
			static_cast<int>(chunk_samples * sizeof(int16_t));

		if (const int err = av_new_packet(&pkt, byte_size); err < 0)
			throw MakeFfmpegError(err, "av_new_packet() failed");

		const size_t sample_base =
			frame_offset * static_cast<size_t>(track.channels);
		for (size_t i = 0; i < chunk_samples; ++i) {
			const uint16_t v =
				static_cast<uint16_t>(track.samples[sample_base + i]);
			pkt.data[2 * i] = static_cast<uint8_t>(v & 0xffU);
			pkt.data[2 * i + 1] = static_cast<uint8_t>((v >> 8) & 0xffU);
		}

		pkt.stream_index = st.index;
		pkt.pts = pkt.dts = av_rescale_q(static_cast<int64_t>(frame_offset),
						 sample_tb, st.time_base);
		pkt.duration = av_rescale_q(static_cast<int64_t>(chunk_frames),
					    sample_tb, st.time_base);

		if (const int err = av_interleaved_write_frame(&oc, &pkt); err < 0)
			throw MakeFfmpegError(err, "av_interleaved_write_frame() failed");

		frame_offset += chunk_frames;
	}
}

} // namespace

std::optional<std::vector<std::byte>>
SynthesizeFfmpegContainer(const FfmpegContainerSpec &spec)
{
	AVFormatContext *oc = nullptr;
	if (avformat_alloc_output_context2(&oc, nullptr,
					   spec.format_name, nullptr) < 0 ||
	    oc == nullptr)
		return std::nullopt;

	AtScopeExit(&oc) {
		if (oc != nullptr) {
			if (oc->pb != nullptr) {
				uint8_t *discard = nullptr;
				avio_close_dyn_buf(oc->pb, &discard);
				av_free(discard);
				oc->pb = nullptr;
			}
			avformat_free_context(oc);
		}
	};

	ApplyMetadata(oc->metadata, spec.metadata);

	std::vector<AVStream *> video_streams;
	video_streams.reserve(spec.video_tracks.size());

	int next_stream_id = 0;
	for (const auto &vt : spec.video_tracks) {
		AVStream *st = avformat_new_stream(oc, nullptr);
		if (st == nullptr)
			throw std::bad_alloc();

		st->id = next_stream_id++;
		st->codecpar->codec_type = AVMEDIA_TYPE_VIDEO;
		st->codecpar->codec_id = vt.codec_id;
		st->codecpar->width = vt.width;
		st->codecpar->height = vt.height;
		st->time_base = AVRational{1, 25};
		st->disposition = vt.disposition;
		video_streams.push_back(st);
	}

	std::vector<AVStream *> audio_streams;
	audio_streams.reserve(spec.audio_tracks.size());

	for (const auto &at : spec.audio_tracks) {
		AVStream *st = avformat_new_stream(oc, nullptr);
		if (st == nullptr)
			throw std::bad_alloc();

		st->id = next_stream_id++;
		st->disposition = at.disposition;
		ApplyMetadata(st->metadata, at.metadata);

		st->codecpar->codec_type = AVMEDIA_TYPE_AUDIO;
		st->codecpar->codec_id = AV_CODEC_ID_PCM_S16LE;
		st->codecpar->sample_rate = at.sample_rate;
		SetAudioChannels(*st->codecpar, at.channels);
		st->codecpar->bits_per_coded_sample = 16;
		st->time_base = AVRational{1, at.sample_rate};
		audio_streams.push_back(st);
	}

	if (const int err = avio_open_dyn_buf(&oc->pb); err < 0)
		throw MakeFfmpegError(err, "avio_open_dyn_buf() failed");

	AVDictionary *opts = nullptr;
	AtScopeExit(&opts) { av_dict_free(&opts); };
	ApplyMetadata(opts, spec.muxer_options);

	if (const int err = avformat_write_header(oc, &opts); err < 0)
		throw MakeFfmpegError(err, "avformat_write_header() failed");

	AVPacket *pkt = av_packet_alloc();
	if (pkt == nullptr)
		throw std::bad_alloc();
	AtScopeExit(&pkt) { av_packet_free(&pkt); };

	for (size_t i = 0; i < video_streams.size(); ++i) {
		AVStream &st = *video_streams[i];
		const auto &vt = spec.video_tracks[i];

		for (unsigned f = 0; f < vt.frames; ++f) {
			static constexpr int DUMMY_VIDEO_BYTES = 64;
			if (const int err = av_new_packet(pkt, DUMMY_VIDEO_BYTES); err < 0)
				throw MakeFfmpegError(err, "av_new_packet() failed");

			std::memset(pkt->data, 0xaa, DUMMY_VIDEO_BYTES);
			pkt->stream_index = st.index;
			pkt->pts = pkt->dts = static_cast<int64_t>(f);
			pkt->duration = 1;

			if (const int err = av_interleaved_write_frame(oc, pkt); err < 0)
				throw MakeFfmpegError(err, "av_interleaved_write_frame() failed");
		}
	}

	for (size_t i = 0; i < audio_streams.size(); ++i)
		WritePcmS16LePackets(*oc, *audio_streams[i],
				     spec.audio_tracks[i], *pkt);

	if (const int err = av_write_trailer(oc); err < 0)
		throw MakeFfmpegError(err, "av_write_trailer() failed");

	uint8_t *raw_buf = nullptr;
	const int raw_size = avio_close_dyn_buf(oc->pb, &raw_buf);
	oc->pb = nullptr;
	AtScopeExit(raw_buf) { av_free(raw_buf); };

	if (raw_size < 0)
		throw MakeFfmpegError(raw_size, "avio_close_dyn_buf() failed");

	const auto *begin = reinterpret_cast<const std::byte *>(raw_buf);
	return std::vector<std::byte>(begin, begin + raw_size);
}
