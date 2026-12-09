// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "config.h"
#include "MikmodDecoderPlugin.hxx"
#include "../DecoderAPI.hxx"
#include "../DecoderBuffer.hxx"
#include "config/Block.hxx"
#include "config/Parser.hxx"
#include "input/InputStream.hxx"
#include "pcm/CheckAudioFormat.hxx"
#include "tag/Handler.hxx"
#include "thread/Mutex.hxx"
#include "util/ByteSizes.hxx"
#include "util/Cast.hxx"
#include "util/Domain.hxx"
#include "Log.hxx"
#include "Version.h"

#include <mikmod.h>

#include <algorithm>
#include <cassert>
#include <cstdio> // for SEEK_SET, EOF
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

/**
 * An #MREADER implementation which reads from an #InputStream.
 *
 * libmikmod reads many single bytes, therefore this class uses a
 * #DecoderBuffer.
 */
class MikmodInputStream {
	MREADER reader{
		.Seek = Seek,
		.Tell = Tell,
		.Read = Read,
		.Get = Get,
		.Eof = Eof,
		.iobase = 0,
		.prev_iobase = 0,
	};

	DecoderBuffer buffer;

	/**
	 * If non-zero, then libmikmod has seeked beyond the end of
	 * the stream (which it does a lot while probing its
	 * loaders); instead of seeking the #InputStream, we remember
	 * the offset and fail all reads.
	 */
	offset_type past_end = 0;

public:
	MikmodInputStream(DecoderClient *client, InputStream &is) noexcept
		:buffer(client, is, 64_KiB) {}

	MikmodInputStream(const MikmodInputStream &) = delete;
	MikmodInputStream &operator=(const MikmodInputStream &) = delete;

	MREADER *GetReader() noexcept {
		return &reader;
	}

private:
	static MikmodInputStream &Cast(MREADER *reader) noexcept {
		return ContainerCast(*reader, &MikmodInputStream::reader);
	}

	offset_type GetPosition() const noexcept {
		return past_end != 0 ? past_end : buffer.GetOffset();
	}

	bool SeekTo(offset_type offset) noexcept {
		if (const auto &is = buffer.GetStream();
		    is.KnownSize() && offset > is.GetSize()) {
			past_end = offset;
			return true;
		}

		past_end = 0;
		return buffer.Seek(offset);
	}

	bool ReadFull(std::span<std::byte> dest) noexcept {
		if (past_end != 0)
			return dest.empty();

		while (!dest.empty()) {
			const auto src = buffer.Read();
			if (src.empty()) {
				if (!buffer.Fill())
					return false;
				continue;
			}

			const std::size_t nbytes = std::min(src.size(), dest.size());
			std::copy_n(src.begin(), nbytes, dest.begin());
			buffer.Consume(nbytes);
			dest = dest.subspan(nbytes);
		}

		return true;
	}

	/* "iobase" is the start of the module within the stream
	   (e.g. inside an UMX file); libmikmod expects SEEK_SET
	   and Tell() to be relative to it */

	static int Seek(MREADER *reader, long offset, int whence) noexcept {
		auto &mis = Cast(reader);
		const auto &is = mis.buffer.GetStream();

		offset_type base;
		switch (whence) {
		case SEEK_SET:
			base = reader->iobase;
			break;

		case SEEK_CUR:
			base = mis.GetPosition();
			break;

		case SEEK_END:
			if (!is.KnownSize())
				return -1;

			base = is.GetSize();
			break;

		default:
			return -1;
		}

		if (offset < 0 && offset_type(-offset) > base - reader->iobase)
			return -1;

		return mis.SeekTo(base + offset) ? 0 : -1;
	}

	static long Tell(MREADER *reader) noexcept {
		const auto &mis = Cast(reader);
		return mis.GetPosition() - reader->iobase;
	}

	static BOOL Read(MREADER *reader, void *ptr, size_t size) noexcept {
		auto &mis = Cast(reader);

		/* libmikmod expects all bytes to be read */
		return mis.ReadFull({static_cast<std::byte *>(ptr), size});
	}

	static int Get(MREADER *reader) noexcept {
		auto &mis = Cast(reader);
		if (mis.past_end != 0)
			return EOF;

		const auto src = mis.buffer.Need(1);
		if (src.empty())
			return EOF;

		const int ch = static_cast<int>(src.front());
		mis.buffer.Consume(1);
		return ch;
	}

	static BOOL Eof(MREADER *reader) noexcept {
		auto &mis = Cast(reader);
		const auto &is = mis.buffer.GetStream();

		if (is.KnownSize())
			return mis.GetPosition() >= is.GetSize();

		return mis.buffer.Need(1).empty();
	}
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
mikmod_decoder_stream_decode(DecoderClient &client, InputStream &is)
{
	const std::unique_lock lock{mikmod_mutex, std::try_to_lock};
	if (!lock.owns_lock())
		/* not blocking, because that would prevent this
		   thread from handling decoder commands */
		throw std::runtime_error{"libmikmod is already in use by another partition"};

	MODULE *handle;
	int ret;
	SBYTE buffer[MIKMOD_FRAME_SIZE];

	{
		MikmodInputStream mis{&client, is};
		handle = Player_LoadGeneric(mis.GetReader(), 128, 0);
	}

	if (handle == nullptr) {
		FmtWarning(mikmod_domain, "failed to load module: {}",
			   MikMod_strerror(MikMod_errno));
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
mikmod_decoder_scan_stream(InputStream &is, TagHandler &handler) noexcept
{
	/* not Player_LoadGeneric(), because that would reconfigure
	   the global mixer state used by the decoder thread */
	MikmodInputStream mis{nullptr, is};
	char *title = Player_LoadTitleGeneric(mis.GetReader());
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
	.stream_decode = mikmod_decoder_stream_decode,
	.scan_stream = mikmod_decoder_scan_stream,
	.suffixes = mikmod_decoder_suffixes,
};
