// SPDX-License-Identifier: MIT
/**
   Copyright (C) Beckhoff Automation GmbH & Co. KG
 */

#pragma once

#include "AdsDevice.h"

namespace bhf
{
namespace ads
{

struct SysServAccess {
	SysServAccess(const GatewayConfig &gw, AmsNetId netid, uint16_t port);
	/** Read the stored ADS state for the next OS startup. */
	uint32_t GetStartupState() const;
	long Reconfig(uint32_t timeout) const;
	/** Set the startup state without changing the current running state. */
	long SetStartupState(ADSSTATE state) const;

    private:
	AdsDevice device;
};
}
}
