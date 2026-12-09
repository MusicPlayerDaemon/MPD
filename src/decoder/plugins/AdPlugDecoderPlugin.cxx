// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "AdPlugDecoderPlugin.h"
#include "tag/Handler.hxx"
#include "../DecoderAPI.hxx"
#include "pcm/CheckAudioFormat.hxx"
#include "fs/Path.hxx"
#include "util/Domain.hxx"
#include "Log.hxx"

#include <adplug/adplug.h>
#include <adplug/emuopl.h>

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

static void
adplug_file_decode(DecoderClient &client, Path path_fs)
{
	CEmuopl opl(sample_rate, true, true);
	opl.init();

	const std::unique_ptr<CPlayer> player{CAdPlug::factory(path_fs.c_str(), &opl)};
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
adplug_scan_file(Path path_fs, TagHandler &handler) noexcept
{
	CEmuopl opl(sample_rate, true, true);
	opl.init();

	CPlayer *player = CAdPlug::factory(path_fs.c_str(), &opl);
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

	delete player;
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
	.file_decode = adplug_file_decode,
	.scan_file = adplug_scan_file,
	.suffixes = adplug_suffixes,
};
