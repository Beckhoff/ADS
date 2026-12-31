// SPDX-License-Identifier: MIT
#include "SymbolAccess.h"
#include <cstring>
#include <iostream>
#include <sstream>
#include <vector>

using namespace bhf::ads;

// One symbol named x, with empty type name and comment.
static AdsSymbolEntry symbol{};
static std::vector<uint8_t> expected;
static std::vector<uint8_t> written;

AdsDevice::AdsDevice(const GatewayConfig &, AmsNetId netId, uint16_t port)
	: m_NetId(nullptr, ResourceDeleter<const AmsNetId>{ nullptr })
	, m_Addr{ netId, port }
	, m_LocalPort(nullptr, ResourceDeleter<const long>{ nullptr })
{
}

long AdsDevice::ReadReqEx2(uint32_t group, uint32_t, size_t length,
			   void *buffer, uint32_t *bytesRead) const
{
	const uint32_t info[] = { htole(uint32_t{ 1 }), symbol.entryLength };
	if (group == ADSIGRP_SYM_UPLOADINFO && length == sizeof(info)) {
		memcpy(buffer, info, length);
	} else if (group == ADSIGRP_SYM_UPLOAD &&
		   length == sizeof(symbol) + 4) {
		memcpy(buffer, &symbol, sizeof(symbol));
		memcpy(static_cast<uint8_t *>(buffer) + sizeof(symbol), "x\0\0",
		       4);
	} else if (!group && length == expected.size()) {
		memcpy(buffer, expected.data(), length);
	} else {
		return ADSERR_DEVICE_INVALIDDATA;
	}
	*bytesRead = length;
	return ADSERR_NOERR;
}

long AdsDevice::WriteReqEx(uint32_t, uint32_t, size_t length,
			   const void *buffer) const
{
	const auto data = static_cast<const uint8_t *>(buffer);
	written.assign(data, data + length);
	return ADSERR_NOERR;
}

int main()
{
	SymbolAccess access{ "", AmsNetId{}, 851 };
	symbol.entryLength = htole(uint32_t{ sizeof(symbol) + 4 });
	symbol.nameLength = htole(uint16_t{ 1 });
	int failures = 0;
	auto check = [&](uint32_t type, const std::string &value,
			 std::vector<uint8_t> bytes) {
		symbol.dataType = htole(type);
		symbol.size = htole(static_cast<uint32_t>(bytes.size()));
		expected = bytes;
		written.clear();
		if (access.Write("x", value) || written != expected) {
			std::cerr << "Wrong write for " << value << '\n';
			++failures;
		}
		std::ostringstream out;
		if (access.Read("x", out) || out.str() != value + "\n") {
			std::cerr << "Wrong read for " << value << '\n';
			++failures;
		}
	};
	check(0x10, "-128", { 0x80 });
	check(0x10, "127", { 0x7f });
	for (auto value : { "-129", "128" }) {
		written.clear();
		if (access.Write("x", value) != ADSERR_DEVICE_INVALIDDATA ||
		    !written.empty()) {
			std::cerr << "Accepted out-of-range SINT " << value
				  << '\n';
			++failures;
		}
	}
	check(0x14, "-9223372036854775808", { 0, 0, 0, 0, 0, 0, 0, 0x80 });
	check(0x14, "9223372036854775807",
	      { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x7f });
	return failures;
}
