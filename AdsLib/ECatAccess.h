#pragma once

#include "AdsDevice.h"

namespace bhf
{
namespace ads
{
struct ECatAccess {
	ECatAccess(const GatewayConfig &gw, AmsNetId netId,
		   const uint16_t port);
	long ListECatMasters(std::ostream &os) const;

    private:
	const GatewayConfig gw;
	AdsDevice device;
	uint32_t CountECatSlaves(const AmsNetId &ecatMaster) const;
};
}
}
