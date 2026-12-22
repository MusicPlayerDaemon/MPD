// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

/* necessary because libavutil/common.h uses UINT64_C */
#define __STDC_CONSTANT_MACROS

#include "SacdDecoderPlugin.hxx"
#include "FfmpegDecoderPlugin.hxx"
#include "FfmpegMetaData.hxx"
#include "../DecoderAPI.hxx"
#include "lib/ffmpeg/Error.hxx"
#include "lib/ffmpeg/Format.hxx"
#include "lib/ffmpeg/Init.hxx"
#include "lib/ffmpeg/SampleFormat.hxx"
#include "lib/ffmpeg/Time.hxx"
#include "lib/fmt/RuntimeError.hxx"
#include "pcm/CheckAudioFormat.hxx"
#include "song/DetachedSong.hxx"
#include "tag/Builder.hxx"
#include "tag/Handler.hxx"
#include "fs/AllocatedPath.hxx"
#include "fs/FileSystem.hxx"
#include "fs/NarrowPath.hxx"
#include "fs/Path.hxx"
#include "io/FileReader.hxx"
#include "util/CharUtil.hxx"
#include "util/Domain.hxx"
#include "util/ScopeExit.hxx"
#include "util/StringCompare.hxx"
#include "Log.hxx"

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/dict.h>
#include <libavutil/error.h>
}

#include <fmt/format.h>

#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>

using std::string_view_literals::operator""sv;

static constexpr Domain sacd_domain("sacd");

static constexpr char SUBTRACK_PREFIX[] = "track_";

static const AVInputFormat *sacd_input_format;
static const char *sacd_area = "stereo";

static bool
sacd_init(const ConfigBlock &block)
{
	const std::string_view area = block.GetBlockValue("area", "stereo");
	if (area == "stereo"sv)
		sacd_area = "stereo";
	else if (area == "multichannel"sv)
		sacd_area = "multichannel";
	else
		throw FmtRuntimeError("Invalid 'area' setting: {:?}", area);

	FfmpegInit();

	sacd_input_format = av_find_input_format("sacd");
	if (sacd_input_format == nullptr) {
		LogDebug(sacd_domain,
			 "FFmpeg was built without the 'sacd' demuxer");
		return false;
	}

	return true;
}

struct SacdContainerPath {
	AllocatedPath path;
	unsigned track;
};

[[gnu::pure]]
static unsigned
ParseSubtrackName(const char *base) noexcept
{
	base = StringAfterPrefix(base, SUBTRACK_PREFIX);
	if (base == nullptr)
		return 0;

	if (!IsDigitASCII(*base))
		return 0;
	char *endptr;
	const auto track = std::strtoul(base, &endptr, 10);
	if (endptr == base || !StringIsEqualIgnoreCase(endptr, ".iso") ||
	    track == 0 || track > 255)
		return 0;

	return static_cast<unsigned>(track);
}

/**
 * Strip a virtual "/track_NNN.iso" sub-track component from @p path_fs
 * (only when @p path_fs does not exist as a real filesystem entry) and
 * return the container path along with the 1-based track number (or 0
 * if @p path_fs itself exists as a real file).  Returns a null path if
 * @p path_fs does not exist and does not match the virtual sub-track
 * naming pattern.
 */
static SacdContainerPath
ParseContainerPath(Path path_fs)
{
	if (FileExists(path_fs))
		return { AllocatedPath(path_fs), 0 };

	const Path base = path_fs.GetBase();
	if (!base.IsNull()) {
		const unsigned track =
			ParseSubtrackName(NarrowPath(base));
		if (track >= 1)
			return { path_fs.GetDirectoryName(), track };
	}

	return { nullptr, 0 };
}

/**
 * Check for the Scarlet Book Master TOC signature ("SACDMTOC") at LSN
 * 510 (standard 2048-byte sectors or raw 2064-byte sectors) so
 * non-SACD .iso files (e.g. ISO9660, DVD-Audio, Blu-ray) bail out
 * quietly without invoking avformat_open_input().
 */
static bool
IsSacdIso(Path path_fs) noexcept
try {
	static constexpr off_t MASTER_TOC_LSN = 510;
	static constexpr off_t SECTOR_SIZE = 2048;
	static constexpr off_t RAW_SECTOR_SIZE = 2064;
	static constexpr off_t RAW_SECTOR_HEADER = 12;
	static constexpr off_t OFFSETS[] = {
		MASTER_TOC_LSN * SECTOR_SIZE,
		MASTER_TOC_LSN * RAW_SECTOR_SIZE + RAW_SECTOR_HEADER,
	};
	static constexpr std::string_view MAGIC = "SACDMTOC"sv;

	FileReader file(path_fs);
	const auto size = file.GetSize();

	for (const off_t offset : OFFSETS) {
		if (size < static_cast<uint_least64_t>(offset) + MAGIC.size())
			continue;

		char buf[MAGIC.size()];
		file.Seek(offset);
		file.ReadFull(std::as_writable_bytes(std::span{buf}));
		if (std::string_view{buf, sizeof(buf)} == MAGIC)
			return true;
	}

	return false;
} catch (...) {
	return false;
}

