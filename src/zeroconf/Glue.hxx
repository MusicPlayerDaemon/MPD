// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright The Music Player Daemon Project

#pragma once

#include "Helper.hxx"
#include "zeroconf/Features.h"

#include <memory>

struct ConfigData;
class EventLoop;
class ZeroconfHelper;

#ifdef HAVE_ZEROCONF

/**
 * Throws on error.
 */
std::unique_ptr<ZeroconfHelper>
ZeroconfInit(EventLoop &loop, const ConfigData &config, unsigned port);

#endif /* ! HAVE_ZEROCONF */
