// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

/* \file
 *
 * This plugin decodes DSDIFF data (SACD) embedded in DFF files.
 * The DFF code was modeled after the specification found here:
 * http://www.sonicstudio.com/pdf/dsd/DSDIFF_1.5_Spec.pdf
 *
 * All functions common to both DSD decoders have been moved to dsdlib
 */

#include "config.h"
#include "DsdiffDecoderPlugin.hxx"
#include "../DecoderAPI.hxx"
#include "input/InputStream.hxx"
#include "pcm/CheckAudioFormat.hxx"
#include "util/BitReverse.hxx"
#include "util/ByteSizes.hxx"
#include "util/IntOverflow.hxx"
#include "util/PackedBigEndian.hxx"
#include "util/SpanCast.hxx"
#include "tag/Handler.hxx"
#include "DsdLib.hxx"

using std::string_view_literals::operator""sv;

struct DsdiffHeader {
	DsdId id;
	PackedBE64 size;
	DsdId format;
};

struct DsdiffChunkHeader {
	DsdId id;
	PackedBE64 size;

	/**
	 * Read the "size" attribute from the specified header, converting it
	 * to the host byte order if needed.
	 */
	[[nodiscard]] constexpr
	uint64_t GetSize() const {
		return size;
	}

	/**
	 * Applies padding to GetSize(), according to the DSDIFF
	 * specification
	 * (http://www.sonicstudio.com/pdf/dsd/DSDIFF_1.5_Spec.pdf)
	 * section 2.3.
	 */
	[[nodiscard]] constexpr
	uint64_t GetPaddedSize() const noexcept {
		return (GetSize() + 1) & ~uint64_t(1);
	}
};

/** struct for DSDIFF native Artist and Title tags */
struct dsdiff_native_tag {
	uint32_t size;
};

struct DsdiffMetaData {
	/* zero-initialized to have invalid values if the file does
	   not specify it */
	unsigned sample_rate = 0, channels = 0;

	bool bitreverse;
	offset_type chunk_size;

	AudioFormat ToAudioFormat() const {
		return CheckAudioFormat(sample_rate / 8, SampleFormat::DSD, channels);
	}

};

static bool lsbitfirst;

static bool
dsdiff_init(const ConfigBlock &block)
{
	lsbitfirst = block.GetBlockValue("lsbitfirst", false);
	return true;
}

static bool
dsdiff_read_id(DecoderClient *client, InputStream &is,
	       DsdId &id)
{
	return decoder_read_full(client, is, ReferenceAsWritableBytes(id));
}

static bool
dsdiff_read_chunk_header(DecoderClient *client, InputStream &is,
			 DsdiffChunkHeader &header)
{
	return decoder_read_full(client, is, ReferenceAsWritableBytes(header));
}

/**
 * Read a payload that must be exactly the size of the specified span.
 */
static bool
dsdiff_read_payload(DecoderClient *client, InputStream &is,
		    const DsdiffChunkHeader &header,
		    std::span<std::byte> dest)
{
	uint64_t size = header.GetSize();
	if (size != (uint64_t)dest.size())
		return false;

	return decoder_read_full(client, is, dest);
}

/**
 * Read a payload that must be at least the size of the specified
 * span.
 */
static bool
dsdiff_read_partial_payload(DecoderClient *client, InputStream &is,
			    const DsdiffChunkHeader &header,
			    std::span<std::byte> dest) noexcept
{
	return header.GetSize() >= dest.size() &&
		decoder_read_full(client, is, dest) &&
		decoder_skip(client, is, header.GetPaddedSize() - dest.size());
}

/**
 * Read and parse a "SND" chunk inside "PROP".
 */
