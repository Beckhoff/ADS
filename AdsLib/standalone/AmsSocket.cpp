// SPDX-License-Identifier: MIT
/**
   Copyright (c) Beckhoff Automation GmbH & Co. KG
 */

#include "AmsSocket.h"
#include "Log.h"

bool AmsSocket::Write(Frame &frame) const
{
	const AmsTcpHeader header{ static_cast<uint32_t>(frame.size()) };
	frame.prepend<AmsTcpHeader>(header);
	return frame.size() == write(frame);
}

AoEHeader AmsSocket::ReadHeader() const
{
	AmsTcpHeader amsTcpHeader;
	AoEHeader aoeHeader;
	for (;;) {
		Read(&amsTcpHeader, sizeof(amsTcpHeader));
		size_t bytesLeft = amsTcpHeader.length();
		if (sizeof(aoeHeader) > bytesLeft) {
			LOG_WARN("Frame to short to be AoE");
			Skip(bytesLeft);
			continue;
		}

		Read(&aoeHeader, sizeof(aoeHeader));
		bytesLeft -= sizeof(aoeHeader);
		if (aoeHeader.length() == bytesLeft) {
			return aoeHeader;
		}
		LOG_WARN("AoE length " << std::dec << aoeHeader.length()
				       << " doesn't match the frame: "
				       << std::dec << bytesLeft);
		Skip(bytesLeft);
	}
}

void AmsSocket::Read(void *const buffer, size_t length,
		     timeval *const timeout) const
{
	auto pos = reinterpret_cast<uint8_t *>(buffer);
	while (length) {
		const size_t bytesRead = ReadSome(pos, length, timeout);
		length -= bytesRead;
		pos += bytesRead;
	}
}

void AmsSocket::Skip(size_t length) const
{
	uint8_t buffer[1024];
	while (length > sizeof(buffer)) {
		Read(buffer, sizeof(buffer));
		length -= sizeof(buffer);
	}
	Read(buffer, length);
}

void AmsSocket::Shutdown()
{
	TcpSocket::Shutdown();
}

void AmsSocket::ShutdownWrite()
{
	TcpSocket::ShutdownWrite();
}

size_t AmsSocket::ReadSome(uint8_t *const buffer, const size_t maxBytes,
			   timeval *const timeout) const
{
	return read(buffer, maxBytes, timeout);
}
