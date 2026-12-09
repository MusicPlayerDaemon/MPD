// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "OpenmptDecoderPlugin.hxx"
#include "ModCommon.hxx"
#include "../DecoderAPI.hxx"
#include "input/InputStream.hxx"
#include "tag/Handler.hxx"
#include "tag/Type.hxx"
#include "util/Domain.hxx"
#include "util/StringStrip.hxx"
#include "Log.hxx"

#include <libopenmpt/libopenmpt.hpp>

#include <algorithm>
#include <cassert>
#include <optional>

static constexpr Domain openmpt_domain("openmpt");

static constexpr size_t OPENMPT_FRAME_SIZE = 4096;
static constexpr int32_t OPENMPT_SAMPLE_RATE = 48000;

static int openmpt_repeat_count;
static int openmpt_stereo_separation;
static int openmpt_interpolation_filter;
static bool openmpt_override_mptm_interp_filter;
static int openmpt_volume_ramping;
static bool openmpt_sync_samples;
static std::string_view openmpt_at_end;
static bool openmpt_emulate_amiga;
#if OPENMPT_API_VERSION_AT_LEAST(0,5,0)
static std::string_view openmpt_emulate_amiga_type;
#endif

static bool
openmpt_decoder_init(const ConfigBlock &block)
{
	openmpt_repeat_count = block.GetBlockValue("repeat_count", 0);
	openmpt_stereo_separation = block.GetBlockValue("stereo_separation", 100);
	openmpt_interpolation_filter = block.GetBlockValue("interpolation_filter", 0);
	openmpt_override_mptm_interp_filter = block.GetBlockValue("override_mptm_interp_filter", false);
	openmpt_volume_ramping = block.GetBlockValue("volume_ramping", -1);
	openmpt_sync_samples = block.GetBlockValue("sync_samples", true);
	openmpt_at_end = block.GetBlockValue("at_end", "fadeout");
	openmpt_emulate_amiga = block.GetBlockValue("emulate_amiga", true);
#if OPENMPT_API_VERSION_AT_LEAST(0,5,0)
	openmpt_emulate_amiga_type = block.GetBlockValue("emulate_amiga_type", "auto");
#endif

	return true;
}

/**
 * Calculate the playback duration from the duration of one pass
 * (libopenmpt does not consider the repeat count).
 */
static SignedSongTime
GetDuration(double pass_duration) noexcept
{
	if (openmpt_repeat_count < 0)
		/* repeat forever */
		return SignedSongTime::Negative();

	return SignedSongTime::FromS(pass_duration * (openmpt_repeat_count + 1));
}

