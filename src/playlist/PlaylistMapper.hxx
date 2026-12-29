// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#pragma once

#include "db/Features.hxx" // for ENABLE_DATABASE
#include "thread/Mutex.hxx"

#include <memory>
#include <string_view>

class SongEnumerator;
class Database;
class Storage;
class PlaylistDirectory;

/**
 * Opens a playlist from an URI relative to the playlist or music
 * directory, or a stored playlist managed by the database.
 *
 * Throws on error.
 *
 * @return a playlist, or nullptr if the file is not supported
 */
std::unique_ptr<SongEnumerator>
playlist_mapper_open(std::string_view uri,
#ifdef ENABLE_DATABASE
		     const Database *db, Storage *storage,
#endif
		     const PlaylistDirectory *stored_playlists,
		     Mutex &mutex);