static bool
dsdiff_read_prop_snd(DecoderClient *client, InputStream &is,
		     DsdiffMetaData &metadata,
		     const offset_type prop_size,
		     const offset_type end_offset)
{
	DsdiffChunkHeader header;
	while (is.GetOffset() + sizeof(header) <= end_offset) {
		if (!dsdiff_read_chunk_header(client, is, header))
			return false;

		/* by disallowing sub-chunks larger than the parent
		   "PROP" chunk, follow-up integer overflows are
		   avoided */
		if (header.GetSize() > prop_size)
			return false;

		offset_type chunk_end_offset;
		if (AddOverflow(is.GetOffset(), header.GetPaddedSize(),
				chunk_end_offset) ||
		    chunk_end_offset > end_offset)
			return false;

		if (header.id.Equals("FS  "sv)) {
			uint32_t sample_rate;
			if (!dsdiff_read_payload(client, is, header,
						 ReferenceAsWritableBytes(sample_rate)))
				return false;

			metadata.sample_rate = FromBE32(sample_rate);
		} else if (header.id.Equals("CHNL"sv)) {
			uint16_t channels;
			if (!dsdiff_read_partial_payload(client, is, header,
							 ReferenceAsWritableBytes(channels)))
				return false;

			metadata.channels = FromBE16(channels);
		} else if (header.id.Equals("CMPR"sv)) {
			DsdId type;
			if (!dsdiff_read_partial_payload(client, is, header,
							 ReferenceAsWritableBytes(type)))
				return false;

			if (!type.Equals("DSD "sv))
				/* only uncompressed DSD audio data
				   is implemented */
				return false;
		} else {
			/* ignore unknown chunk */

			if (!decoder_seek(client, is, chunk_end_offset))
				return false;
		}
	}

	return is.GetOffset() == end_offset;
}

/**
 * Read and parse a "PROP" chunk.
 */
static bool
dsdiff_read_prop(DecoderClient *client, InputStream &is,
		 DsdiffMetaData &metadata,
		 const offset_type prop_size,
		 const offset_type end_offset)
{
	DsdId prop_id;
	if (prop_size < sizeof(prop_id) ||
	    !dsdiff_read_id(client, is, prop_id))
		return false;

	if (prop_id.Equals("SND "sv))
		return dsdiff_read_prop_snd(client, is, metadata, prop_size, end_offset);
	else
		/* ignore unknown PROP chunk */
		return decoder_seek(client, is, end_offset);
}

static void
dsdiff_handle_native_tag(DecoderClient *client, InputStream &is,
			 TagHandler &handler,
			 offset_type tagoffset,
			 TagType type)
{
	if (!decoder_seek(client, is, tagoffset))
		return;

	struct dsdiff_native_tag metatag;

	if (!decoder_read_full(client, is, ReferenceAsWritableBytes(metatag)))
		return;

	uint32_t length = FromBE32(metatag.size);

	/* Check and limit size of the tag to prevent a stack overflow */
	constexpr size_t MAX_LENGTH = 1024;
	if (length == 0 || length > MAX_LENGTH)
		return;

	char string[MAX_LENGTH];
	char *label;
	label = string;

	if (!decoder_read_full(client, is,
			       {reinterpret_cast<std::byte *>(label), (size_t)length}))
		return;

	handler.OnTag(type, {label, length});
}

/**
 * Read and parse additional metadata chunks for tagging purposes. By default
 * dsdiff files only support equivalents for artist and title but some of the
 * extract tools add an id3 tag to provide more tags. If such id3 is found
 * this will be used for tagging otherwise the native tags (if any) will be
 * used
 */

