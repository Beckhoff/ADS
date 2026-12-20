// SPDX-License-Identifier: MIT
/**
   Copyright (c) 2015 - 2022 Beckhoff Automation GmbH & Co. KG
 */

#include "AmsRouter.h"
#include "Log.h"
#if defined(BHF_ADS_TLS)
#include "TlsSocket.h"
#endif

#include <algorithm>

AmsRouter::AmsRouter(AmsNetId netId)
	: localAddr(netId)
{
}

long AmsRouter::AddRoute(AmsNetId ams, const IpV4 &ip)
{
	/**
     * We keep this madness only for backwards compatibility, to give
     * downstream projects time to migrate to the much saner interface.
     */
	struct in_addr addr;
	static_assert(sizeof(addr) == sizeof(ip),
		      "Oops sizeof(IpV4) doesn't match sizeof(in_addr)");
	memcpy(&addr, &ip.value, sizeof(addr));
	return AddRoute(ams, bhf::ads::GatewayConfig{ inet_ntoa(addr) });
}

long AmsRouter::AddRoute(AmsNetId ams, const bhf::ads::GatewayConfig &gw)
{
	const bool secure = bhf::ads::TlsConfig::Mode::NONE != gw.tls.mode;
#if defined(BHF_ADS_TLS)
	/** invalid settings fail, even if a connection exists already */
	if (secure) {
		TlsSocket::Validate(gw.tls);
	}
#endif
	/**
        DNS lookups are pretty time consuming, we shouldn't do them
        with a looked mutex! So instead we do the lookup first and
        use the results, later.
     */
	auto hostAddresses = bhf::ads::GetListOfAddresses(
		gw.host, secure ? "8016" : "48898");

	/** declared first, so it is dropped after we released the mutex */
	std::shared_ptr<AmsConnection> unused;
	std::unique_lock<std::recursive_mutex> lock(mutex);

	AwaitConnectionAttempts(ams, lock);

	const auto route = mapping.find(ams);
	if (route != mapping.end()) {
		const auto &conn = route->second.connection;
		if (!conn->Carries(gw.tls) ||
		    !conn->IsConnectedTo(hostAddresses.get())) {
			/**
			   There is already a route for this AmsNetId, but with
			   a different IP or TLS settings. The old route has to be
			   deleted, first!
			 */
			return ROUTERERR_PORTALREADYINUSE;
		}
		if (!conn->closed) {
			++route->second.count;
			return 0;
		}
		/** the peer closed it, this route gets a new connection */
	}

	/**
	 * Plain and Secure ADS connections to one host exist side by side.
	 * Other routes stay on a connection the peer closed, until they are
	 * added again, too.
	 */
	for (const auto &conn : connections) {
		if (!conn->closed &&
		    (secure ==
		     (bhf::ads::TlsConfig::Mode::NONE != conn->tls.mode)) &&
		    conn->IsConnectedTo(hostAddresses.get())) {
			/**
			 * Our trust in the target and its trust in us were
			 * established with the TLS settings of the connection.
			 * Different ones would go unchecked.
			 */
			if (!conn->Carries(gw.tls)) {
				LOG_ERROR(
					"Secure ADS connection to "
					<< gw.host
					<< " exists with different TLS settings");
				return ROUTERERR_PORTALREADYINUSE;
			}
			unused = AddMapping(ams, conn);
			return 0;
		}
	}

	connection_attempts[ams] = {};
	const auto localNetId = localAddr;
	lock.unlock();

	try {
		auto conn = std::make_shared<AmsConnection>(
			*this, hostAddresses.get(), gw, localNetId);
		lock.lock();
		connection_attempts.erase(ams);
		connection_attempt_events.notify_all();

		connections.push_back(conn);
		/** in case no local AmsNetId was set previously, we derive one */
		if (!localAddr) {
			localAddr = AmsNetId{ conn->ownIp };
		}
		unused = AddMapping(ams, conn);
		return !conn->ownIp;
	} catch (...) {
		if (!lock.owns_lock()) {
			lock.lock();
		}
		connection_attempts.erase(ams);
		connection_attempt_events.notify_all();
		throw;
	}
}

void AmsRouter::DelRoute(const AmsNetId &ams)
{
	/** declared first, so it is dropped after we released the mutex */
	std::shared_ptr<AmsConnection> unused;
	std::unique_lock<std::recursive_mutex> lock(mutex);

	AwaitConnectionAttempts(ams, lock);

	auto route = mapping.find(ams);
	if ((route != mapping.end()) && !--route->second.count) {
		const auto conn = route->second.connection.get();
		mapping.erase(route);
		unused = ReleaseIfLastConnection(conn);
	}
}

std::shared_ptr<AmsConnection>
AmsRouter::ReleaseIfLastConnection(const AmsConnection *const conn)
{
	std::shared_ptr<AmsConnection> released;
	if (conn) {
		for (const auto &r : mapping) {
			if (r.second.connection.get() == conn) {
				return released;
			}
		}
		for (auto it = connections.begin(); it != connections.end();
		     ++it) {
			if (conn == it->get()) {
				released = std::move(*it);
				connections.erase(it);
				return released;
			}
		}
	}
	return released;
}

