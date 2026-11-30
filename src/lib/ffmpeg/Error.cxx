// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "Error.hxx"
#include "lib/fmt/RuntimeError.hxx"

std::runtime_error
MakeFfmpegError(int errnum)
{
	return std::runtime_error(FfmpegErrorString{errnum}.c_str());
}

std::runtime_error
MakeFfmpegError(int errnum, const char *prefix)
{
	return FmtRuntimeError("{}: {}", prefix, FfmpegErrorString{errnum}.c_str());
}
