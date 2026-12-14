// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

/**
  * single bz2 archive handling (requires libbz2)
  */

#include "Bzip2ArchivePlugin.hxx"
#include "../ArchivePlugin.hxx"
#include "../ArchiveFile.hxx"
#include "../ArchiveVisitor.hxx"
#include "input/InputStream.hxx"
#include "input/LocalOpen.hxx"
#include "fs/NarrowPath.hxx"
#include "fs/Path.hxx"
#include "thread/ScopeUnlock.hxx"

#include <bzlib.h>

#include <stdexcept>
#include <utility>

class Bzip2ArchiveFile final : public ArchiveFile {
	std::string name;
	std::shared_ptr<InputStream> istream;

public:
	Bzip2ArchiveFile(Path path, InputStreamPtr &&_is)
		:ArchiveFile(path),
		 name(NarrowPath(path.GetBase())),
		 istream(std::move(_is)) {
		// remove .bz2 suffix
		const size_t len = name.length();
		if (len > 4)
			name.erase(len - 4);
	}

	void Visit(ArchiveVisitor &visitor) override {
		visitor.VisitArchiveEntry(name.c_str());
	}

	InputStreamPtr OpenStream(const char *path,
				  Mutex &mutex) override;
};

class Bzip2InputStream final : public InputStream {
	std::shared_ptr<InputStream> input;

	bz_stream bzstream{};

	bool eof = false;

	/**
	 * Has at least one stream been decompressed completely?  A
	 * file may consist of several concatenated streams (e.g. from
	 * pbzip2).
	 */
	bool concatenated = false;

	std::byte buffer[5000];

public:
	Bzip2InputStream(std::shared_ptr<InputStream> _input,
			 std::string &&uri,
			 Mutex &mutex);
	~Bzip2InputStream() noexcept override;

	Bzip2InputStream(const Bzip2InputStream &) = delete;
	Bzip2InputStream &operator=(const Bzip2InputStream &) = delete;

	/* virtual methods from InputStream */
	[[nodiscard]] bool IsEOF() const noexcept override;
	size_t Read(std::unique_lock<Mutex> &lock,
		    std::span<std::byte> dest) override;

private:
	void Open();
	bool FillBuffer();

	/**
	 * Prepare for decompressing the next concatenated stream.
	 */
	void Restart();
};

/* archive open && listing routine */

static std::unique_ptr<ArchiveFile>
bz2_open(Path pathname)
{
	static Mutex mutex;
	auto is = OpenLocalInputStream(pathname, mutex);
	return std::make_unique<Bzip2ArchiveFile>(pathname, std::move(is));
}

/* single archive handling */

Bzip2InputStream::Bzip2InputStream(std::shared_ptr<InputStream> _input,
				   std::string &&_uri,
				   Mutex &_mutex)
	:InputStream(std::move(_uri), _mutex),
	 input(std::move(_input))
{
	bzstream.next_in = (char *)buffer;

	int ret = BZ2_bzDecompressInit(&bzstream, 0, 0);
	if (ret != BZ_OK)
		throw std::runtime_error("BZ2_bzDecompressInit() has failed");

	SetReady();
}

Bzip2InputStream::~Bzip2InputStream() noexcept
{
	BZ2_bzDecompressEnd(&bzstream);
}

InputStreamPtr
Bzip2ArchiveFile::OpenStream(const char *path,
			     Mutex &mutex)
{
	return std::make_unique<Bzip2InputStream>(istream, GetEntryUri(path),
						  mutex);
}

inline bool
Bzip2InputStream::FillBuffer()
{
	if (bzstream.avail_in > 0)
		return true;

	size_t count = input->LockRead(buffer);
	if (count == 0)
		return false;

	bzstream.next_in = reinterpret_cast<char *>(buffer);
	bzstream.avail_in = count;
	return true;
}

inline void
Bzip2InputStream::Restart()
{
	BZ2_bzDecompressEnd(&bzstream);

	/* this does not modify next_in/avail_in and
	   next_out/avail_out */
	if (BZ2_bzDecompressInit(&bzstream, 0, 0) != BZ_OK)
		throw std::runtime_error("BZ2_bzDecompressInit() has failed");

	concatenated = true;
}

size_t
Bzip2InputStream::Read(std::unique_lock<Mutex> &lock, std::span<std::byte> dest)
{
	assert(lock.mutex() == &mutex);

	if (eof)
		return 0;

	const ScopeUnlock unlock{lock};

	bzstream.next_out = reinterpret_cast<char *>(dest.data());
	bzstream.avail_out = dest.size();

	do {
		const bool had_input = FillBuffer();

		const int bz_result = BZ2_bzDecompress(&bzstream);

		if (bz_result == BZ_STREAM_END) {
			if (!FillBuffer()) {
				eof = true;
				break;
			}

			/* there is another stream */
			Restart();
			continue;
		}

		if (bz_result == BZ_DATA_ERROR_MAGIC && concatenated) {
			/* trailing garbage after the last stream;
			   ignore it, like bzip2 does */
			eof = true;
			break;
		}

		if (bz_result != BZ_OK)
			throw std::runtime_error("BZ2_bzDecompress() has failed");

		if (!had_input && bzstream.avail_out == dest.size())
			throw std::runtime_error("Unexpected end of bzip2 file");
	} while (bzstream.avail_out == dest.size());

	const size_t nbytes = dest.size() - bzstream.avail_out;
	offset += nbytes;

	return nbytes;
}

bool
Bzip2InputStream::IsEOF() const noexcept
{
	return eof;
}

/* exported structures */

static constexpr const char *bz2_extensions[] = {
	"bz2",
	nullptr
};

const ArchivePlugin bz2_archive_plugin = {
	"bz2",
	nullptr,
	nullptr,
	bz2_open,
	bz2_extensions,
};