std::shared_ptr<AmsConnection>
AmsRouter::AddMapping(const AmsNetId &ams,
		      const std::shared_ptr<AmsConnection> &conn)
{
	auto &route = mapping[ams];
	const auto previous = route.connection;
	route.connection = conn;
	++route.count;
	return ReleaseIfLastConnection(previous.get());
}

uint16_t AmsRouter::OpenPort()
{
	std::lock_guard<std::recursive_mutex> lock(mutex);

	for (uint16_t i = 0; i < NUM_PORTS_MAX; ++i) {
		if (!ports[i].IsOpen()) {
			return ports[i].Open(PORT_BASE + i);
		}
	}
	return 0;
}

long AmsRouter::ClosePort(uint16_t port)
{
	std::lock_guard<std::recursive_mutex> lock(mutex);
	if ((port < PORT_BASE) || (port >= PORT_BASE + NUM_PORTS_MAX) ||
	    !ports[port - PORT_BASE].IsOpen()) {
		return ADSERR_CLIENT_PORTNOTOPEN;
	}
	ports[port - PORT_BASE].Close();
	return 0;
}

long AmsRouter::GetLocalAddress(uint16_t port, AmsAddr *pAddr)
{
	std::lock_guard<std::recursive_mutex> lock(mutex);
	if ((port < PORT_BASE) || (port >= PORT_BASE + NUM_PORTS_MAX)) {
		return ADSERR_CLIENT_PORTNOTOPEN;
	}

	if (ports[port - PORT_BASE].IsOpen()) {
		memcpy(&pAddr->netId, &localAddr, sizeof(localAddr));
		pAddr->port = port;
		return 0;
	}
	return ADSERR_CLIENT_PORTNOTOPEN;
}

void AmsRouter::SetLocalAddress(AmsNetId netId)
{
	std::lock_guard<std::recursive_mutex> lock(mutex);
	localAddr = netId;
}

long AmsRouter::GetTimeout(uint16_t port, uint32_t &timeout)
{
	std::lock_guard<std::recursive_mutex> lock(mutex);
	if ((port < PORT_BASE) || (port >= PORT_BASE + NUM_PORTS_MAX)) {
		return ADSERR_CLIENT_PORTNOTOPEN;
	}

	timeout = ports[port - PORT_BASE].tmms;
	return 0;
}

long AmsRouter::SetTimeout(uint16_t port, uint32_t timeout)
{
	std::lock_guard<std::recursive_mutex> lock(mutex);
	if ((port < PORT_BASE) || (port >= PORT_BASE + NUM_PORTS_MAX)) {
		return ADSERR_CLIENT_PORTNOTOPEN;
	}

	ports[port - PORT_BASE].tmms = timeout;
	return 0;
}

std::shared_ptr<AmsConnection> AmsRouter::GetConnection(const AmsNetId &ams)
{
	std::lock_guard<std::recursive_mutex> lock(mutex);
	const auto it = mapping.find(ams);
	if (it != mapping.end()) {
		return it->second.connection;
	}
	return {};
}

long AmsRouter::AdsRequest(AmsRequest &request)
{
	if (request.bytesRead) {
		*request.bytesRead = 0;
	}

	const auto ads = GetConnection(request.destAddr.netId);
	if (!ads) {
		return GLOBALERR_MISSING_ROUTE;
	}
	return ads->AdsRequest(request,
			       ports[request.port - Router::PORT_BASE].tmms);
}

long AmsRouter::AddNotification(AmsRequest &request, uint32_t *pNotification,
				std::shared_ptr<Notification> notify)
{
	if (request.bytesRead) {
		*request.bytesRead = 0;
	}

	const auto ads = GetConnection(request.destAddr.netId);
	if (!ads) {
		return GLOBALERR_MISSING_ROUTE;
	}

	auto &port = ports[request.port - Router::PORT_BASE];
	const long status = ads->AdsRequest(request, port.tmms);
	if (!status) {
		*pNotification = bhf::ads::letoh<uint32_t>(request.buffer);
		auto dispatcher =
			ads->CreateNotifyMapping(*pNotification, notify);
		port.AddNotification(request.destAddr, *pNotification,
				     dispatcher);
	}
	return status;
}

long AmsRouter::DelNotification(uint16_t port, const AmsAddr *pAddr,
				uint32_t hNotification)
{
	auto &p = ports[port - Router::PORT_BASE];
	return p.DelNotification(*pAddr, hNotification);
}

void AmsRouter::AwaitConnectionAttempts(
	const AmsNetId &ams, std::unique_lock<std::recursive_mutex> &lock)
{
	connection_attempt_events.wait(lock, [&]() {
		return connection_attempts.find(ams) ==
		       connection_attempts.end();
	});
}