static int
TryOpenSacd(Ffmpeg::FormatContext &fc, const char *url,
	    const char *area, DecoderClient *client)
{
	if (client != nullptr) {
		fc = Ffmpeg::FormatContext(nullptr);
		FfmpegSetInterruptCallback(*fc, *client);
	}

	AVDictionary *options = nullptr;
	AtScopeExit(&options) { av_dict_free(&options); };

	if (area != nullptr)
		av_dict_set(&options, "area", area, 0);

	return fc.TryOpenInput(url, sacd_input_format, &options);
}

static Ffmpeg::FormatContext
SacdOpenInput(Path path_fs, DecoderClient *client)
{
	assert(sacd_input_format != nullptr);

	if (!IsSacdIso(path_fs))
		return {};

	/* Force FFmpeg's "file" protocol so paths containing ':' cannot
	   be misinterpreted as protocol schemes. */
	std::string url{"file:"};
#ifdef _WIN32
	/* Windows: Path::c_str() is const wchar_t * (UTF-16) and
	   FFmpeg's Windows file: wrapper expects UTF-8 */
	url.append(path_fs.ToUTF8());
#else
	/* POSIX: passes the string straight to open() without any
	   encoding conversion — so path_fs.c_str() works for both
	   UTF-8 and any legacy non-UTF-8 filesystem encoding. */
	url.append(path_fs.c_str());
#endif

	Ffmpeg::FormatContext fc;
	int err = TryOpenSacd(fc, url.c_str(), sacd_area, client);
	if (err == AVERROR_STREAM_NOT_FOUND)
		/* Single-area disc that lacks the preferred area: fall
		   back to whichever area the disc contains. */
		err = TryOpenSacd(fc, url.c_str(), nullptr, client);

	if (err < 0) {
		if (client != nullptr && client->IsStopRequested())
			return {};

		throw MakeFfmpegError(err, "avformat_open_input() failed");
	}

	return fc;
}

[[gnu::pure]]
static AudioFormat
GetSacdAudioFormat(const AVFormatContext &fc) noexcept
{
	if (fc.nb_streams == 0)
		return AudioFormat::Undefined();

	const auto &codec_params = *fc.streams[0]->codecpar;
	if (codec_params.codec_type != AVMEDIA_TYPE_AUDIO)
		return AudioFormat::Undefined();

	const SampleFormat sample_format =
		Ffmpeg::FromFfmpegSampleFormat(AVSampleFormat(codec_params.format));
	if (sample_format == SampleFormat::UNDEFINED)
		return AudioFormat::Undefined();

	const unsigned channels = codec_params.ch_layout.nb_channels;

	try {
		return CheckAudioFormat(codec_params.sample_rate,
					sample_format, channels);
	} catch (...) {
		return AudioFormat::Undefined();
	}
}

[[gnu::pure]]
static const char *
GetDictValue(AVDictionary *dict, const char *key) noexcept
{
	const auto *entry = av_dict_get(dict, key, nullptr, 0);
	return entry != nullptr ? entry->value : nullptr;
}

static void
EmitTagIfPresent(TagHandler &handler, TagType type, const char *value) noexcept
{
	if (value != nullptr && *value != '\0')
		handler.OnTag(type, value);
}

/**
 * Emit merged track and disc tags for a single SACD chapter.
 *
 * FFmpeg's sacd demuxer stores disc-level title/artist in
 * AVFormatContext::metadata ("title", "artist", "album", "album_artist",
 * "publisher", "disc", "date", "genre", ...) and track-level metadata
 * in AVChapter::metadata ("title", "artist", "composer", "comment",
 * "genre", "isrc", ...).  Avoid passing AVFormatContext::metadata
 * directly to FfmpegScanDictionary() so disc "title" does not duplicate
 * track TAG_TITLE.
 */
static void
ScanSacdChapterTags(const AVFormatContext &fc, const AVChapter &chapter,
		    TagHandler &handler) noexcept
{
	FfmpegScanDictionary(chapter.metadata, handler);

	if (handler.WantTag()) {
		if (GetDictValue(chapter.metadata, "track") == nullptr &&
		    chapter.id > 0)
			handler.OnTag(TAG_TRACK,
				      fmt::format_int{chapter.id}.c_str());

		if (fc.metadata != nullptr) {
			const char *album = GetDictValue(fc.metadata, "album");
			if (album == nullptr)
				album = GetDictValue(fc.metadata, "title");
			EmitTagIfPresent(handler, TAG_ALBUM, album);

			const char *album_artist =
				GetDictValue(fc.metadata, "album_artist");
			const char *disc_artist =
				GetDictValue(fc.metadata, "artist");
			EmitTagIfPresent(handler, TAG_ALBUM_ARTIST,
					 album_artist != nullptr
					 ? album_artist
					 : disc_artist);

			if (GetDictValue(chapter.metadata, "artist") == nullptr)
				EmitTagIfPresent(handler, TAG_ARTIST,
						 disc_artist != nullptr
						 ? disc_artist
						 : album_artist);

			if (GetDictValue(chapter.metadata, "genre") == nullptr)
				EmitTagIfPresent(handler, TAG_GENRE,
						 GetDictValue(fc.metadata, "genre"));

			EmitTagIfPresent(handler, TAG_DISC,
					 GetDictValue(fc.metadata, "disc"));
			EmitTagIfPresent(handler, TAG_DATE,
					 GetDictValue(fc.metadata, "date"));
			EmitTagIfPresent(handler, TAG_LABEL,
					 GetDictValue(fc.metadata, "publisher"));
		}
	}

	if (handler.WantPair() && fc.metadata != nullptr) {
		AVDictionaryEntry *i = nullptr;
		while ((i = av_dict_get(fc.metadata, "", i,
					AV_DICT_IGNORE_SUFFIX)) != nullptr) {
			if (GetDictValue(chapter.metadata, i->key) == nullptr)
				handler.OnPair(i->key, i->value);
		}
	}
}

