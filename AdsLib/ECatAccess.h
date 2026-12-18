#pragma once

#include "AdsDevice.h"
#include <vector>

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

struct ECatSlaveState {
	/** configured station address, e.g. 1001 */
	uint16_t stationAddress;

	/** EtherCAT state in bits 0-3, error and link flags of the master above */
	uint16_t state;
};

/**
 * Access an EtherCAT master directly, by the AmsNetId 'ecat list-masters'
 * prints for it.
 */
struct ECatMasterAccess {
	ECatMasterAccess(const GatewayConfig &gw, AmsNetId netId,
			 const uint16_t port);

	/** Read the slaves configured for the master, as the master sees them */
	std::vector<ECatSlaveState> ReadSlaves() const;
	long ListSlaves(std::ostream &os) const;

    private:
	AdsDevice device;
};
}
}
