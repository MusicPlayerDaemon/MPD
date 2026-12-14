// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

/**
  * iso archive handling (requires cdio, and iso9660)
  */

#include "Iso9660ArchivePlugin.hxx"
#include "../ArchivePlugin.hxx"
#include "../ArchiveFile.hxx"
#include "../ArchiveVisitor.hxx"
#include "input/InputStream.hxx"
#include "fs/Path.hxx"
#include "protocol/Verify.hxx"
#include "lib/fmt/PathFormatter.hxx"
#include "lib/fmt/RuntimeError.hxx"
#include "thread/ScopeUnlock.hxx"
#include "util/StringCompare.hxx"

#include <cdio/iso9660.h>

#include <array>
#include <set>
#include <span>
#include <utility>

#include <stdlib.h>
#include <string.h>

struct Iso9660 {
	iso9660_t *const iso;

	explicit Iso9660(Path path)
		:iso(iso9660_open_ext(path.c_str(), ISO_EXTENSION_ALL)) {
		if (iso == nullptr)
			throw FmtRuntimeError("Failed to open ISO9660 file {:?}",
					      path);
	}

	~Iso9660() noexcept {
		iso9660_close(iso);
	}

	Iso9660(const Iso9660 &) = delete;
	Iso9660 &operator=(const Iso9660 &) = delete;

	long SeekRead(void *ptr, lsn_t start, long int i_size) const {
		return iso9660_iso_seek_read(iso, ptr, start, i_size);
	}
};

class Iso9660ArchiveFile final : public ArchiveFile {
	std::shared_ptr<Iso9660> iso;

public:
	Iso9660ArchiveFile(Path path, std::shared_ptr<Iso9660> &&_iso)
		:ArchiveFile(path), iso(std::move(_iso)) {}

	/**
	 * @param capacity the path buffer size
	 * @param depth the nesting depth of #path
	 * @param visited the start sectors of all directories which
	 * have been visited already; this protects against directory
	 * loops in malformed images
	 */
	void Visit(char *path, size_t length, size_t capacity,
		   unsigned depth, std::set<lsn_t> &visited,
		   ArchiveVisitor &visitor);

	void Visit(ArchiveVisitor &visitor) override;

	InputStreamPtr OpenStream(const char *path,
				  Mutex &mutex) override;
};

/* archive open && listing routine */

/**
 * The maximum nesting depth of directories in an image.
 */
static constexpr unsigned MAX_ISO9660_DEPTH = 64;

inline void
Iso9660ArchiveFile::Visit(char *path, size_t length, size_t capacity,
			  unsigned depth, std::set<lsn_t> &visited,
			  ArchiveVisitor &visitor)
{
	auto *entlist = iso9660_ifs_readdir(iso->iso, path);
	if (!entlist) {
		return;
	}
	/* Iterate over the list of nodes that iso9660_ifs_readdir gives  */
	CdioListNode_t *entnode;
	_CDIO_LIST_FOREACH (entnode, entlist) {
		auto *statbuf = (iso9660_stat_t *)
			_cdio_list_node_data(entnode);
		const char *filename = statbuf->filename;

		if (StringIsEqual(filename, ".")) {
			/* remember the start sector of this
			   directory, so other entries pointing to it
			   are not visited again */
			visited.emplace(statbuf->lsn);
			continue;
		}

		if (PathTraitsUTF8::IsSpecialFilename(filename))
			/* skip empty names (libcdio bug?) */
			/* skip special names like "." and ".." */
			continue;

		/* without Joliet and Rock Ridge, these are raw
		   ISO9660 names like "TRACK_01.FLA;1"; translate them
		   to "track_01.fla" (the length is limited to 255 by
		   the directory record) */
		char translated[256];
		if (statbuf->rr.b3_rock != yep &&
		    iso9660_ifs_get_joliet_level(iso->iso) == 0) {
			iso9660_name_translate(filename, translated);
			filename = translated;
		}

		if (!VerifyRelativePathUTF8(filename))
			continue;

		size_t filename_length = strlen(filename);
		if (length + filename_length + 1 >= capacity)
			/* file name is too long */
			continue;

		memcpy(path + length, filename, filename_length + 1);
		size_t new_length = length + filename_length;

		if (iso9660_stat_s::_STAT_DIR == statbuf->type ) {
			if (depth >= MAX_ISO9660_DEPTH ||
			    !visited.emplace(statbuf->lsn).second)
				/* too deep, or this directory has been
				   visited already (directory loop in a
				   malformed image) */
				continue;

			memcpy(path + new_length, "/", 2);
			Visit(path, new_length + 1, capacity,
			      depth + 1, visited, visitor);
		} else {
			//remove leading /
			visitor.VisitArchiveEntry(path + 1);
		}
	}

#if LIBCDIO_VERSION_NUM >= 20000
	iso9660_filelist_free(entlist);
#else
	_cdio_list_free (entlist, true);
#endif
}

static std::unique_ptr<ArchiveFile>
iso9660_archive_open(Path pathname)
{
	return std::make_unique<Iso9660ArchiveFile>(pathname,
						    std::make_shared<Iso9660>(pathname));
}