static bool
dsdiff_read_metadata_extra(DecoderClient *client, InputStream &is,
			   DsdiffMetaData &metadata,
			   DsdiffChunkHeader &chunk_header,
			   TagHandler &handler)
{

	/* skip from DSD data to next chunk header */
	if (!decoder_skip(client, is, metadata.chunk_size))
		return false;
	if (!dsdiff_read_chunk_header(client, is, chunk_header))
		return false;

	/** offset for artist tag */
	offset_type artist_offset = 0;
	/** offset for title tag */
	offset_type title_offset = 0;

#ifdef ENABLE_ID3TAG
	offset_type id3_offset = 0;
#endif

	/* Now process all the remaining chunk headers in the stream
	   and record their position and size */

	do {
		offset_type chunk_size = chunk_header.GetSize();

		/* DIIN chunk, is directly followed by other chunks  */
		if (chunk_header.id.Equals("DIIN"sv))
			chunk_size = 0;

		/* DIAR chunk - DSDIFF native tag for Artist */
		if (chunk_header.id.Equals("DIAR"sv)) {
			chunk_size = chunk_header.GetSize();
			artist_offset = is.GetOffset();
		}

		/* DITI chunk - DSDIFF native tag for Title */
		if (chunk_header.id.Equals("DITI"sv)) {
			chunk_size = chunk_header.GetSize();
			title_offset = is.GetOffset();
		}
#ifdef ENABLE_ID3TAG
		/* 'ID3 ' chunk, offspec. Used by sacdextract */
		if (chunk_header.id.Equals("ID3 "sv)) {
			chunk_size = chunk_header.GetSize();
			id3_offset = is.GetOffset();
		}
#endif

		if (!decoder_skip(client, is, chunk_size))
			break;
	} while (dsdiff_read_chunk_header(client, is, chunk_header));

	/* done processing chunk headers, process tags if any */

#ifdef ENABLE_ID3TAG
	if (id3_offset != 0) {
		/* a ID3 tag has preference over the other tags, do not process
		   other tags if we have one */
		if (dsdlib_tag_id3(client, is, handler, id3_offset))
			return true;
	}
#endif

	if (artist_offset != 0)
		dsdiff_handle_native_tag(client, is, handler,
					 artist_offset, TAG_ARTIST);

	if (title_offset != 0)
		dsdiff_handle_native_tag(client, is, handler,
					 title_offset, TAG_TITLE);
	return true;
}

/**
 * Read and parse all metadata chunks at the beginning.  Stop when the
 * first "DSD" chunk is seen, and return its header in the
 * "chunk_header" parameter.
 */
static bool
dsdiff_read_metadata(DecoderClient *client, InputStream &is,
		     DsdiffMetaData &metadata,
		     DsdiffChunkHeader &chunk_header)
{
	DsdiffHeader header;
	if (!decoder_read_full(client, is, ReferenceAsWritableBytes(header)) ||
	    !header.id.Equals("FRM8"sv) ||
	    !header.format.Equals("DSD "sv))
		return false;

	while (true) {
		if (!dsdiff_read_chunk_header(client, is,
					      chunk_header))
			return false;

		const offset_type chunk_size = chunk_header.GetSize();
		offset_type chunk_end_offset;
		if (AddOverflow(is.GetOffset(), chunk_size, chunk_end_offset))
			return false;

		if (chunk_header.id.Equals("PROP"sv)) {
			if (!dsdiff_read_prop(client, is, metadata,
					      chunk_size, chunk_end_offset))
					return false;
		} else if (chunk_header.id.Equals("DSD "sv)) {
			metadata.chunk_size = chunk_size;
			return true;
		} else {
			/* ignore unknown chunk */
			if (!decoder_seek(client, is, chunk_end_offset))
				return false;
		}
	}
}

static void
bit_reverse_buffer(std::byte *p, std::byte *end)
{
	for (; p < end; ++p)
		*p = BitReverse(*p);
}

static offset_type
FrameToOffset(uint64_t frame, unsigned channels)
{
	return frame * channels;
}

/**
 * Decode one "DSD" chunk.
 */
