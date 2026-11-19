// SPDX-License-Identifier: MIT
/**
   Copyright (c) Beckhoff Automation GmbH & Co. KG
 */

#pragma once

#include "AmsHeader.h"
#include "Sockets.h"

/**
 * Carries the AMS frames of an AmsConnection over TCP. Plain ADS puts an
 * AMS/TCP header in front of each frame, Secure ADS doesn't. Everything
 * Secure ADS does differently is virtual.
 */
struct AmsSocket : TcpSocket {
	using TcpSocket::TcpSocket;
	virtual ~AmsSocket() = default;

	/**
	 * Send a frame, which starts with its AoEHeader.
	 * @return true, if all of it was sent
	 */
	virtual bool Write(Frame &frame) const;

	/**
	 * Read the AoEHeader of the next frame, AoEHeader::length() bytes of
	 * data follow it. Frames, which contradict their AMS/TCP header, are
	 * skipped.
	 */
	virtual AoEHeader ReadHeader() const;

	/**
	 * Read exactly length bytes.
	 * @throw Socket::TimeoutEx if timeout elapsed while waiting for data
	 */
	void Read(void *buffer, size_t length,
		  timeval *timeout = nullptr) const;

	/** Read length bytes and drop them */
	void Skip(size_t length) const;

	/** Wake up whoever waits in ReadHeader() or Read() */
	virtual void Shutdown();

	/** Stop sending, but keep receiving, until the peer closes, too */
	virtual void ShutdownWrite();

    protected:
	/** Read up to maxBytes, like Socket::read() */
	virtual size_t ReadSome(uint8_t *buffer, size_t maxBytes,
				timeval *timeout) const;
};
