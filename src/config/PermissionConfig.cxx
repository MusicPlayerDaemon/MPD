// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "PermissionConfig.hxx"
#include "config/Param.hxx"
#include "config/Data.hxx"
#include "config/Option.hxx"
#include "lib/fmt/RuntimeError.hxx"
#include "util/StringSplit.hxx"
#include "Permissions.hxx"

#ifdef HAVE_TCP
#include "net/AddressInfo.hxx"
#include "net/Resolver.hxx"
#endif

#include <utility>

static constexpr char PERMISSION_PASSWORD_CHAR = '@';

PermissionConfig::PermissionConfig(const ConfigData &config)
	:default_permissions(PERMISSION_READ | PERMISSION_ADD |
			     PERMISSION_PLAYER | PERMISSION_OUTPUT |
			     PERMISSION_CONTROL | PERMISSION_ADMIN)

{
	for (const auto &param : config.GetParamList(ConfigOption::PASSWORD)) {
		default_permissions = 0;

		param.With([this](const std::string_view value){
			const auto [password, permissions] =
				Split(value, PERMISSION_PASSWORD_CHAR);
			if (permissions.data() == nullptr)
				throw FmtRuntimeError("{:?} not found in password string",
						      PERMISSION_PASSWORD_CHAR);

			passwords.emplace(password, ParsePermissions(permissions));
		});
	}

	config.With(ConfigOption::DEFAULT_PERMS, [this](const char *value){
		if (value != nullptr)
			default_permissions = ParsePermissions(value);
	});

#ifdef HAVE_UN
	local_permissions = config.With(ConfigOption::LOCAL_PERMISSIONS, [this](const char *value){
		return value != nullptr
			? ParsePermissions(value)
			: default_permissions;
	});
#endif

#ifdef HAVE_TCP
	for (const auto &param : config.GetParamList(ConfigOption::HOST_PERMISSIONS)) {
		default_permissions = 0;

		param.With([this](std::string_view value){
			auto [host_sv, permissions_s] = Split(value, ' ');
			unsigned permissions = ParsePermissions(permissions_s);

			const std::string host_s{host_sv};

			MaskedInetAddress masked_address;
			if (masked_address.Parse(host_s.c_str())) {
				host_permissions.emplace_front(masked_address, permissions);
			} else {
				for (const auto &i : Resolve(host_s.c_str(), 0,
							     AI_PASSIVE, SOCK_STREAM)) {
					if (masked_address.CopyFrom(i))
						host_permissions.emplace_front(masked_address, permissions);
				}
			}
		});
	}
#endif
}

#ifdef HAVE_TCP

int
PermissionConfig::GetPermissionsFromAddress(SocketAddress _address) const noexcept
{
	BareInetAddress address;
	if (!address.CopyFrom(_address))
		return -1;

	for (const auto &i : host_permissions)
		if (i.address.Matches(address))
			return i.permissions;

	return -1;
}

#endif

std::optional<unsigned>
PermissionConfig::GetPermissionFromPassword(std::string_view password) const noexcept
{
	auto i = passwords.find(password);
	if (i == passwords.end())
		return std::nullopt;

	return i->second;
}
