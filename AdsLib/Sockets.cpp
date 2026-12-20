// SPDX-License-Identifier: MIT
/**
   Copyright (c) 2015 - 2022 Beckhoff Automation GmbH & Co. KG
 */

#include "Sockets.h"
#include "Log.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <exception>
#include <limits>
#include <sstream>
#include <system_error>

namespace bhf
{
namespace ads
{
/**
 * Splits the provided host string into host and port. If no port was found
 * in the host string, port is returned untouched acting as a default value.
 */
static void ParseHostAndPort(std::string &host, std::string &port)
{
	if (host.empty()) {
		return;
	}
	auto split = host.find_last_of(":");

	if (host.find_first_of(":") != split) {
		// more than one colon -> IPv6
		const auto closingBracket = host.find_last_of("]");
		if (closingBracket > split) {
			// IPv6 without port
			split = host.npos;
		}
	}
	if (split != host.npos) {
		port = host.substr(split + 1);
		host.resize(split);
	}
	// remove brackets
	if (*host.crbegin() == ']') {
		host.pop_back();
	}
	if (*host.begin() == '[') {
		host.erase(host.begin());
	}
}

AddressList GetListOfAddresses(const std::string &hostPort,
			       const std::string &defaultPort)
{
	auto host = std::string(hostPort);
	auto service = std::string(defaultPort);
	ParseHostAndPort(host, service);

	InitSocketLibrary();
	struct addrinfo *results;
	if (getaddrinfo(host.c_str(), service.c_str(), nullptr, &results)) {
		throw std::runtime_error("Invalid or unknown host: " + host);
	}
	return AddressList{ results,
			    [](struct addrinfo *p) { freeaddrinfo(p); } };
}
}
}

static const struct addrinfo addrinfo = []() {
	struct addrinfo a;
	memset(&a, 0, sizeof(a));
	a.ai_family = AF_INET;
	a.ai_socktype = SOCK_STREAM;
	a.ai_protocol = IPPROTO_TCP;
	return a;
}();

uint32_t getIpv4(const std::string &addr)
{
	struct addrinfo *res;

	InitSocketLibrary();
	const auto status = getaddrinfo(addr.c_str(), nullptr, &addrinfo, &res);
	if (status) {
		throw std::runtime_error(
			"Invalid IPv4 address or unknown hostname: " + addr);
	}

	const auto value =
		((struct sockaddr_in *)res->ai_addr)->sin_addr.s_addr;
	freeaddrinfo(res);
	WSACleanup();
	return ntohl(value);
}

IpV4::IpV4(const std::string &addr)
	: value(getIpv4(addr))
{
}

IpV4::IpV4(uint32_t __val)
	: value(__val)
{
}

bool IpV4::operator<(const IpV4 &ref) const
{
	return value < ref.value;
}

bool IpV4::operator==(const IpV4 &ref) const
{
	return value == ref.value;
}

using Deadline = std::chrono::steady_clock::time_point;

/**
 * Wait for a non-blocking connect() to finish. Usually that makes the socket
 * writable, only Windows reports a failed connect() in the exception set.
 * @return 0 when connected, otherwise the error that made connect() fail
 */
static int AwaitConnect(const SOCKET sock, const Deadline &deadline)
{
	for (;;) {
		const auto remaining =
			deadline - std::chrono::steady_clock::now();
		if (remaining <= Deadline::duration::zero()) {
			return WSAETIMEDOUT;
		}
		const auto usec =
			std::chrono::duration_cast<std::chrono::microseconds>(
				remaining)
				.count();
		timeval timeout;
		timeout.tv_sec =
			static_cast<decltype(timeout.tv_sec)>(usec / 1000000);
		timeout.tv_usec =
			static_cast<decltype(timeout.tv_usec)>(usec % 1000000);

		fd_set writeSockets;
		FD_ZERO(&writeSockets);
		FD_SET(sock, &writeSockets);
		fd_set exceptSockets;
		FD_ZERO(&exceptSockets);
		FD_SET(sock, &exceptSockets);

		const int state = NATIVE_SELECT(sock + 1, nullptr,
						&writeSockets, &exceptSockets,
						&timeout);
		if (state > 0) {
			int error = 0;
			socklen_t length = sizeof(error);
			if (getsockopt(sock, SOL_SOCKET, SO_ERROR,
				       reinterpret_cast<char *>(&error),
				       &length)) {
				return WSAGetLastError();
			}
			return error;
		}

		/**
		 * We only give up once the deadline passed. A select() that
		 * timed out early or was interrupted by a signal has to wait
		 * for the rest.
		 */
		if ((state < 0) && (EINTR != WSAGetLastError())) {
			return WSAGetLastError();
		}
	}
}