void
Iso9660ArchiveFile::Visit(ArchiveVisitor &visitor)
{
	char path[4096] = "/";
	std::set<lsn_t> visited;
	Visit(path, 1, sizeof(path), 0, visited, visitor);
}

/* single archive handling */

class Iso9660InputStream final : public InputStream {
	std::shared_ptr<Iso9660> iso;

	const lsn_t lsn;

	/**
	 * libiso9660 can only read whole sectors at a time, and this
	 * buffer is used to store one whole sector and allow Read()
	 * to handle partial sector reads.
	 */
	class BlockBuffer {
		size_t position = 0, fill = 0;

		std::array<std::byte, ISO_BLOCKSIZE> data;

	public:
		[[nodiscard]] std::span<const std::byte> Read() const noexcept {
			assert(fill <= data.size());
			assert(position <= fill);

			return std::span{data}.first(fill).subspan(position);
		}

		void Consume(size_t nbytes) noexcept {
			assert(nbytes <= Read().size());

			position += nbytes;
		}

		std::span<std::byte> Write() noexcept {
			assert(Read().empty());

			return data;
		}

		void Append(size_t nbytes) noexcept {
			assert(Read().empty());
			assert(nbytes <= data.size());

			fill = nbytes;
			position = 0;
		}

		void Clear() noexcept {
			position = fill = 0;
		}
	};

	BlockBuffer buffer;

	/**
	 * Skip this number of bytes of the first sector after filling
	 * the buffer next time.  This is used for seeking into the
	 * middle of a sector.
	 */
	size_t skip = 0;

public:
	Iso9660InputStream(std::shared_ptr<Iso9660> _iso,
			   std::string &&_uri,
			   Mutex &_mutex,
			   lsn_t _lsn, offset_type _size)
		:InputStream(std::move(_uri), _mutex),
		 iso(std::move(_iso)),
		 lsn(_lsn)
	{
		size = _size;
		seekable = true;
		SetReady();
	}

	/* virtual methods from InputStream */
	[[nodiscard]] bool IsEOF() const noexcept override;
	size_t Read(std::unique_lock<Mutex> &lock,
		    std::span<std::byte> dest) override;

	void Seek(std::unique_lock<Mutex> &, offset_type new_offset) override {
		if (new_offset > size)
			throw std::runtime_error("Invalid seek offset");

		offset = new_offset;
		skip = new_offset % ISO_BLOCKSIZE;
		buffer.Clear();
	}
};

InputStreamPtr
Iso9660ArchiveFile::OpenStream(const char *pathname,
			       Mutex &mutex)
{
	auto statbuf = iso9660_ifs_stat_translate(iso->iso, pathname);
	if (statbuf == nullptr)
		throw FmtRuntimeError("not found in the ISO file: {:?}",
				      pathname);

	const lsn_t lsn = statbuf->lsn;
	const offset_type size = statbuf->size;
	free(statbuf);

	return std::make_unique<Iso9660InputStream>(iso, GetEntryUri(pathname), mutex,
						    lsn, size);
}

size_t
Iso9660InputStream::Read(std::unique_lock<Mutex> &lock,
			 std::span<std::byte> dest)
{
	assert(lock.mutex() == &mutex);

	const offset_type remaining = size - offset;
	if (remaining == 0)
		return 0;

	if (std::cmp_greater(dest.size(), remaining))
		dest = dest.first(remaining);

	auto r = buffer.Read();

	if (r.empty()) {
		/* the buffer is empty - read more data from the ISO file */

		assert((offset - skip) % ISO_BLOCKSIZE == 0);

		const ScopeUnlock unlock{lock};

		const lsn_t read_lsn = lsn + offset / ISO_BLOCKSIZE;

		if (dest.size() >= ISO_BLOCKSIZE && skip == 0) {
			/* big read - read right into the caller's buffer */

			auto nbytes = iso->SeekRead(dest.data(), read_lsn,
						    dest.size() / ISO_BLOCKSIZE);
			if (nbytes <= 0)
				throw std::runtime_error("Failed to read ISO9660 file");

			offset += nbytes;
			return nbytes;
		}

		/* fill the buffer */

		auto w = buffer.Write();
		auto nbytes = iso->SeekRead(w.data(), read_lsn,
					    w.size() / ISO_BLOCKSIZE);
		if (nbytes <= 0)
			throw std::runtime_error("Failed to read ISO9660 file");

		buffer.Append(nbytes);

		r = buffer.Read();

		if (skip > 0) {
			if (skip >= r.size())
				throw std::runtime_error("Premature end of ISO9660 track");

			buffer.Consume(skip);
			skip = 0;

			r = buffer.Read();
		}
	}

	assert(!r.empty());
	assert(skip == 0);

	size_t nbytes = std::min(dest.size(), r.size());
	memcpy(dest.data(), r.data(), nbytes);
	buffer.Consume(nbytes);
	offset += nbytes;
	return nbytes;
}

bool
Iso9660InputStream::IsEOF() const noexcept
{
	return offset == size;
}

/* exported structures */

static constexpr const char * iso9660_archive_extensions[] = {
	"iso",
	nullptr
};

const ArchivePlugin iso9660_archive_plugin = {
	"iso",
	nullptr,
	nullptr,
	iso9660_archive_open,
	iso9660_archive_extensions,
};
