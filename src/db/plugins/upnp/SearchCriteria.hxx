// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#pragma once

#include <forward_list>
#include <string>

class SongFilter;

/**
 * Convert a #SongFilter to an UPnP "SearchCriteria" string.
 *
 * @param searchcaps the server's search capabilities
 */
std::string
BuildSearchCriteria(const SongFilter &filter,
		    const std::forward_list<std::string> &searchcaps);
