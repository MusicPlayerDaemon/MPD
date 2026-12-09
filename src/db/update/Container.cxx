// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "Walk.hxx"
#include "UpdateIO.hxx"
#include "UpdateDomain.hxx"
#include "song/DetachedSong.hxx"
#include "db/DatabaseLock.hxx"
#include "db/plugins/simple/Directory.hxx"
#include "db/plugins/simple/Song.hxx"
#include "storage/StorageInterface.hxx"
#include "decoder/DecoderPlugin.hxx"
#include "decoder/DecoderList.hxx"
#include "fs/AllocatedPath.hxx"
#include "storage/FileInfo.hxx"
#include "Log.hxx"

#include <forward_list>

#ifndef _WIN32
#include "fs/FileSystem.hxx"
#include <cerrno>
#include <unistd.h>
#endif

/**
 * Let each decoder plugin which supports container files with this
 * suffix scan the file, until one returns tracks.  An empty list
 * means the plugin does not support this file, and the next one is
 * tried.
 *
 * Throws on error; no other plugin is tried after an error.
 */
static std::forward_list<DetachedSong>
ScanContainer(Path path_fs, std::string_view suffix)
{
	for (const auto &plugin : GetEnabledDecoderPlugins()) {
		if (!plugin.SupportsContainerSuffix(suffix))
			continue;

		auto v = plugin.container_scan(path_fs);
		if (!v.empty())
			return v;
	}

	return {};
}

bool
UpdateWalk::UpdateContainerFile(Directory &directory,
				std::string_view name, std::string_view suffix,
				const StorageFileInfo &info) noexcept
{
	if (decoder_plugins_find([suffix](const DecoderPlugin &plugin){
			return plugin.SupportsContainerSuffix(suffix);
		}) == nullptr)
		return false;

	bool unmodified_container = false;
	{
		const ScopeDatabaseLock protect;
		if (const auto *existing = directory.FindChild(name);
		    existing != nullptr) {
			if (existing->IsMount())
				return true;

			if (existing->mtime == info.mtime && !walk_discard) {
				if (existing->device == DEVICE_CONTAINER)
					unmodified_container = true;
				else if (existing->device == DEVICE_INARCHIVE)
					/* already indexed as an unmodified
					   archive; let UpdateArchiveFile()
					   mark it without re-scanning */
					return false;
			}
		}

		if (!unmodified_container) {
			if (const auto *song = directory.FindSong(name);
			    song != nullptr &&
			    CompareMtimeCoarse(info.mtime, song->mtime) &&
			    !walk_discard)
				/* already indexed as an unmodified single song */
				return false;
		}
	}

	const auto pathname = storage.MapChildFS(directory.GetPath(), name);
	if (pathname.IsNull())
		/* not a local file: skip, because the container API
		   supports only local files */
		return false;

#ifndef _WIN32
	if (!CheckAccess(pathname, R_OK) && errno == EACCES) {
		FmtError(update_domain,
			 "no read permissions on {}/{}",
			 directory.GetPath(), name);
		return true;
	}
#endif

	if (unmodified_container) {
		const ScopeDatabaseLock protect;
		if (auto *existing = directory.FindChild(name);
		    existing != nullptr &&
		    existing->device == DEVICE_CONTAINER)
			existing->mark = true;
		return true;
	}

	std::forward_list<DetachedSong> v;
	bool error = false;
	try {
		v = ScanContainer(pathname, suffix);
	} catch (...) {
		LogError(std::current_exception());
		error = true;
	}

	if (v.empty()) {
		const ScopeDatabaseLock protect;
		if (auto *existing = directory.FindChild(name);
		    existing != nullptr &&
		    existing->device == DEVICE_CONTAINER) {
			editor.DeleteDirectory(existing);
			modified = true;
		}

		return error;
	}

	Directory *contdir;
	{
		const ScopeDatabaseLock protect;
		contdir = MakeVirtualDirectoryIfModified(directory, name,
							 info,
							 DEVICE_CONTAINER);
		if (contdir == nullptr)
			return true;
	}

	for (auto &vtrack : v) {
		auto song = std::make_unique<Song>(std::move(vtrack),
						   *contdir);

		// shouldn't be necessary but it's there..
		song->mtime = info.mtime;

		FmtNotice(update_domain, "added {}/{}",
			  contdir->GetPath(),
			  song->filename);

		{
			const ScopeDatabaseLock protect;
			contdir->AddSong(std::move(song));
		}

		modified = true;
	}

	return true;
}