static void
ScanSacdChapter(const AVFormatContext &fc, const AVChapter &chapter,
		const AudioFormat &audio_format, TagHandler &handler) noexcept
{
	if (chapter.start >= 0 && chapter.end > chapter.start) {
		const SongTime start =
			FromFfmpegTime(chapter.start, chapter.time_base);
		const SongTime end =
			FromFfmpegTime(chapter.end, chapter.time_base);
		if (end > start)
			handler.OnDuration(end - start);
	}

	if (audio_format.IsDefined())
		handler.OnAudioFormat(audio_format);

	ScanSacdChapterTags(fc, chapter, handler);
}

static std::forward_list<DetachedSong>
sacd_container_scan(Path path_fs)
{
	std::forward_list<DetachedSong> list;

	auto fc = SacdOpenInput(path_fs, nullptr);
	if (!fc || fc->nb_streams == 0 || fc->nb_chapters == 0)
		return list;

	const AudioFormat audio_format = GetSacdAudioFormat(*fc);

	TagBuilder tag_builder;
	auto tail = list.before_begin();

	for (unsigned i = 0; i < fc->nb_chapters; ++i) {
		const AVChapter &chapter = *fc->chapters[i];
		if (chapter.id <= 0 || chapter.id > 255 ||
		    chapter.start < 0 || chapter.end <= chapter.start)
			continue;

		const SongTime start =
			FromFfmpegTime(chapter.start, chapter.time_base);
		const SongTime end =
			FromFfmpegTime(chapter.end, chapter.time_base);
		if (end <= start) continue;

		AddTagHandler h(tag_builder);
		ScanSacdChapter(*fc, chapter, audio_format, h);

		auto track_name = fmt::format("{}{:03}.iso",
					      SUBTRACK_PREFIX, chapter.id);
		tail = list.emplace_after(tail, std::move(track_name),
					  tag_builder.Commit());

		tail->SetStartTime(start);
		tail->SetEndTime(end);
		if (audio_format.IsDefined())
			tail->SetAudioFormat(audio_format);
	}

	return list;
}

static bool
sacd_scan_file(Path path_fs, TagHandler &handler)
{
	const auto container = ParseContainerPath(path_fs);
	if (container.path.IsNull())
		return false;

	auto fc = SacdOpenInput(container.path, nullptr);
	if (!fc || fc->nb_streams == 0)
		return false;

	const AudioFormat audio_format = GetSacdAudioFormat(*fc);

	if (container.track > 0) {
		for (unsigned i = 0; i < fc->nb_chapters; ++i) {
			const AVChapter &chapter = *fc->chapters[i];
			if (chapter.id == static_cast<int64_t>(container.track)) {
				ScanSacdChapter(*fc, chapter, audio_format,
						handler);
				return true;
			}
		}

		return false;
	}

	const AVStream &stream = *fc->streams[0];
	if (stream.duration != int64_t(AV_NOPTS_VALUE) && stream.duration > 0)
		handler.OnDuration(FromFfmpegTime(stream.duration,
						  stream.time_base));
	else if (fc->duration != int64_t(AV_NOPTS_VALUE) && fc->duration > 0)
		handler.OnDuration(FromFfmpegTime(fc->duration,
						  AV_TIME_BASE_Q));

	if (audio_format.IsDefined())
		handler.OnAudioFormat(audio_format);

	FfmpegScanDictionary(fc->metadata, handler);
	if (handler.WantTag() && fc->metadata != nullptr)
		EmitTagIfPresent(handler, TAG_LABEL,
				 GetDictValue(fc->metadata, "publisher"));

	return true;
}

static void
sacd_file_decode(DecoderClient &client, Path path_fs)
{
	const auto container = ParseContainerPath(path_fs);
	if (container.path.IsNull())
		return;

	auto fc = SacdOpenInput(container.path, &client);
	if (!fc)
		return;

	FfmpegDecode(client, nullptr, *fc);
}

static constexpr const char *sacd_suffixes[] = {
	"iso",
	nullptr
};

constexpr DecoderPlugin sacd_decoder_plugin{
	.name = "sacd",
	.init = sacd_init,
	.file_decode = sacd_file_decode,
	.scan_file = sacd_scan_file,
	.container_scan = sacd_container_scan,
	.suffixes = sacd_suffixes,
};
