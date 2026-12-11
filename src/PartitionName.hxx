// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#pragma once

#include "util/CharUtil.hxx"
#include "util/StringVerify.hxx"

static constexpr bool
IsValidPartitionName(const char *name) noexcept
{
	return CheckCharsNonEmpty(name, [](char ch) {
		return IsAlphaNumericASCII(ch) || ch == '-' || ch == '_';
	});
}
