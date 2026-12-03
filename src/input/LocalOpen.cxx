// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "LocalOpen.hxx"
#include "InputStream.hxx"
#include "plugins/FileInputPlugin.hxx"
#include "io/FileHandle.hxx"
#include "config.h"

#include "io/uring/Features.h"
#ifdef HAVE_URING
#include "plugins/UringInputPlugin.hxx"
#endif

#include "archive/Features.h" // for ENABLE_ARCHIVE
#ifdef ENABLE_ARCHIVE
#include "plugins/ArchiveInputPlugin.hxx"
#endif

#include "fs/Path.hxx"
#include "system/Error.hxx"

#include <cassert>

InputStreamPtr
OpenLocalFileInputStream(Path path, Mutex &mutex)
{
	InputStreamPtr is;

#ifdef HAVE_URING
	if (IsUringInputPluginAvailable())
		is = OpenUringInputStream(path.c_str(), mutex);
	else
#endif
		is = OpenFileInputStream(path, mutex);

	assert(is);
	assert(is->IsReady());

	return is;
}

InputStreamPtr
OpenLocalArchiveInputStream([[maybe_unused]] Path path,
			    [[maybe_unused]] Mutex &mutex)
{
#ifdef ENABLE_ARCHIVE
	auto is = OpenArchiveInputStream(path, mutex);
	assert(!is || is->IsReady());
	return is;
#else
	return nullptr;
#endif
}

InputStreamPtr
OpenLocalInputStream(Path path, Mutex &mutex)
{
#ifdef ENABLE_ARCHIVE
	try {
		return OpenLocalFileInputStream(path, mutex);
	} catch (const std::system_error &e) {
		if (IsPathNotFound(e)) {
			/* ENOTDIR means this may be a path inside an archive
			   file */
			if (auto is = OpenLocalArchiveInputStream(path, mutex))
				return is;
		}

		throw;
	}
#else
	return OpenLocalFileInputStream(path, mutex);
#endif
}

InputStreamPtr
OpenLocalInputStream(Path path, UniqueFileHandle &&file, Mutex &mutex)
{
	InputStreamPtr is;

#ifdef HAVE_URING
	if (IsUringInputPluginAvailable())
		is = OpenUringInputStream(path.c_str(), std::move(file), mutex);
	else
#endif
		is = OpenFileInputStream(path, std::move(file), mutex);

	assert(is);
	assert(is->IsReady());

	return is;

}
