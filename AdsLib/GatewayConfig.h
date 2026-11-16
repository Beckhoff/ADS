// SPDX-License-Identifier: MIT
/**
   Copyright (c) Beckhoff Automation GmbH & Co. KG
 */

#pragma once

#include <string>

namespace bhf
{
namespace ads
{
/**
 * How to connect to the gateway, the AMS router of a target system, which
 * receives our ADS requests. A hostname or IP address converts to a
 * GatewayConfig, so passing just that works like it always did.
 */
struct GatewayConfig {
	GatewayConfig(const char *gateway)
		: host(gateway ? gateway : "")
	{
	}

	GatewayConfig(const std::string &gateway)
		: host(gateway)
	{
	}

	/** hostname or IP address, optionally followed by ":<port>" */
	std::string host;
};
}
}
