// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "ApeLoader.hxx"
#include "input/InputStream.hxx"
#include "util/ByteSizes.hxx"
#include "util/PackedLittleEndian.hxx"
#include "util/SpanCast.hxx"

#include <cassert>
#include <cstdint>
#include <cstring>
#include <memory>

struct ApeFooter {
	unsigned char id[8];
	uint32_t version;
	uint32_t length;
	uint32_t count;
	unsigned char flags[4];
	unsigned char reserved[8];
};

bool
tag_ape_scan(InputStream &is, const ApeTagCallback& callback)
try {
	std::unique_lock lock{is.mutex};

	if (!is.KnownSize() || !is.CheapSeeking())
		return false;

	/* the end offset of the APE tag */
	offset_type end = is.GetSize();

	/* determine if file has an apeV2 tag */
	ApeFooter footer;
	is.Seek(lock, end - sizeof(footer));
	is.ReadFull(lock, ReferenceAsWritableBytes(footer));

	if (memcmp(footer.id, "APETAGEX", sizeof(footer.id)) != 0) {
		/* an ID3v1 tag (128 bytes) may follow the APE tag */
		static constexpr offset_type ID3V1_SIZE = 128;
		char id3v1_id[3];
		is.Seek(lock, end - ID3V1_SIZE);
		is.ReadFull(lock, ReferenceAsWritableBytes(id3v1_id));
		if (memcmp(id3v1_id, "TAG", sizeof(id3v1_id)) != 0)
			return false;

		end -= ID3V1_SIZE;
		is.Seek(lock, end - sizeof(footer));
		is.ReadFull(lock, ReferenceAsWritableBytes(footer));
		if (memcmp(footer.id, "APETAGEX", sizeof(footer.id)) != 0)
			return false;
	}

	if (FromLE32(footer.version) != 2000)
		return false;

	/* find beginning of ape tag */
	size_t remaining = FromLE32(footer.length);
	if (remaining <= sizeof(footer) + 10 ||
	    /* refuse to load more than one megabyte of tag data */
	    remaining > 1_MiB)
		return false;

	is.Seek(lock, end - remaining);

	/* read tag into buffer */
	remaining -= sizeof(footer);
	assert(remaining > 10);

	auto buffer = std::make_unique_for_overwrite<std::byte[]>(remaining);
	is.ReadFull(lock, {buffer.get(), remaining});

	/* read tags */
	unsigned n = FromLE32(footer.count);
	const char *p = (const char *)buffer.get();
	while (n-- && remaining > 10) {
		size_t size = *(const PackedLE32 *)p;
		p += 4;
		remaining -= 4;
		unsigned long flags = *(const PackedLE32 *)p;
		p += 4;
		remaining -= 4;

		/* get the key */
		const char *key = p;
		const char *key_end = (const char *)std::memchr(p, '\0', remaining);
		if (key_end == nullptr)
			break;

		p = key_end + 1;
		remaining -= p - key;

		/* get the value */
		if (remaining < size)
			break;

		if (!callback(flags, key, {p, size}))
			break;

		p += size;
		remaining -= size;
	}

	return true;
} catch (...) {
	return false;
}
