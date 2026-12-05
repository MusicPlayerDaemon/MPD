// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "Permissions.hxx"
#include "lib/fmt/RuntimeError.hxx"
#include "util/IterableSplitString.hxx"

static constexpr char PERMISSION_SEPARATOR = ',';

static constexpr struct {
	const char *name;
	unsigned value;
} permission_names[] = {
	{ "read", PERMISSION_READ },
	{ "add", PERMISSION_ADD },
	{ "player", PERMISSION_PLAYER },
	{ "output", PERMISSION_OUTPUT },
	{ "control", PERMISSION_CONTROL },
	{ "admin", PERMISSION_ADMIN },
	{ nullptr, 0 },
};

static unsigned
ParsePermission(std::string_view s)
{
	for (auto i = permission_names; i->name != nullptr; ++i)
		if (s == i->name)
			return i->value;

	throw FmtRuntimeError("unknown permission {:?}", s);
}

unsigned
ParsePermissions(std::string_view string)
{
	unsigned permission = 0;

	for (const auto i : IterableSplitString(string, PERMISSION_SEPARATOR))
		if (!i.empty())
			permission |= ParsePermission(i);

	/* for backwards compatiblity with MPD 0.22 and older,
	   "control" implies "player" */
	if (permission & PERMISSION_CONTROL)
		permission |= PERMISSION_PLAYER;

	/* for backwards compatiblity with MPD 0.25 and older,
	  "admin" implies "output" */
	if (permission & PERMISSION_ADMIN)
		permission |= PERMISSION_OUTPUT;

	return permission;
}
