// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "config.h"
#include "MikmodDecoderPlugin.hxx"
#include "../DecoderAPI.hxx"
#include "lib/fmt/PathFormatter.hxx"
#include "config/Block.hxx"
#include "config/Parser.hxx"
#include "pcm/CheckAudioFormat.hxx"
#include "tag/Handler.hxx"
#include "fs/NarrowPath.hxx"
#include "fs/Path.hxx"
#include "thread/Mutex.hxx"
#include "util/Domain.hxx"
#include "Log.hxx"
#include "Version.h"

#include <mikmod.h>

#include <cassert>
#include <limits>
#include <mutex>
#include <stdexcept>

static constexpr Domain mikmod_domain("mikmod");

/* this is largely copied from alsaplayer */

static constexpr size_t MIKMOD_FRAME_SIZE = 4096;

static BOOL
mikmod_mpd_init()
{
	return VC_Init();
}

static void
mikmod_mpd_exit()
{
	VC_Exit();
}

static void
mikmod_mpd_update()
{
}

static BOOL
mikmod_mpd_is_present()
{
	return true;
}

static constexpr char drv_name[] = PACKAGE_NAME;
static constexpr char drv_version[] = VERSION;
static constexpr char drv_alias[] = PACKAGE;

static MDRIVER drv_mpd = {
	nullptr,
	drv_name,
	drv_version,
	0,
	255,
	drv_alias,
	nullptr,  /* CmdLineHelp */
	nullptr,  /* CommandLine */
	mikmod_mpd_is_present,
	VC_SampleLoad,
	VC_SampleUnload,
	VC_SampleSpace,
	VC_SampleLength,
	mikmod_mpd_init,
	mikmod_mpd_exit,
	nullptr,
	VC_SetNumVoices,
	VC_PlayStart,
	VC_PlayStop,
	mikmod_mpd_update,
	nullptr,
	VC_VoiceSetVolume,
	VC_VoiceGetVolume,
	VC_VoiceSetFrequency,
	VC_VoiceGetFrequency,
	VC_VoiceSetPanning,
	VC_VoiceGetPanning,
	VC_VoicePlay,
	VC_VoiceStop,
	VC_VoiceStopped,
	VC_VoiceGetPosition,
	VC_VoiceRealVolume
};

static bool mikmod_loop;
static unsigned mikmod_sample_rate;

/**
 * libmikmod's player and mixer state is global, so only one decoder
 * thread (i.e. one partition) may use it at a time.
 */
static Mutex mikmod_mutex;

static bool
mikmod_decoder_init(const ConfigBlock &block)
{
	static char params[] = "";

	mikmod_loop = block.GetBlockValue("loop", false);
	if (const auto *param = block.GetBlockParam("sample_rate"))
		mikmod_sample_rate = param->With([](const char *s){
			const unsigned sample_rate = ParsePositive(s);
			CheckSampleRate(sample_rate);

			/* md_mixfreq is only 16 bit wide */
			if (sample_rate > std::numeric_limits<decltype(md_mixfreq)>::max())
				throw std::invalid_argument{"Sample rate too large for libmikmod"};

			return sample_rate;
		});
	else
		mikmod_sample_rate = 44100;

	md_device = 0;
	md_reverb = 0;

	MikMod_RegisterDriver(&drv_mpd);
	MikMod_RegisterAllLoaders();

	md_pansep = 64;
	md_mixfreq = mikmod_sample_rate;
	md_mode = (DMODE_SOFT_MUSIC | DMODE_INTERP | DMODE_STEREO |
		   DMODE_16BITS);

	if (MikMod_Init(params)) {
		FmtError(mikmod_domain,
			 "Could not init MikMod: {}",
			 MikMod_strerror(MikMod_errno));
		return false;
	}

	return true;
}

static void
mikmod_decoder_finish() noexcept
{
	MikMod_Exit();
}

static void
mikmod_decoder_file_decode(DecoderClient &client, Path path_fs)
{
	const std::unique_lock lock{mikmod_mutex, std::try_to_lock};
	if (!lock.owns_lock())
		/* not blocking, because that would prevent this
		   thread from handling decoder commands */
		throw std::runtime_error{"libmikmod is already in use by another partition"};

	auto np = NarrowPath(path_fs);

	MODULE *handle;
	int ret;
	SBYTE buffer[MIKMOD_FRAME_SIZE];

	handle = Player_Load(np.c_str(), 128, 0);

	if (handle == nullptr) {
		FmtError(mikmod_domain, "failed to open mod: {}", path_fs);
		return;
	}

	handle->loop = mikmod_loop;

	const AudioFormat audio_format(mikmod_sample_rate, SampleFormat::S16, 2);
	assert(audio_format.IsValid());

	client.Ready(audio_format, false, SignedSongTime::Negative());

	Player_Start(handle);

	DecoderCommand cmd = DecoderCommand::NONE;
	while (cmd == DecoderCommand::NONE && Player_Active()) {
		ret = VC_WriteBytes(buffer, sizeof(buffer));
		cmd = client.SubmitAudio(nullptr,
					 std::span{buffer, std::size_t(ret)},
					 0);
	}

	Player_Stop();
	Player_Free(handle);
}

static bool
mikmod_decoder_scan_file(Path path_fs, TagHandler &handler) noexcept
{
	/* not Player_Load(), because that would reconfigure the
	   global mixer state used by the decoder thread */
	char *title = Player_LoadTitle(NarrowPath{path_fs}.c_str());
	if (title == nullptr)
		return false;

	if (*title != 0)
		handler.OnTag(TAG_TITLE, title);
	MikMod_free(title);
	return true;
}

static constexpr const char *mikmod_decoder_suffixes[] = {
	"669",
	"amf",
	"dsm",
	"far",
	"gdm",
	"imf",
	"it",
	"med",
	"mod",
	"mtm",
	"okt",
	"s3m",
	"stm",
	"stx",
	"ult",
	"umx",
	"uni",
	"xm",
	nullptr
};

constexpr DecoderPlugin mikmod_decoder_plugin{
	.name = "mikmod",
	.init = mikmod_decoder_init,
	.finish = mikmod_decoder_finish,
	.file_decode = mikmod_decoder_file_decode,
	.scan_file = mikmod_decoder_scan_file,
	.suffixes = mikmod_decoder_suffixes,
};
