// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#pragma once

#include "Ptr.hxx"
#include "thread/Mutex.hxx"

class Path;
class UniqueFileHandle;

/**
 * Open a regular local file (without archive fallback).
 *
 * Throws on error (e.g. std::system_error with ENOTDIR when a path
 * component is a regular file).
 */
InputStreamPtr
OpenLocalFileInputStream(Path path, Mutex &mutex);

/**
 * Open a file inside a local archive.  Returns nullptr if the path
 * does not refer to a supported archive (or if archive support is
 * disabled).
 *
 * Throws on error.
 */
InputStreamPtr
OpenLocalArchiveInputStream(Path path, Mutex &mutex);

/**
 * Open a "local" file.  This is a wrapper for the input plugins
 * "file" and "archive".
 *
 * Throws std::runtime_error on error.
 */
InputStreamPtr
OpenLocalInputStream(Path path, Mutex &mutex);

InputStreamPtr
OpenLocalInputStream(Path path, UniqueFileHandle &&file, Mutex &mutex);
