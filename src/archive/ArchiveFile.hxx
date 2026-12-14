// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#ifndef MPD_ARCHIVE_FILE_HXX
#define MPD_ARCHIVE_FILE_HXX

#include "input/Ptr.hxx"
#include "fs/Path.hxx"
#include "fs/Traits.hxx"
#include "thread/Mutex.hxx"

#include <string>

class ArchiveVisitor;

class ArchiveFile {
	/**
	 * The path of the archive file (UTF-8).
	 */
	const std::string path_utf8;

protected:
	explicit ArchiveFile(Path path) noexcept
		:path_utf8(path.ToUTF8()) {}

	/**
	 * Build the absolute URI of a file inside this archive,
	 * which can be passed to InputStream::Open() to reopen it.
	 */
	[[gnu::pure]]
	std::string GetEntryUri(const char *path) const noexcept {
		return PathTraitsUTF8::Build(path_utf8, path);
	}

public:
	virtual ~ArchiveFile() noexcept = default;

	/**
	 * Visit all entries inside this archive.
	 */
	virtual void Visit(ArchiveVisitor &visitor) = 0;

	/**
	 * Opens an InputStream of a file within the archive.
	 *
	 * Throws std::runtime_error on error.
	 *
	 * @param path the path within the archive
	 */
	virtual InputStreamPtr OpenStream(const char *path,
					  Mutex &mutex) = 0;
};

#endif
