// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "WildmidiDecoderPlugin.hxx"
#include "../DecoderAPI.hxx"
#include "tag/Handler.hxx"
#include "util/ScopeExit.hxx"
#include "fs/AllocatedPath.hxx"
#include "fs/FileSystem.hxx"
#include "fs/Path.hxx"
#include "fs/NarrowPath.hxx"
#include "lib/fmt/ToBuffer.hxx"
#include "lib/fmt/PathFormatter.hxx"
#include "PluginUnavailable.hxx"

#ifdef _WIN32
/* assume WildMidi is built as static library on Windows; without
   this, linking to the static library would fail */
#define WILDMIDI_STATIC
#endif

extern "C" {
#include <wildmidi_lib.h>
}

static constexpr AudioFormat wildmidi_audio_format{48000, SampleFormat::S16, 2};

static bool
wildmidi_init(const ConfigBlock &block)
{
	const AllocatedPath path =
		block.GetPath("config_file",
			      "/etc/timidity/timidity.cfg");

	if (!FileExists(path))
		throw PluginUnavailable{FmtBuffer<1024>("configuration file does not exist: {}",
							path)};

#ifdef LIBWILDMIDI_VERSION
	/* WildMidi_ClearError() requires libwildmidi 0.4 */
	WildMidi_ClearError();
	AtScopeExit() { WildMidi_ClearError(); };
#endif

	if (WildMidi_Init(NarrowPath(path),
			  wildmidi_audio_format.sample_rate,
			  0) != 0) {
#ifdef LIBWILDMIDI_VERSION
		/* WildMidi_GetError() requires libwildmidi 0.4 */
		throw PluginUnavailable(WildMidi_GetError());
#else
		throw PluginUnavailable("WildMidi_Init() failed");
#endif
	}

	return true;
}

static void
wildmidi_finish() noexcept
{
	WildMidi_Shutdown();
}

static DecoderCommand
wildmidi_output(DecoderClient &client, midi *wm)
{
#ifdef LIBWILDMIDI_VER_MAJOR
	/* WildMidi 0.4 has switched from "char*" to "int8_t*" */
	int8_t buffer[4096];
#else
	/* pre 0.4 */
	char buffer[4096];
#endif

	int length = WildMidi_GetOutput(wm, buffer, sizeof(buffer));
	if (length <= 0)
		return DecoderCommand::STOP;

	return client.SubmitAudio(nullptr,
				  std::span{buffer, std::size_t(length)},
				  0);
}

static void
WildmidiDecode(DecoderClient &client, midi *wm)
{
	const struct _WM_Info *info = WildMidi_GetInfo(wm);
	if (info == nullptr)
		return;

	const auto duration =
		SongTime::FromScale<uint64_t>(info->approx_total_samples,
					      wildmidi_audio_format.sample_rate);

	client.Ready(wildmidi_audio_format, true, duration);

	DecoderCommand cmd;
	do {
		info = WildMidi_GetInfo(wm);
		if (info == nullptr)
			break;

		cmd = wildmidi_output(client, wm);

		if (cmd == DecoderCommand::SEEK) {
			unsigned long seek_where = client.GetSeekFrame();

			WildMidi_FastSeek(wm, &seek_where);
			client.CommandFinished();
			cmd = DecoderCommand::NONE;
		}

	} while (cmd == DecoderCommand::NONE);
}

static void
wildmidi_file_decode(DecoderClient &client, Path path_fs)
{
	midi *wm = WildMidi_Open(NarrowPath(path_fs));
	if (wm == nullptr)
		return;

	AtScopeExit(wm) { WildMidi_Close(wm); };

	WildmidiDecode(client, wm);
}

static midi *
WildmidiOpenBuffer(std::span<const std::byte> src) noexcept
{
	/* const_cast for libwildmidi < 0.4 */
	return WildMidi_OpenBuffer(const_cast<uint8_t *>(reinterpret_cast<const uint8_t *>(src.data())),
				   src.size());
}

static void
wildmidi_memory_decode(DecoderClient &client, std::span<const std::byte> src,
			std::string_view)
{
	midi *wm = WildmidiOpenBuffer(src);
	if (wm == nullptr)
		return;

	AtScopeExit(wm) { WildMidi_Close(wm); };

	WildmidiDecode(client, wm);
}

static bool
WildmidiScan(midi *wm, TagHandler &handler) noexcept
{
	const struct _WM_Info *info = WildMidi_GetInfo(wm);
	if (info == nullptr)
		return false;

	handler.OnAudioFormat(wildmidi_audio_format);

	const auto duration =
		SongTime::FromScale<uint64_t>(info->approx_total_samples,
					      wildmidi_audio_format.sample_rate);
	handler.OnDuration(duration);

	return true;
}

static bool
wildmidi_scan_file(Path path_fs, TagHandler &handler) noexcept
{
	midi *wm = WildMidi_Open(NarrowPath(path_fs));
	if (wm == nullptr)
		return false;

	AtScopeExit(wm) { WildMidi_Close(wm); };

	return WildmidiScan(wm, handler);
}

static bool
wildmidi_scan_memory(std::span<const std::byte> src, std::string_view,
			TagHandler &handler) noexcept
{
	midi *wm = WildmidiOpenBuffer(src);
	if (wm == nullptr)
		return false;

	AtScopeExit(wm) { WildMidi_Close(wm); };

	return WildmidiScan(wm, handler);
}

static constexpr const char *wildmidi_suffixes[] = {
	"mid",
	nullptr
};

constexpr DecoderPlugin wildmidi_decoder_plugin{
	.name = "wildmidi",
	.init = wildmidi_init,
	.finish = wildmidi_finish,
	.file_decode = wildmidi_file_decode,
	.memory_decode = wildmidi_memory_decode,
	.scan_file = wildmidi_scan_file,
	.scan_memory = wildmidi_scan_memory,
	.suffixes = wildmidi_suffixes,
};