/**
 * Like connect(), but gives up once the deadline passed. For that the
 * socket is non-blocking until the connection is established. Everything
 * else in here relies on a blocking socket, so we switch back afterwards.
 * @return 0 on success, otherwise SOCKET_ERROR with WSAGetLastError() set
 */
static int ConnectWithDeadline(const SOCKET sock,
			       const struct addrinfo &address,
			       const Deadline &deadline)
{
	if (SetNonBlocking(sock, true)) {
		return SOCKET_ERROR;
	}

	int error = 0;
	if (::connect(sock, address.ai_addr, address.ai_addrlen)) {
		error = WSAGetLastError();
		if (CONNECTION_IN_PROGRESS == error) {
			error = AwaitConnect(sock, deadline);
		}
	}

	if (SetNonBlocking(sock, false) && !error) {
		error = WSAGetLastError();
	}
	if (error) {
		WSASetLastError(error);
		return SOCKET_ERROR;
	}
	return 0;
}

Socket::Socket(const struct addrinfo *const host, const int type,
	       const uint32_t connectTmms)
	: m_WSAInitialized(!InitSocketLibrary())
	, m_DestAddr(SOCK_DGRAM == type ?
			     reinterpret_cast<const struct sockaddr *>(
				     &m_SockAddress) :
			     nullptr)
	, m_DestAddrLen(0)
{
	const auto deadline = std::chrono::steady_clock::now() +
			      std::chrono::milliseconds(connectTmms);
	for (auto rp = host; rp; rp = rp->ai_next) {
		m_Socket = socket(rp->ai_family, type, 0);
		if (INVALID_SOCKET == m_Socket) {
			continue;
		}
		if (SOCK_STREAM == type) {
			if (ConnectWithDeadline(m_Socket, *rp, deadline)) {
				LOG_WARN("Socket(): connect failed");
				closesocket(m_Socket);
				m_Socket = INVALID_SOCKET;
				/**
				 * The timeout covers all addresses together,
				 * there is no time left to try the others.
				 */
				if (std::chrono::steady_clock::now() >=
				    deadline) {
					LOG_ERROR(
						"Socket(): connect timed out after "
						<< std::dec << connectTmms
						<< "ms");
					throw TimeoutEx("connect() timeout");
				}
				continue;
			}
		} else { /*if (SOCK_DGRAM == type)*/
#if defined(_WIN32) || defined(__CYGWIN__)
			// MSVC on Windows is the only platform using different types for connect() and ai_addrlen ...
			m_DestAddrLen = static_cast<decltype(m_DestAddrLen)>(
				rp->ai_addrlen);
#else
			m_DestAddrLen = rp->ai_addrlen;
#endif
		}
		memcpy(&m_SockAddress, rp->ai_addr,
		       std::min<size_t>(sizeof(m_SockAddress), rp->ai_addrlen));
		return;
	}
	LOG_ERROR("Unable to create socket");
	throw std::system_error(WSAGetLastError(), std::system_category());
}

Socket::~Socket()
{
	Shutdown();
	closesocket(m_Socket);

	if (m_WSAInitialized) {
		WSACleanup();
	}
}

void Socket::Shutdown()
{
	shutdown(m_Socket, SHUT_RDWR);
}

void Socket::ShutdownWrite()
{
	shutdown(m_Socket, SHUT_WR);
}