static bool
dsdiff_decode_chunk(DecoderClient &client, InputStream &is,
		    unsigned channels, unsigned sample_rate,
		    const offset_type total_bytes)
{
	const unsigned kbit_rate = channels * sample_rate / 1000;
	const offset_type start_offset = is.GetOffset();

	std::byte buffer[8_KiB];

	const size_t sample_size = sizeof(buffer[0]);
	const size_t frame_size = channels * sample_size;
	const unsigned buffer_frames = sizeof(buffer) / frame_size;
	const size_t buffer_size = buffer_frames * frame_size;

	auto cmd = client.GetCommand();
	for (offset_type remaining_bytes = total_bytes;
	     remaining_bytes >= frame_size && cmd != DecoderCommand::STOP;) {
		if (cmd == DecoderCommand::SEEK) {
			uint64_t frame = client.GetSeekFrame();
			offset_type offset = FrameToOffset(frame, channels);
			if (offset >= total_bytes) {
				client.CommandFinished();
				break;
			}

			try {
				if (decoder_seek(&client, is,
						 start_offset + offset)) {
					client.CommandFinished();
					remaining_bytes = total_bytes - offset;
				} else
					client.SeekError();
			} catch (...) {
				client.SeekError(std::current_exception());
			}
		}

		/* see how much aligned data from the remaining chunk
		   fits into the local buffer */
		size_t now_size = buffer_size;
		if (std::cmp_less(remaining_bytes, now_size)) {
			unsigned now_frames = remaining_bytes / frame_size;
			now_size = now_frames * frame_size;
		}

		if (!decoder_read_full(&client, is,
				       std::span{buffer}.first(now_size)))
			return false;

		const size_t nbytes = now_size;
		remaining_bytes -= nbytes;

		if (lsbitfirst)
			bit_reverse_buffer(buffer, buffer + nbytes);

		cmd = client.SubmitAudio(is, std::span{buffer, nbytes},
					 kbit_rate);
	}

	return true;
}

static void
dsdiff_stream_decode(DecoderClient &client, InputStream &is)
{
	DsdiffMetaData metadata;

	DsdiffChunkHeader chunk_header;
	/* check if it is is a proper DFF file */
	if (!dsdiff_read_metadata(&client, is, metadata, chunk_header))
		return;

	const auto audio_format = metadata.ToAudioFormat();

	/* calculate song time from DSD chunk size and sample frequency */
	offset_type chunk_size = metadata.chunk_size;

	uint64_t n_frames = chunk_size / audio_format.channels;
	auto songtime = SongTime::FromScale<uint64_t>(n_frames,
						      audio_format.sample_rate);

	/* success: file was recognized */
	client.Ready(audio_format, is.IsSeekable(), songtime);

	/* every iteration of the following loop decodes one "DSD"
	   chunk from a DFF file */

	dsdiff_decode_chunk(client, is,
			    metadata.channels,
			    metadata.sample_rate,
			    chunk_size);
}

static bool
dsdiff_scan_stream(InputStream &is, TagHandler &handler)
{
	DsdiffMetaData metadata;
	DsdiffChunkHeader chunk_header;

	/* First check for DFF metadata */
	if (!dsdiff_read_metadata(nullptr, is, metadata, chunk_header))
		return false;

	const auto audio_format = metadata.ToAudioFormat();
	handler.OnAudioFormat(audio_format);

	/* calculate song time and add as tag */
	uint64_t n_frames = metadata.chunk_size / metadata.channels;
	auto songtime = SongTime::FromScale<uint64_t>(n_frames,
						      audio_format.sample_rate);
	handler.OnDuration(songtime);

	/* Read additional metadata and created tags if available */
	dsdiff_read_metadata_extra(nullptr, is, metadata, chunk_header,
				   handler);

	return true;
}

static constexpr const char *dsdiff_suffixes[] = {
	"dff",
	nullptr
};

static constexpr const char *dsdiff_mime_types[] = {
	"application/x-dff",
	"audio/x-dff",
	"audio/x-dsd",
	nullptr
};

constexpr DecoderPlugin dsdiff_decoder_plugin{
	.name = "dsdiff",
	.init = dsdiff_init,
	.stream_decode = dsdiff_stream_decode,
	.scan_stream = dsdiff_scan_stream,
	.suffixes = dsdiff_suffixes,
	.mime_types = dsdiff_mime_types,
};
