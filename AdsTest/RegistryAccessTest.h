// SPDX-License-Identifier: MIT
/**
    Copyright (C) Beckhoff Automation GmbH & Co. KG
    Author: Jan Ole Hüser <j.hueser@beckhoff.com>
 */
#pragma once

#include "AdsLib.h"
#include "GatewayConfig.h"

namespace bhf
{
namespace adstest
{
int testDeleteRegistryKey(const bhf::ads::GatewayConfig &gw, AmsNetId netId,
			  uint16_t port);
}
}
