// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#pragma once

#include "net/Features.hxx" // for HAVE_TCP, HAVE_UN
#include "config.h" // for HAVE_LIBSODIUM

#ifdef HAVE_TCP
#include "net/MaskedInetAddress.hxx"
#endif

#include <forward_list>
#include <map>
#include <optional>
#include <string>

struct ConfigData;
class SocketAddress;

class PermissionConfig {
	std::map<std::string, unsigned, std::less<>> passwords;

#ifdef HAVE_LIBSODIUM
	struct Argon2idPermissions {
		std::string argon2id;
		unsigned permissions;

		[[nodiscard]]
		explicit Argon2idPermissions(std::string_view _argon2id, unsigned _permissions) noexcept
			:argon2id(_argon2id), permissions(_permissions) {}
	};

	std::forward_list<Argon2idPermissions> argon2id_permissions;
#endif

#ifdef HAVE_TCP
	struct HostPermissions {
		MaskedInetAddress address;

		unsigned permissions;
	};

	std::forward_list<HostPermissions> host_permissions;
#endif

#ifdef HAVE_UN
	unsigned local_permissions;
#endif

	unsigned default_permissions;

public:
	[[nodiscard]]
	explicit PermissionConfig(const ConfigData &config);

	unsigned GetDefaultPermissions() const noexcept {
		return default_permissions;
	}

	/**
	 * @return the permissions for the given password or
	 * std::nullopt if the password is not accepted
	 */
	[[gnu::pure]]
	std::optional<unsigned> GetPermissionFromPassword(std::string_view password) const noexcept;

#ifdef HAVE_UN
	[[gnu::const]]
	unsigned GetLocalPermissions() const noexcept {
		return local_permissions;
	}
#endif

#ifdef HAVE_TCP
	[[gnu::pure]]
	int GetPermissionsFromAddress(SocketAddress address) const noexcept;
#endif
};
