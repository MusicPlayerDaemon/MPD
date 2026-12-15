// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "AdPlugDecoderPlugin.h"
#include "tag/Handler.hxx"
#include "../DecoderAPI.hxx"
#include "pcm/CheckAudioFormat.hxx"
#include "util/Domain.hxx"
#include "Log.hxx"

#include <adplug/adplug.h>
#include <adplug/emuopl.h>
#include <binstr.h>

#include <fmt/format.h>

#include <algorithm>
#include <cassert>
#include <memory>

static constexpr Domain adplug_domain("adplug");

static unsigned sample_rate;

static bool
adplug_init(const ConfigBlock &block)
{
	FmtDebug(adplug_domain, "adplug {}",
		 CAdPlug::get_version());

	sample_rate = block.GetPositiveValue("sample_rate", 48000U);
	CheckSampleRate(sample_rate);

	return true;
}

/**
 * Returns the number of frames to be rendered for the current tick.
 */
static double
adplug_tick_frames(CPlayer &player) noexcept
{
	return sample_rate / static_cast<double>(player.getrefresh());
}

/**
 * A #CFileProvider which provides one file from memory.
 */
class MemoryFileProvider final : public CFileProvider {
	const std::string &name;
	const std::span<const std::byte> src;

public:
	MemoryFileProvider(const std::string &_name,
			   std::span<const std::byte> _src) noexcept
		:name(_name), src(_src) {}

	binistream *open(std::string filename) const override {
		if (filename != name)
			return nullptr;

		/* binisstream does not modify the buffer */
		auto *f = new binisstream(const_cast<std::byte *>(src.data()),
					  src.size());
		f->setFlag(binio::BigEndian, false);
		f->setFlag(binio::FloatIEEE);
		return f;
	}

	void close(binistream *f) const override {
		delete f;
	}
};

/**
 * @param suffix the filename suffix, which AdPlug needs to
 * detect some formats
 */
static std::unique_ptr<CPlayer>
AdplugLoad(std::span<const std::byte> src, std::string_view suffix,
	   Copl &opl)
{
	const auto name = fmt::format("memory.{}", suffix);
	const MemoryFileProvider fp{name, src};
	return std::unique_ptr<CPlayer>{CAdPlug::factory(name, &opl,
							 CAdPlug::players,
							 fp)};
}

static void
adplug_memory_decode(DecoderClient &client, std::span<const std::byte> src,
		     std::string_view suffix)
{
	CEmuopl opl(sample_rate, true, true);
	opl.init();

	const auto player = AdplugLoad(src, suffix, opl);
	if (player == nullptr)
		return;

	const AudioFormat audio_format(sample_rate, SampleFormat::S16, 2);
	assert(audio_format.IsValid());

	client.Ready(audio_format, true,
		     SongTime::FromMS(player->songlength()));

	/* the number of frames which remain to be rendered for the
	   current tick */
	double frames = 0;

	while (true) {
		if (frames < 1) {
			/* advance to the next tick */
			if (!player->update())
				break;

			frames += adplug_tick_frames(*player);
			continue;
		}

		int16_t buffer[2048];
		const std::size_t n_frames = std::min<std::size_t>(frames,
								   std::size(buffer) / 2);
		opl.update(buffer, n_frames);
		frames -= n_frames;

		const auto cmd = client.SubmitAudio(nullptr,
						    std::span{buffer, n_frames * 2},
						    0);
		if (cmd == DecoderCommand::SEEK) {
			player->seek(client.GetSeekTime().ToMS());
			frames = 0;
			client.CommandFinished();
		} else if (cmd != DecoderCommand::NONE)
			break;
	}
}

static void
adplug_scan_tag(TagType type, const std::string_view value,
		TagHandler &handler) noexcept
{
	if (!value.empty())
		handler.OnTag(type, value);
}

static bool
adplug_scan_memory(std::span<const std::byte> src, std::string_view suffix,
		   TagHandler &handler) noexcept
{
	CEmuopl opl(sample_rate, true, true);
	opl.init();

	const auto player = AdplugLoad(src, suffix, opl);
	if (player == nullptr)
		return false;

	handler.OnDuration(SongTime::FromMS(player->songlength()));

	if (handler.WantTag()) {
		adplug_scan_tag(TAG_TITLE, player->gettitle(),
				handler);
		adplug_scan_tag(TAG_ARTIST, player->getauthor(),
				handler);
		adplug_scan_tag(TAG_COMMENT, player->getdesc(),
				handler);
	}

	return true;
}

static constexpr const char *adplug_suffixes[] = {
	"amd",
	"d00",
	"hsc",
	"laa",
	"rad",
	"raw",
	"sa2",
	nullptr
};

constexpr DecoderPlugin adplug_decoder_plugin{
	.name = "adplug",
	.init = adplug_init,
	.memory_decode = adplug_memory_decode,
	.scan_memory = adplug_scan_memory,
	.suffixes = adplug_suffixes,
};