static void
mod_decode(DecoderClient &client, InputStream &is)
{
	int ret;

	const auto buffer = mod_loadfile(&openmpt_domain, &client, is);
	if (buffer == nullptr) {
		LogWarning(openmpt_domain, "could not load stream");
		return;
	}

	std::optional<openmpt::module> m;
	try {
		m.emplace(buffer.data(), buffer.size());
	} catch (...) {
		/* not a module supported by libopenmpt; let other
		   plugins try */
		LogError(std::current_exception(), "libopenmpt failed");
		return;
	}

	auto &mod = *m;

	/* alter settings */
	mod.set_repeat_count(openmpt_repeat_count);
	mod.set_render_param(mod.RENDER_STEREOSEPARATION_PERCENT, openmpt_stereo_separation);
	mod.set_render_param(mod.RENDER_INTERPOLATIONFILTER_LENGTH, openmpt_interpolation_filter);
	if (!openmpt_override_mptm_interp_filter && mod.get_metadata("type") == "mptm") {
		/* The MPTM format has a setting for which interpolation filter should be used.
		 * If we want to play the module back the way the composer intended it,
		 * we have to set the interpolation filter setting in libopenmpt back to 0: internal default. */
		mod.set_render_param(mod.RENDER_INTERPOLATIONFILTER_LENGTH, 0);
	}
	mod.set_render_param(mod.RENDER_VOLUMERAMPING_STRENGTH, openmpt_volume_ramping);
#if OPENMPT_API_VERSION_AT_LEAST(0,5,0)
	mod.ctl_set_boolean("seek.sync_samples", openmpt_sync_samples);
	mod.ctl_set_boolean("render.resampler.emulate_amiga", openmpt_emulate_amiga);
	mod.ctl_set_text("render.resampler.emulate_amiga_type", openmpt_emulate_amiga_type);
	mod.ctl_set_text("play.at_end", openmpt_at_end);
#else
	mod.ctl_set("seek.sync_samples", std::to_string((unsigned)openmpt_sync_samples));
	mod.ctl_set("render.resampler.emulate_amiga", std::to_string((unsigned)openmpt_emulate_amiga));
	mod.ctl_set("play.at_end", std::string{openmpt_at_end});
#endif

	static constexpr unsigned channels = 2;
	static constexpr AudioFormat audio_format(OPENMPT_SAMPLE_RATE, SampleFormat::FLOAT, channels);
	assert(audio_format.IsValid());

	const double pass_duration = mod.get_duration_seconds();

	client.Ready(audio_format, true, GetDuration(pass_duration));

	DecoderCommand cmd;
	do {
		float audio_buffer[OPENMPT_FRAME_SIZE / sizeof(float)];
		ret = mod.read_interleaved_stereo(OPENMPT_SAMPLE_RATE,
						  OPENMPT_FRAME_SIZE / channels / sizeof(float),
						  audio_buffer);
		if (ret <= 0)
			break;

		cmd = client.SubmitAudio(nullptr,
					 std::span{audio_buffer, ret * channels},
					 0);

		if (cmd == DecoderCommand::SEEK) {
			/* libopenmpt can only seek within one
			   pass, and seeking resets its repeat
			   counter */
			const double t = client.GetSeekTime().ToDoubleS();
			const int pass = pass_duration > 0
				? static_cast<int>(t / pass_duration)
				: 0;
			mod.set_position_seconds(t - pass * pass_duration);
			if (openmpt_repeat_count > 0)
				mod.set_repeat_count(std::max(openmpt_repeat_count - pass, 0));
			client.CommandFinished();
		}

	} while (cmd != DecoderCommand::STOP);
}

static void
ScanTag(TagHandler &handler, TagType type, std::string_view value) noexcept
{
	/* e.g. the "message" of MOD files is made of sample names,
	   one per line, many of which are empty */
	value = StripRight(value);

	if (!value.empty())
		handler.OnTag(type, value);
}

static bool
openmpt_scan_stream(InputStream &is, TagHandler &handler) noexcept
try {
	const auto buffer = mod_loadfile(&openmpt_domain, nullptr, is);
	if (buffer == nullptr) {
		LogWarning(openmpt_domain, "could not load stream");
		return false;
	}

	openmpt::module mod(buffer.data(), buffer.size());

	if (const auto duration = GetDuration(mod.get_duration_seconds());
	    !duration.IsNegative())
		handler.OnDuration(SongTime{duration});

	/* Tagging */
	ScanTag(handler, TAG_TITLE, mod.get_metadata("title"));
	ScanTag(handler, TAG_ARTIST, mod.get_metadata("artist"));
	ScanTag(handler, TAG_COMMENT, mod.get_metadata("message"));
	ScanTag(handler, TAG_DATE, mod.get_metadata("date"));
	ScanTag(handler, TAG_PERFORMER, mod.get_metadata("tracker"));

	return true;
} catch (...) {
	/* libopenmpt usually throws openmpt::exception, but "may
	   additionally throw any exception thrown by the standard
	   library which are all derived from std::exception", we
	   let's just catch all here */
	LogError(std::current_exception(), "libopenmpt failed");
	return false;
}

static constexpr const char *mod_suffixes[] = {
	"mptm", "mod", "s3m", "xm", "it", "669", "amf", "ams",
	"c67", "dbm", "digi", "dmf", "dsm", "dtm", "far", "imf",
	"ice", "j2b", "m15", "mdl", "med", "mms", "mt2", "mtm",
	"nst", "okt", "plm", "psm", "pt36", "ptm", "sfx", "sfx2",
	"st26", "stk", "stm", "stp", "ult", "wow", "gdm", "mo3",
	"oxm", "umx", "xpk", "ppm", "mmcmp",
	nullptr
};

constexpr DecoderPlugin openmpt_decoder_plugin{
	.name = "openmpt",
	.init = openmpt_decoder_init,
	.stream_decode = mod_decode,
	.scan_stream = openmpt_scan_stream,
	.suffixes = mod_suffixes,
};
