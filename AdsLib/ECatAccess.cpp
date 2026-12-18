#include "ECatAccess.h"
#include "Log.h"
#include <iostream>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace bhf
{
namespace ads
{
#define IOADS_IGR_IODEVICESTATE_BASE 0x5000
#define IOADS_IOF_READDEVIDS 0x1
#define IOADS_IOF_READDEVNAME 0x1
#define IOADS_IOF_READDEVCOUNT 0x2
#define IOADS_IOF_READDEVNETID 0x5
#define IOADS_IOF_READDEVTYPE 0x7

#define ECADS_IGRP_MASTER_COUNT_SLAVE 0x00000006
#define ECADS_IGRP_MASTER_SLAVE_ADDRESSES 0x00000007
#define ECADS_IGRP_SLAVE_STATEMACHINE 0x00000009
#define ECADS_IGRP_MASTER_FLBCMDS 0x0000002C

#define DEVICE_STATE_MASK 0x000F
#define DEVICE_STATE_INIT 0x0001
#define DEVICE_STATE_PREOP 0x0002
#define DEVICE_STATE_BOOTSTRAP 0x0003
#define DEVICE_STATE_SAFEOP 0x0004
#define DEVICE_STATE_OP 0x0008
#define DEVICE_STATE_ERROR 0x0010
#define DEVICE_STATE_INVALID_VPRS 0x0020
#define DEVICE_STATE_INITCMD_ERROR 0x0040
#define DEVICE_STATE_DISABLED 0x0080
#define DEVICE_STATE_NOT_PRESENT 0x0100
#define DEVICE_STATE_LINK_WITHOUT_COMM 0x0200
#define DEVICE_STATE_MISSING_LINK 0x0400
#define DEVICE_STATE_ADDITIONAL_LINK 0x0800
#define DEVICE_STATE_PORT_A 0x1000
#define DEVICE_STATE_PORT_B 0x2000
#define DEVICE_STATE_PORT_C 0x4000
#define DEVICE_STATE_PORT_D 0x8000

#define SOCCOM_REG_SOCCOM_TYPE 0
#define EC_CMD_TYPE_APRD 1
#define EC_HEAD_IDX_EXTERN_VALUE 0xff

#pragma pack(push, 1)
struct ETYPE_EC_HEADER {
	uint8_t cmd;
	uint8_t idx;
	uint16_t adp;
	uint16_t ado;
	uint16_t length;
	uint16_t irq;
};

struct ETYPE_EC_ULONG_CMD {
	ETYPE_EC_HEADER head;
	uint32_t data;
	uint16_t cnt;
};
#pragma pack(pop)

ECatAccess::ECatAccess(const GatewayConfig &gw, const AmsNetId netid,
		       const uint16_t port)
	: gw(gw)
	, device(gw, netid, port ? port : uint16_t(AMSPORT_R0_IO))
{
}

long ECatAccess::ListECatMasters(std::ostream &os) const
{
	uint32_t numberOfDevices = 0;
	uint32_t bytesRead = 0;

	auto status = device.ReadReqEx2(IOADS_IGR_IODEVICESTATE_BASE,
					IOADS_IOF_READDEVCOUNT,
					sizeof(numberOfDevices),
					&numberOfDevices, &bytesRead);

	if (status != ADSERR_NOERR) {
		LOG_ERROR("Reading device count failed with 0x" << std::hex
								<< status);
		return status;
	}

	if (bytesRead != sizeof(numberOfDevices)) {
		LOG_ERROR("Corrupt device count length: " << std::dec
							  << bytesRead);
		return ADSERR_DEVICE_INVALIDDATA;
	}

	numberOfDevices = letoh(numberOfDevices);
	if (numberOfDevices == 0) {
		return status;
	}

	// A device id is 16 bit, so a bigger count is nonsense and would make
	// the "+ 1" below wrap to an empty vector we then index into.
	if (numberOfDevices > std::numeric_limits<uint16_t>::max()) {
		LOG_ERROR("Device count out of range: " << std::dec
							<< numberOfDevices);
		return ADSERR_DEVICE_INVALIDDATA;
	}

	// the first element of the vector is set to devCount,
	// so the actual device Ids start at index 1
	std::vector<uint16_t> deviceIds(numberOfDevices + 1);

	status = device.ReadReqEx2(IOADS_IGR_IODEVICESTATE_BASE,
				   IOADS_IOF_READDEVIDS,
				   deviceIds.size() * sizeof(uint16_t),
				   deviceIds.data(), &bytesRead);

	if (status != ADSERR_NOERR) {
		LOG_ERROR("Reading device ids failed with 0x" << std::hex
							      << status);
		return status;
	}

	// Skip the device count, which is at the first index
	for (uint32_t i = 1; i <= numberOfDevices; i++) {
		uint16_t devType;
		status = device.ReadReqEx2(
			IOADS_IGR_IODEVICESTATE_BASE + deviceIds[i],
			IOADS_IOF_READDEVTYPE, sizeof(devType), &devType,
			&bytesRead);

		if (status != ADSERR_NOERR) {
			LOG_ERROR("Reading type for device["
				  << deviceIds[i] << "] failed with 0x"
				  << std::hex << status);
			return status;
		}

		char deviceName[0xff] = { 0 };
		status = device.ReadReqEx2(
			IOADS_IGR_IODEVICESTATE_BASE + deviceIds[i],
			IOADS_IOF_READDEVNAME, sizeof(deviceName) - 1,
			deviceName, &bytesRead);

		if (status != ADSERR_NOERR) {
			LOG_ERROR("Reading name for device["
				  << deviceIds[i] << "] failed with 0x"
				  << std::hex << status);
			return status;
		}

		AmsNetId netId = { 0 };
		status = device.ReadReqEx2(IOADS_IGR_IODEVICESTATE_BASE +
						   deviceIds[i],
					   IOADS_IOF_READDEVNETID,
					   sizeof(netId), &netId, &bytesRead);

		if (status != ADSERR_NOERR) {
			LOG_ERROR("Reading AmsNetId for device["
				  << deviceIds[i] << "] failed with 0x"
				  << std::hex << status);
			return status;
		}

		makeAbsolute(netId, device.m_Addr.netId);
		const auto slaveCount = CountECatSlaves(netId);
		os << deviceIds[i] << " | " << devType << " | " << deviceName
		   << " | " << netId << " | " << slaveCount << '\n';
	}
	return status;
}

uint32_t ECatAccess::CountECatSlaves(const AmsNetId &ecatMaster) const
{
	uint32_t bytesRead;

	ETYPE_EC_ULONG_CMD cmd = {};
	cmd.head.cmd = EC_CMD_TYPE_APRD;
	cmd.head.idx = EC_HEAD_IDX_EXTERN_VALUE;
	cmd.head.adp = 0;
	cmd.head.ado = SOCCOM_REG_SOCCOM_TYPE;
	cmd.head.length = sizeof(uint32_t);
	cmd.head.irq = 0;

	// The EtherCAT master is a different AdsDevice with a NetId of its own.
	// In standalone mode that NetId needs a route through our gateway, too.
	const AdsDevice master{ gw, ecatMaster, 0xffff };
	const auto status = master.ReadWriteReqEx2(ECADS_IGRP_MASTER_FLBCMDS, 0,
						   sizeof(cmd), &cmd,
						   sizeof(cmd), &cmd,
						   &bytesRead);

	// When no coupler is connected, the request returns a device timeout
	if (status == ADSERR_DEVICE_TIMEOUT) {
		return 0;
	}
	if (status == ADSERR_NOERR) {
		return cmd.head.adp;
	}

	LOG_ERROR("Reading slave count for ["
		  << ecatMaster << "] failed with 0x" << std::hex << status);
	throw AdsException(status);
}

namespace
{
void ReadExactly(const AdsDevice &device, const uint32_t indexGroup,
		 void *const buffer, const size_t length,
		 const char *const what)
{
	uint32_t bytesRead = 0;
	const auto status =
		device.ReadReqEx2(indexGroup, 0, length, buffer, &bytesRead);

	if (status != ADSERR_NOERR) {
		LOG_ERROR("Reading " << what << " failed with 0x" << std::hex
				     << status);
		throw AdsException(status);
	}
	if (bytesRead != length) {
		LOG_ERROR("Corrupt " << what << " length: " << std::dec
				     << bytesRead);
		throw AdsException(ADSERR_DEVICE_INVALIDDATA);
	}
}

// The way the TwinCAT System Manager shows it, e.g. "ERR SAFEOP LNK_MIS B"
std::string StateText(const uint16_t state)
{
	std::string text;
	switch (state & DEVICE_STATE_MASK) {
	case DEVICE_STATE_INIT:
		text = "INIT";
		break;
	case DEVICE_STATE_PREOP:
		text = "PREOP";
		break;
	case DEVICE_STATE_BOOTSTRAP:
		text = "BOOT";
		break;
	case DEVICE_STATE_SAFEOP:
		text = "SAFEOP";
		break;
	case DEVICE_STATE_OP:
		text = "OP";
		break;
	default:
		text = std::to_string(state & DEVICE_STATE_MASK);
	}

	if (state & DEVICE_STATE_ERROR) {
		text.insert(0, "ERR ");
	}

	// in the order the System Manager appends them
	static const std::pair<uint16_t, const char *> flags[] = {
		{ DEVICE_STATE_INVALID_VPRS, " VPRS" },
		{ DEVICE_STATE_INITCMD_ERROR, " INIT_ERR" },
		{ DEVICE_STATE_DISABLED, " DISABLED" },
		{ DEVICE_STATE_NOT_PRESENT, " NO_COMM" },
		{ DEVICE_STATE_LINK_WITHOUT_COMM, " LNK_ERR" },
		{ DEVICE_STATE_MISSING_LINK, " LNK_MIS" },
		{ DEVICE_STATE_ADDITIONAL_LINK, " LNK_ADD" },
		{ DEVICE_STATE_PORT_A, " A" },
		{ DEVICE_STATE_PORT_B, " B" },
		{ DEVICE_STATE_PORT_C, " C" },
		{ DEVICE_STATE_PORT_D, " D" },
	};
	for (const auto &flag : flags) {
		if (state & flag.first) {
			text += flag.second;
		}
	}
	return text;
}
}

ECatMasterAccess::ECatMasterAccess(const GatewayConfig &gw,
				   const AmsNetId netId, const uint16_t port)
	: device(gw, netId, port ? port : uint16_t(0xffff))
{
}

std::vector<ECatSlaveState> ECatMasterAccess::ReadSlaves() const
{
	uint32_t count = 0;
	ReadExactly(device, ECADS_IGRP_MASTER_COUNT_SLAVE, &count,
		    sizeof(count), "slave count");

	// Station addresses are 16 bit, so a bigger count is nonsense.
	count = letoh(count);
	if (count > std::numeric_limits<uint16_t>::max()) {
		LOG_ERROR("Slave count out of range: " << std::dec << count);
		throw AdsException(ADSERR_DEVICE_INVALIDDATA);
	}
	if (!count) {
		return {};
	}

	// The master keeps both lists in the order of its slaves.
	std::vector<uint16_t> addresses(count);
	std::vector<uint16_t> states(count);
	ReadExactly(device, ECADS_IGRP_MASTER_SLAVE_ADDRESSES, addresses.data(),
		    count * sizeof(uint16_t), "slave addresses");
	ReadExactly(device, ECADS_IGRP_SLAVE_STATEMACHINE, states.data(),
		    count * sizeof(uint16_t), "slave states");

	std::vector<ECatSlaveState> slaves;
	for (uint32_t i = 0; i < count; ++i) {
		slaves.push_back({ letoh(addresses[i]), letoh(states[i]) });
	}
	return slaves;
}

long ECatMasterAccess::ListSlaves(std::ostream &os) const
{
	for (const auto &slave : ReadSlaves()) {
		os << std::dec << slave.stationAddress << " | "
		   << StateText(slave.state) << '\n';
	}
	return ADSERR_NOERR;
}
}
}
