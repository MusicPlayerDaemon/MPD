// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "PlaylistMapper.hxx"
#include "PlaylistFile.hxx"
#include "PlaylistRegistry.hxx"
#include "PlaylistStream.hxx"
#include "PlaylistFile.hxx"
#include "PlaylistDirectory.hxx"
#include "SongEnumerator.hxx"
#include "input/InputStream.hxx"
#include "input/WaitReady.hxx"
#include "fs/AllocatedPath.hxx"
#include "db/Interface.hxx"
#include "storage/StorageInterface.hxx"
#include "uri/Util.hxx"

#include <cassert>
#include <exception> // for std::exception_ptr

/**
 * Load a playlist from the configured playlist directory.
 */
static std::unique_ptr<SongEnumerator>
playlist_open_in_playlist_dir(const PlaylistDirectory &stored_playlists,
			      std::string_view uri, Mutex &mutex)
{
	assert(spl_valid_name(uri));

	const auto path_fs = stored_playlists.MapNameToPath(uri);
	if (path_fs.IsNull())
		return nullptr;

	return playlist_open_path(path_fs, mutex);
}

#ifdef ENABLE_DATABASE

/**
 * Load a playlist from the configured music directory.
 */
static std::unique_ptr<SongEnumerator>
playlist_open_in_storage(std::string_view uri, Storage *storage, Mutex &mutex)
{
	assert(UriIsCanonicalRelativePath(uri));

	if (storage == nullptr)
		return nullptr;

	if (const auto path = storage->MapFS(uri); !path.IsNull())
		return playlist_open_path(path, mutex);

	auto is = storage->OpenFile(uri, mutex);
	LockWaitReady(*is);
	return playlist_list_open_stream(std::move(is), uri);
}

#endif

std::unique_ptr<SongEnumerator>
playlist_mapper_open(std::string_view uri,
#ifdef ENABLE_DATABASE
		     const Database *db, Storage *storage,
#endif
		     const PlaylistDirectory *stored_playlists,
		     Mutex &mutex)
{
	std::exception_ptr error;

	if (stored_playlists != nullptr && spl_valid_name(uri)) {
		try {
			auto playlist = playlist_open_in_playlist_dir(*stored_playlists, uri, mutex);
			if (playlist != nullptr)
				return playlist;
		} catch (...) {
			/* postpone this exception, try playlist in
			   music_directory first */
			error = std::current_exception();
		}
	}

#ifdef ENABLE_DATABASE
	if (UriIsCanonicalRelativePath(uri)) {
		try {
			auto playlist = playlist_open_in_storage(uri, storage, mutex);
			if (playlist != nullptr)
				return playlist;
		} catch (...) {
			/* postpone this exception, try the database
			   first */
			error = std::current_exception();
		}
	}

	if (db != nullptr && spl_valid_name(uri)) {
		auto playlist = db->OpenStoredPlaylist(uri);
		if (playlist != nullptr)
			return playlist;
	}
#endif

	if (error)
		std::rethrow_exception(error);

	return nullptr;
}
