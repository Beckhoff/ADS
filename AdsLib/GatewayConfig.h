// SPDX-License-Identifier: MIT
/**
   Copyright (c) Beckhoff Automation GmbH & Co. KG
 */

#pragma once

#include "TlsConfig.h"

#include <cstdint>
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

	/**
	 * Timeout in ms for establishing the TCP connection, for all addresses
	 * of host together. When it elapsed, AddLocalRoute() returns
	 * ADSERR_CLIENT_SYNCTIMEOUT and AdsDevice throws an AdsException with
	 * it. The default is longer than the 5000 ms of an ADS request on
	 * purpose: it only has to cut short the minutes some operating systems
	 * keep retrying, but slow links and targets that take a while to answer
	 * still get through.
	 */
	uint32_t connectTmms = 20000;

	/**
	 * Plain ADS by default, see TlsConfig for Secure ADS. For incomplete
	 * settings, AddLocalRoute() returns ADSERR_CLIENT_INVALIDPARM. Without
	 * Secure ADS support built in, it returns ADSERR_DEVICE_SRVNOTSUPP for
	 * anything but plain ADS.
	 */
	TlsConfig tls;
};
}
}