size_t Socket::read(uint8_t *buffer, size_t maxBytes, timeval *timeout) const
{
	if (!Select(timeout)) {
		return 0;
	}

	const auto msvcMaxBytes = static_cast<int>(
		std::min<size_t>(std::numeric_limits<int>::max(), maxBytes));
	const int bytesRead = recv(m_Socket, reinterpret_cast<char *>(buffer),
				   msvcMaxBytes, 0);
	if (bytesRead > 0) {
		return bytesRead;
	}
	const auto lastError = WSAGetLastError();
	if ((0 == bytesRead) || (lastError == CONNECTION_CLOSED) ||
	    (lastError == CONNECTION_ABORTED)) {
		throw std::runtime_error("connection closed by remote");
	}
	/** the connection is fine, there was just nothing to read */
	if ((lastError == WSAEINTR) || (lastError == WSAEWOULDBLOCK)) {
		return 0;
	}
	/**
	 * Any other error, like a reset by the peer, ends the connection, too.
	 * Our callers would only try again, and Windows reports a reset again
	 * on every try.
	 */
	throw std::system_error(lastError, std::system_category(),
				"read frame failed");
}

Frame &Socket::read(Frame &frame, timeval *timeout) const
{
	const size_t bytesRead =
		read(frame.rawData(), frame.capacity(), timeout);
	if (bytesRead) {
		return frame.limit(bytesRead);
	}
	return frame.clear();
}

bool Socket::Select(timeval *timeout) const
{
	/* prepare socket set for select() */
	fd_set readSockets;
	FD_ZERO(&readSockets);
	FD_SET(m_Socket, &readSockets);

	/* wait for receive data */
	const int state = NATIVE_SELECT(m_Socket + 1, &readSockets, nullptr,
					nullptr, timeout);
	if (0 == state) {
		LOG_ERROR("select() timeout");
		throw TimeoutEx("select() timeout");
	}

	const auto lastError = WSAGetLastError();
	if (lastError == WSAENOTSOCK) {
		throw std::runtime_error("connection closed");
	}

	/* and check if socket was correct */
	if ((1 != state) || (!FD_ISSET(m_Socket, &readSockets))) {
		LOG_ERROR(
			"something strange happen while waiting for socket in state: "
			<< state
			<< " with error: " << std::strerror(lastError));
		return false;
	}
	return true;
}

size_t Socket::write(const Frame &frame) const
{
	if (frame.size() > std::numeric_limits<int>::max()) {
		LOG_ERROR("frame length: "
			  << frame.size()
			  << " exceeds maximum length for sockets");
		return 0;
	}

	const int bufferLength = static_cast<int>(frame.size());
	const char *const buffer = reinterpret_cast<const char *>(frame.data());
	const int status = sendto(m_Socket, buffer, bufferLength, MSG_NOSIGNAL,
				  m_DestAddr, m_DestAddrLen);

	if (SOCKET_ERROR == status) {
		LOG_ERROR("write frame failed with error: "
			  << std::strerror(WSAGetLastError()));
		return 0;
	}
	return status;
}

TcpSocket::TcpSocket(const struct addrinfo *const host,
		     const uint32_t connectTmms)
	: Socket(host, SOCK_STREAM, connectTmms)
{
	// AdsDll.lib seems to use TCP_NODELAY, we use it to be compatible
	const int enable = 0;
	if (setsockopt(m_Socket, IPPROTO_TCP, TCP_NODELAY,
		       (const char *)&enable, sizeof(enable))) {
		LOG_WARN("Enabling TCP_NODELAY failed");
	}
}

uint32_t TcpSocket::Connect() const
{
	struct sockaddr_storage source;
	socklen_t len = sizeof(source);

	if (getsockname(m_Socket, reinterpret_cast<sockaddr *>(&source),
			&len)) {
		LOG_ERROR("Read local tcp/ip address failed");
		throw std::runtime_error("Read local tcp/ip address failed");
	}

	switch (source.ss_family) {
	case AF_INET:
		return ntohl(reinterpret_cast<sockaddr_in *>(&source)
				     ->sin_addr.s_addr);

	case AF_INET6:
		return 0xffffffff;

	default:
		return 0;
	}
}

bool TcpSocket::IsConnectedTo(const struct addrinfo *const targetAddresses) const
{
	for (auto rp = targetAddresses; rp; rp = rp->ai_next) {
		if (m_SockAddress.ss_family == rp->ai_family) {
			if (!memcmp(&m_SockAddress, rp->ai_addr,
				    std::min<size_t>(sizeof(m_SockAddress),
						     rp->ai_addrlen))) {
				return true;
			}
		}
	}
	return false;
}

UdpSocket::UdpSocket(const struct addrinfo *const host)
	: Socket(host, SOCK_DGRAM)
{
}
