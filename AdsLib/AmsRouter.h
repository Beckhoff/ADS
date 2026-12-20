// SPDX-License-Identifier: MIT
/**
   Copyright (c) 2015 - 2022 Beckhoff Automation GmbH & Co. KG
 */

#pragma once

#include "AmsConnection.h"
#include "GatewayConfig.h"
#include <list>

struct AmsRouter : Router {
	AmsRouter(AmsNetId netId = AmsNetId{});

	uint16_t OpenPort();
	long ClosePort(uint16_t port);
	long GetLocalAddress(uint16_t port, AmsAddr *pAddr);
	void SetLocalAddress(AmsNetId netId);
	long GetTimeout(uint16_t port, uint32_t &timeout);
	long SetTimeout(uint16_t port, uint32_t timeout);
	long AddNotification(AmsRequest &request, uint32_t *pNotification,
			     std::shared_ptr<Notification> notify);
	long DelNotification(uint16_t port, const AmsAddr *pAddr,
			     uint32_t hNotification);

	[[deprecated]]
	long AddRoute(AmsNetId ams, const IpV4 &ip);
	/**
	 * @param[in] gw plain ADS to port 48898 by default or Secure ADS to
	 *            port 8016, unless its host contains another port.
	 */
	long AddRoute(AmsNetId ams, const bhf::ads::GatewayConfig &gw);
	void DelRoute(const AmsNetId &ams);

	/**
	 * The connection of a route, alive while the caller holds it. Deleting
	 * the route meanwhile only drops the reference of the route, the last
	 * one closes the connection.
	 */
	std::shared_ptr<AmsConnection> GetConnection(const AmsNetId &ams);
	long AdsRequest(AmsRequest &request);

    private:
	AmsNetId localAddr;
	std::recursive_mutex mutex;
	std::condition_variable_any connection_attempt_events;
	std::map<AmsNetId, std::tuple<> > connection_attempts;
	std::list<std::shared_ptr<AmsConnection> > connections;

	struct Route {
		std::shared_ptr<AmsConnection> connection;

		/** how often AddRoute() was called, but not DelRoute(), yet */
		size_t count;
	};
	std::map<AmsNetId, Route> mapping;

	void
	AwaitConnectionAttempts(const AmsNetId &ams,
				std::unique_lock<std::recursive_mutex> &lock);
	/**
	 * Take a connection no route uses anymore out of connections. The
	 * caller drops it, after it released the mutex, because closing a
	 * connection waits for the peer.
	 */
	std::shared_ptr<AmsConnection>
	ReleaseIfLastConnection(const AmsConnection *conn);

	/**
	 * Route ams through conn, once more. Returns the connection ams used
	 * before, if no route uses that anymore, for the caller to drop it
	 * after it released the mutex.
	 */
	std::shared_ptr<AmsConnection>
	AddMapping(const AmsNetId &ams,
		   const std::shared_ptr<AmsConnection> &conn);

	std::array<AmsPort, NUM_PORTS_MAX> ports;
};
