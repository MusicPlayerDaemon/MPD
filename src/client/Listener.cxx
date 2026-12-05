// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#include "Listener.hxx"
#include "Client.hxx"
#include "Instance.hxx"
#include "Partition.hxx"
#include "config/PermissionConfig.hxx"
#include "net/Features.hxx" // for HAVE_TCP, HAVE_UN
#include "net/PeerCredentials.hxx"
#include "net/UniqueSocketDescriptor.hxx"
#include "net/SocketAddress.hxx"

static unsigned
GetPermissions(const PermissionConfig &config,
	       SocketAddress address, const SocketPeerCredentials cred) noexcept
{
	(void)cred; // TODO: implement option to derive permissions from uid

#ifdef HAVE_UN
	if (address.GetFamily() == AF_LOCAL)
		return config.GetLocalPermissions();
#endif

#ifdef HAVE_TCP
	if (int permissions = config.GetPermissionsFromAddress(address);
	    permissions >= 0)
		return permissions;
#endif

	return config.GetDefaultPermissions();
}

void
ClientListener::OnAccept(UniqueSocketDescriptor fd,
			 SocketAddress address) noexcept
{
	const auto cred = fd.GetPeerCredentials();

	client_new(GetEventLoop(), partition,
		   std::move(fd), address, cred,
		   GetPermissions(partition.instance.permissions, address, cred));
}
