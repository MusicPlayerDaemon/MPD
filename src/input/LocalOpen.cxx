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
#include <exception> // for std::throw_with_nested()

InputStreamPtr
OpenLocalInputStream(Path path, Mutex &mutex)
{
	InputStreamPtr is;

#ifdef ENABLE_ARCHIVE
	try {
#endif
#ifdef HAVE_URING
		if (IsUringInputPluginAvailable())
			is = OpenUringInputStream(path.c_str(), mutex);
		else
#endif
			is = OpenFileInputStream(path, mutex);
#ifdef ENABLE_ARCHIVE
	} catch (const std::system_error &e) {
		if (!IsPathNotFound(e))
			throw;

		/* ENOTDIR means this may be a path inside an archive
		   file */
		try {
			is = OpenArchiveInputStream(path, mutex);
		} catch (...) {
			/* keep ENOTDIR as the outer exception so
			   callers can still fall back to container
			   decoders, while preserving the archive
			   error nested inside */
			std::throw_with_nested(e);
		}

		if (!is)
			throw;
	}
#endif

	assert(is);
	assert(is->IsReady());

	return is;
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
