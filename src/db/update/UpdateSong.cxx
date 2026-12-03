// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "Walk.hxx"
#include "UpdateIO.hxx"
#include "UpdateDomain.hxx"
#include "lib/fmt/ExceptionFormatter.hxx"
#include "db/DatabaseLock.hxx"
#include "db/plugins/simple/Directory.hxx"
#include "db/plugins/simple/Song.hxx"
#include "decoder/DecoderList.hxx"
#include "storage/FileInfo.hxx"
#include "Log.hxx"

#include <unistd.h>

/**
 * Truncate to seconds to match the DB round-trip through time_t.
 * This is the precision stored in the database file.
 */
static bool
CompareMtimeCoarse(std::chrono::system_clock::time_point info_mtime,
		 std::chrono::system_clock::time_point song_mtime) noexcept
{
	return std::chrono::system_clock::to_time_t(info_mtime) ==
	       std::chrono::system_clock::to_time_t(song_mtime);
}

inline bool
UpdateWalk::UpdateSongFile2(Directory &directory,
			    std::string_view name, std::string_view suffix,
			    const StorageFileInfo &info) noexcept
try {
	Song *song;
	{
		const ScopeDatabaseLock protect;
		if (const auto *existing = directory.FindChild(name);
		    existing != nullptr &&
		    existing->device == DEVICE_INARCHIVE &&
		    existing->mtime == info.mtime &&
		    !walk_discard)
			/* already indexed as an unmodified archive;
			   skip re-probing decoder plugins and let
			   UpdateArchiveFile() mark it */
			return false;

		song = directory.FindSong(name);
	}

	if (!directory_child_access(storage, directory, name, R_OK)) {
		FmtError(update_domain,
			 "no read permissions on {}/{}",
			 directory.GetPath(), name);
		return true;
	}

	if (!(song != nullptr &&
	      CompareMtimeCoarse(info.mtime, song->mtime) &&
	      !walk_discard) &&
	    UpdateContainerFile(directory, name, suffix, info)) {
		return true;
	}

	if (song == nullptr) {
		FmtDebug(update_domain, "reading {}/{}",
			 directory.GetPath(), name);

		auto new_song = Song::LoadFile(storage, name, info,
					       directory);
		if (!new_song) {
			FmtDebug(update_domain,
				 "ignoring unrecognized file {}/{}",
				 directory.GetPath(), name);
			return false;
		}

		new_song->mark = true;
		new_song->added = std::chrono::system_clock::now();

		{
			const ScopeDatabaseLock protect;
			directory.AddSong(std::move(new_song));
		}

		modified = true;
		FmtNotice(update_domain, "added {}/{}",
			  directory.GetPath(), name);
	} else if (!CompareMtimeCoarse(info.mtime, song->mtime) ||
		   walk_discard) {
		FmtNotice(update_domain, "updating {}/{}",
			  directory.GetPath(), name);
		if (song->UpdateFile(storage, info)) {
			song->mark = true;
		} else {
			FmtDebug(update_domain,
				 "deleting unrecognized file {}/{}",
				 directory.GetPath(), name);
			editor.LockDeleteSong(directory, song);
			modified = true;
			return false;
		}

		modified = true;
	} else {
		/* not modified */
		song->mark = true;
	}

	return true;
} catch (...) {
	FmtError(update_domain,
		 "error reading file {}/{}: {}",
		 directory.GetPath(), name, std::current_exception());
	return true;
}

bool
UpdateWalk::UpdateSongFile(Directory &directory,
			   std::string_view name, std::string_view suffix,
			   const StorageFileInfo &info) noexcept
{
	if (!decoder_plugins_supports_suffix(suffix))
		return false;

	if (!UpdateSongFile2(directory, name, suffix, info))
		/* if a decoder plugin and an archive plugin share a
		   suffix (e.g. ".iso"), fall through to
		   UpdateArchiveFile(), but still return true so
		   unrecognized audio files never fall through to
		   UpdatePlaylistFile() (which registers audio suffixes
		   such as ".flac"/".mp3" for embedded CUE sheets) */
		UpdateArchiveFile(directory, name, suffix, info);

	return true;
}
