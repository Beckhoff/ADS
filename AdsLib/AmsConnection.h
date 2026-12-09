// SPDX-License-Identifier: MIT
/**
   Copyright (c) 2015 - 2022 Beckhoff Automation GmbH & Co. KG
 */

#pragma once

#include "AmsPort.h"
#include "AmsSocket.h"
#include "GatewayConfig.h"
#include "Router.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <future>
#include <memory>
#include <thread>

using Timepoint = std::chrono::steady_clock::time_point;

struct AmsRequest {
	Frame frame;
	const AmsAddr &destAddr;
	uint16_t port;
	uint16_t cmdId;
	uint32_t bufferLength;
	void *buffer;
	uint32_t *bytesRead;
	Timepoint deadline;

	AmsRequest(const AmsAddr &ams, uint16_t __port, uint16_t __cmdId,
		   uint32_t __bufferLength = 0, void *__buffer = nullptr,
		   uint32_t *__bytesRead = nullptr, size_t payloadLength = 0)
		: frame(sizeof(AmsTcpHeader) + sizeof(AoEHeader) +
			payloadLength)
		, destAddr(ams)
		, port(__port)
		, cmdId(__cmdId)
		, bufferLength(__bufferLength)
		, buffer(__buffer)
		, bytesRead(__bytesRead)
	{
	}

	void SetDeadline(uint32_t tmms)
	{
		deadline = std::chrono::steady_clock::now();
		deadline += std::chrono::milliseconds(tmms);
	}
};

struct AmsResponse {
	std::atomic<AmsRequest *> request;
	std::atomic<uint32_t> invokeId;

	AmsResponse();
	void Notify(uint32_t error);
	void Release();

	// wait for response or timeout and return received errorCode or ADSERR_CLIENT_SYNCTIMEOUT
	uint32_t Wait();

    private:
	std::mutex mutex;
	std::condition_variable cv;
	// errorCode is only valid, when wasWritten == true
	uint32_t errorCode;
	bool wasWritten;
};

struct AmsConnection {
	/**
	 * @param[in] localNetId our AmsNetId, Secure ADS announces it to the
	 *            target. If not set, it is derived from our IP address.
	 */
	AmsConnection(Router &__router, const struct addrinfo *destination,
		      const bhf::ads::GatewayConfig &gw,
		      const AmsNetId &localNetId);
	~AmsConnection();

	SharedDispatcher
	CreateNotifyMapping(uint32_t hNotify,
			    std::shared_ptr<Notification> notification);
	long DeleteNotification(const AmsAddr &amsAddr, uint32_t hNotify,
				uint32_t tmms, uint16_t port);
	long AdsRequest(AmsRequest &request, uint32_t timeout);

	/**
     * Confirm if this AmsConnection is connected to one of the target addresses.
     * @param[in] targetAddresses pointer to a previously allocated list of
     *           "struct addrinfo" returned by getaddrinfo(3).
     * @return true, this connection can be used to reach one of the targetAddresses.
     */
	bool IsConnectedTo(const struct addrinfo *targetAddresses) const;

	/**
	 * Confirm if a route with these TLS settings can share this connection:
	 * plain ADS shares with plain ADS only. Secure ADS needs the same
	 * certificate, the same trust in the target and the same hostname.
	 * Credentials only matter while connecting, so a route without them
	 * shares a connection that had some. With credentials, they have to
	 * match, otherwise the target would never have seen them.
	 * @param[in] config validated TLS settings, see TlsSocket::Validate()
	 */
	bool Carries(const bhf::ads::TlsConfig &config) const;

    private:
	friend struct AmsRouter;
	Router &router;
	std::unique_ptr<AmsSocket> socket;
	/** AmsRouter keeps routes with different TLS settings apart */
	const bhf::ads::TlsConfig tls;
	std::thread receiver;
	// fulfilled when the receiver thread is done, see ~AmsConnection()
	std::promise<void> receiverExit;
	// true once nothing can be received anymore, e.g. the peer closed
	std::atomic<bool> closed;
	std::atomic<size_t> refCount;
	std::atomic<uint32_t> invokeId;
	std::atomic<bool> closing{ false };
	std::array<AmsResponse, Router::NUM_PORTS_MAX> queue;

	template <class T>
	void ReceiveFrame(AmsResponse *response, size_t length,
			  uint32_t aoeError) const;
	bool ReceiveNotification(const AoEHeader &header);
	void Receive(void *buffer, size_t bytesToRead,
		     const Timepoint &deadline) const;
	AmsResponse *Write(AmsRequest &request, const AmsAddr srcAddr);
	void Recv();
	void TryRecv();
	void FailPending();
	uint32_t GetInvokeId();
	AmsResponse *Reserve(AmsRequest *request, uint16_t port);
	AmsResponse *GetPending(uint32_t id, uint16_t port);

	std::map<VirtualConnection, SharedDispatcher> dispatcherList;
	std::recursive_mutex dispatcherListMutex;
	SharedDispatcher DispatcherListAdd(const VirtualConnection &connection);
	SharedDispatcher DispatcherListGet(const VirtualConnection &connection);

    public:
	const uint32_t ownIp;
};
