// SPDX-License-Identifier: MIT
/**
   Copyright (c) Beckhoff Automation GmbH & Co. KG
 */

#include "AmsConnection.h"
#include "Log.h"
#if defined(BHF_ADS_TLS)
#include "TlsSocket.h"
#endif

#include <stdexcept>

AmsResponse::AmsResponse()
	: request(nullptr)
	, wasWritten(false)
{
}

void AmsResponse::Notify(const uint32_t error)
{
	std::unique_lock<std::mutex> lock(mutex);
	errorCode = error;
	wasWritten = true;
	cv.notify_all();
}

uint32_t AmsResponse::Wait()
{
	std::unique_lock<std::mutex> lock(mutex);

	cv.wait_until(lock, request.load()->deadline,
		      [&]() { return !invokeId.load(); });

	if (invokeId.exchange(0)) {
		/* invokeId wasn't consumed -> AmsConnection::recv() didn't got a valid response until now */
		return ADSERR_CLIENT_SYNCTIMEOUT;
	}

	/* AmsConnection::recv() is currently processing a response and using the user supplied buffer, we need to wait until that finished */
	cv.wait(lock, [&]() { return wasWritten; });
	return errorCode;
}

SharedDispatcher
AmsConnection::DispatcherListAdd(const VirtualConnection &connection)
{
	const auto dispatcher = DispatcherListGet(connection);
	if (dispatcher) {
		return dispatcher;
	}
	std::lock_guard<std::recursive_mutex> lock(dispatcherListMutex);
	return dispatcherList
		.emplace(connection,
			 std::make_shared<NotificationDispatcher>(std::bind(
				 &AmsConnection::DeleteNotification, this,
				 connection.second, std::placeholders::_1,
				 std::placeholders::_2, connection.first)))
		.first->second;
}

SharedDispatcher
AmsConnection::DispatcherListGet(const VirtualConnection &connection)
{
	std::lock_guard<std::recursive_mutex> lock(dispatcherListMutex);

	const auto it = dispatcherList.find(connection);
	if (it != dispatcherList.end()) {
		return it->second;
	}
	return {};
}

static AmsSocket *ConnectTo(const struct addrinfo *const destination,
			    const bhf::ads::GatewayConfig &gw,
			    const AmsNetId &localNetId)
{
	if (bhf::ads::TlsConfig::Mode::NONE == gw.tls.mode) {
		return new AmsSocket{ destination, gw.connectTmms };
	}
#if defined(BHF_ADS_TLS)
	TlsSocket::Validate(gw.tls);
	return new TlsSocket{ destination, gw.connectTmms, gw.tls, localNetId };
#else
	(void)localNetId;
	throw std::runtime_error("AdsLib was built without Secure ADS");
#endif
}

AmsConnection::AmsConnection(Router &__router,
			     const struct addrinfo *const destination,
			     const bhf::ads::GatewayConfig &gw,
			     const AmsNetId &localNetId)
	: router(__router)
	, socket(ConnectTo(destination, gw, localNetId))
	, tls(gw.tls)
	, closed(false)
	, refCount(0)
	, invokeId(0)
	, ownIp(socket->Connect())
{
	receiver = std::thread(&AmsConnection::TryRecv, this);
}

AmsConnection::~AmsConnection()
{
	/**
	 * Tell the peer we are done and give it a moment to close its side,
	 * before we return. A TwinCAT router keeps treating this connection as
	 * alive until its receiver thread has seen our FIN, and during that time
	 * it rejects a new connection from our address. A process that exits
	 * right after us and is followed by the next one (think of consecutive
	 * adstool calls in a script) would otherwise race against that.
	 */
	static const auto PEER_CLOSE_TIMEOUT = std::chrono::milliseconds(1000);

	closing = true;
	socket->ShutdownWrite();
	if (receiverExit.get_future().wait_for(PEER_CLOSE_TIMEOUT) !=
	    std::future_status::ready) {
		LOG_WARN("Peer didn't close the connection within "
			 << std::dec << PEER_CLOSE_TIMEOUT.count()
			 << " ms, closing anyway");
		socket->Shutdown();
	}
	receiver.join();

	/**
	 * Ports keep our dispatchers to delete their notifications later, but
	 * we won't be there to do it. Waits for an Erase() that is asking us
	 * right now, which fails fast, as the receiver is gone.
	 */
	std::lock_guard<std::recursive_mutex> lock(dispatcherListMutex);
	for (const auto &dispatcher : dispatcherList) {
		dispatcher.second->Detach();
	}
}

SharedDispatcher
AmsConnection::CreateNotifyMapping(uint32_t hNotify,
				   std::shared_ptr<Notification> notification)
{
	auto dispatcher = DispatcherListAdd(notification->connection);
	notification->hNotify(hNotify);
	dispatcher->Emplace(hNotify, notification);
	return dispatcher;
}

long AmsConnection::DeleteNotification(const AmsAddr &amsAddr, uint32_t hNotify,
				       uint32_t tmms, uint16_t port)
{
	AmsRequest request{ amsAddr,
			    port,
			    AoEHeader::DEL_DEVICE_NOTIFICATION,
			    0,
			    nullptr,
			    nullptr,
			    sizeof(hNotify) };
	request.frame.prepend(bhf::ads::htole(hNotify));
	return AdsRequest(request, tmms);
}

bool AmsConnection::IsConnectedTo(const struct addrinfo *targetAddresses) const
{
	return socket->IsConnectedTo(targetAddresses);
}

bool AmsConnection::Carries(const bhf::ads::TlsConfig &config) const
{
	using Mode = bhf::ads::TlsConfig::Mode;
	if ((tls.mode != config.mode) || (Mode::NONE == tls.mode)) {
		return tls.mode == config.mode;
	}
	if ((tls.certFile != config.certFile) ||
	    (tls.hostname != config.hostname)) {
		return false;
	}
	if (Mode::SHARED_CA == tls.mode) {
		return tls.caFile == config.caFile;
	}
#if defined(BHF_ADS_TLS)
	/** both are validated, so they are hex, but maybe written apart */
	if (bhf::ads::ParseHex(tls.fingerprint) !=
	    bhf::ads::ParseHex(config.fingerprint)) {
		return false;
	}
	return config.username.empty() || ((tls.username == config.username) &&
					   (tls.password == config.password));
#else
	return false;
#endif
}

AmsResponse *AmsConnection::Write(AmsRequest &request, const AmsAddr srcAddr)
{
	const AoEHeader aoeHeader{ request.destAddr.netId,
				   request.destAddr.port,
				   srcAddr.netId,
				   srcAddr.port,
				   request.cmdId,
				   static_cast<uint32_t>(request.frame.size()),
				   GetInvokeId() };
	request.frame.prepend<AoEHeader>(aoeHeader);

	auto response = Reserve(&request, srcAddr.port);

	if (!response) {
		return nullptr;
	}

	response->invokeId.store(aoeHeader.invokeId());
	if (closed) {
		/**
		 * Nobody will receive a response anymore. FailPending() either
		 * took our invokeId already and notifies us, or it ran before
		 * we published it and we have to give up ourselves.
		 */
		if (response->invokeId.exchange(0)) {
			response->Release();
			return nullptr;
		}
		return response;
	}
	if (!socket->Write(request.frame)) {
		response->Release();
		return nullptr;
	}
	return response;
}

long AmsConnection::AdsRequest(AmsRequest &request, const uint32_t timeout)
{
	AmsAddr srcAddr;
	const auto status = router.GetLocalAddress(request.port, &srcAddr);
	if (status) {
		return status;
	}
	request.SetDeadline(timeout);
	AmsResponse *response = Write(request, srcAddr);
	if (response) {
		const auto errorCode = response->Wait();

		response->Release();
		return errorCode;
	}
	return closed ? GLOBALERR_TCP_SEND : -1;
}

uint32_t AmsConnection::GetInvokeId()
{
	uint32_t result;
	do {
		result = invokeId.fetch_add(1);
	} while (!result);
	return result;
}

AmsResponse *AmsConnection::GetPending(const uint32_t id, const uint16_t port)
{
	const uint16_t portIndex = port - Router::PORT_BASE;
	if (portIndex >= Router::NUM_PORTS_MAX) {
		LOG_WARN("Port 0x" << std::hex << port << " is out of range");
		return nullptr;
	}

	auto currentId = id;
	if (queue[portIndex].invokeId.compare_exchange_strong(currentId, 0)) {
		return &queue[portIndex];
	}
	LOG_WARN("InvokeId mismatch: waiting for 0x" << std::hex << currentId
						     << " received 0x" << id);
	return nullptr;
}

AmsResponse *AmsConnection::Reserve(AmsRequest *request, const uint16_t port)
{
	AmsRequest *isFree = nullptr;
	if (!queue[port - Router::PORT_BASE].request.compare_exchange_strong(
		    isFree, request)) {
		LOG_WARN("Port: " << port << " already in use as " << isFree);
		return nullptr;
	}
	return &queue[port - Router::PORT_BASE];
}

void AmsResponse::Release()
{
	wasWritten = false;
	/** AmsConnection::Write() releases us when the send came up short,
	 * and then the invokeId is still the one we published. Leaving it
	 * behind lets GetPending() hand this slot out again, with a request
	 * pointer we just cleared.
	 */
	invokeId.store(0);
	request.store(nullptr);
}

void AmsConnection::Receive(void *buffer, size_t bytesToRead,
			    const Timepoint &deadline) const
{
	const auto now = std::chrono::steady_clock::now();
	const auto usec = std::chrono::duration_cast<std::chrono::microseconds>(
				  deadline - now)
				  .count();
	if (usec <= 0) {
		throw Socket::TimeoutEx("deadline reached already!!!");
	}

	timeval timeout{ (long)(usec / 1000000), (int)(usec % 1000000) };
	socket->Read(buffer, bytesToRead, &timeout);
}

template <class T>
void AmsConnection::ReceiveFrame(AmsResponse *const response, size_t bytesLeft,
				 uint32_t aoeError) const
{
	AmsRequest *const request = response->request.load();
	const auto responseId = response->invokeId.load();
	T header;

	if (aoeError) {
		response->Notify(aoeError);
		socket->Skip(bytesLeft);
		return;
	}

	if (bytesLeft < sizeof(header)) {
		LOG_WARN("Frame too short: " << std::dec << bytesLeft << '<'
					     << sizeof(header));
		response->Notify(ADSERR_DEVICE_INVALIDSIZE);
		socket->Skip(bytesLeft);
		return;
	}

	if (bytesLeft > sizeof(header) + request->bufferLength) {
		LOG_WARN("Frame too long: "
			 << std::dec << bytesLeft << '>'
			 << sizeof(header) + request->bufferLength);
		response->Notify(ADSERR_DEVICE_INVALIDSIZE);
		socket->Skip(bytesLeft);
		return;
	}

	try {
		Receive(&header, sizeof(header), request->deadline);
		bytesLeft -= sizeof(header);
		Receive(request->buffer, bytesLeft, request->deadline);

		if (request->bytesRead) {
			// We already checked bytesLeft <= request->bufferLength
			const auto v = static_cast<std::remove_pointer<decltype(
				AmsRequest::bytesRead)>::type>(bytesLeft);
			*(request->bytesRead) = v;
		}
		response->Notify(header.result());
	} catch (const Socket::TimeoutEx &) {
		LOG_WARN("InvokeId of response: " << std::dec << responseId
						  << " timed out");
		response->Notify(ADSERR_CLIENT_SYNCTIMEOUT);
		socket->Skip(bytesLeft);
	} catch (...) {
		/**
		 * The receiver ends with this, but FailPending() can't fail this
		 * response anymore: GetPending() took it already, so its request
		 * would wait for us forever.
		 */
		response->Notify(GLOBALERR_TCP_SEND);
		throw;
	}
}

bool AmsConnection::ReceiveNotification(const AoEHeader &header)
{
	const auto dispatcher = DispatcherListGet(
		VirtualConnection{ header.targetPort(), header.sourceAms() });
	if (!dispatcher) {
		socket->Skip(header.length());
		LOG_WARN("No dispatcher found for notification");
		return false;
	}

	auto &ring = dispatcher->ring;
	auto bytesLeft = header.length();
	const size_t bytesNeeded = sizeof(bytesLeft) + bytesLeft;
	if ((bytesNeeded < bytesLeft) || (bytesNeeded > ring.BytesFree())) {
		socket->Skip(bytesLeft);
		LOG_WARN("port " << std::dec << header.targetPort()
				 << " receive buffer was full");
		return false;
	}

	/** store AoEHeader.length() in ring buffer to support notification parsing */
	for (size_t i = 0; i < sizeof(bytesLeft); ++i) {
		*ring.write = (bytesLeft >> (8 * i)) & 0xFF;
		ring.Write(1);
	}

	auto chunk = ring.WriteChunk();
	while (bytesLeft > chunk) {
		socket->Read(ring.write, chunk);
		ring.Write(chunk);
		// We already checked bytesLeft > chunk, well it was not obvious enough for MSVC
		bytesLeft -= static_cast<decltype(bytesLeft)>(chunk);
		chunk = ring.WriteChunk();
	}
	socket->Read(ring.write, bytesLeft);
	ring.Write(bytesLeft);
	dispatcher->Notify();
	return true;
}

void AmsConnection::TryRecv()
{
	try {
		Recv();
	} catch (const std::runtime_error &e) {
		/* a shutdown initiated by our destructor is expected */
		if (!closing) {
			LOG_INFO(e.what());
		}
	}
	FailPending();
	receiverExit.set_value();
}

/**
 * The receiver is gone, so no pending request will ever get its response.
 * Fail them now instead of letting each one run into its timeout.
 */
void AmsConnection::FailPending()
{
	closed = true;
	for (auto &response : queue) {
		if (response.invokeId.exchange(0)) {
			response.Notify(GLOBALERR_TCP_SEND);
		}
	}
}

void AmsConnection::Recv()
{
	for (; ownIp;) {
		const auto aoeHeader = socket->ReadHeader();
		if (aoeHeader.cmdId() == AoEHeader::DEVICE_NOTIFICATION) {
			ReceiveNotification(aoeHeader);
			continue;
		}

		auto response = GetPending(aoeHeader.invokeId(),
					   aoeHeader.targetPort());
		if (!response) {
			LOG_WARN("No response pending");
			socket->Skip(aoeHeader.length());
			continue;
		}

		switch (aoeHeader.cmdId()) {
		case AoEHeader::READ_DEVICE_INFO:
		case AoEHeader::WRITE:
		case AoEHeader::READ_STATE:
		case AoEHeader::WRITE_CONTROL:
		case AoEHeader::ADD_DEVICE_NOTIFICATION:
		case AoEHeader::DEL_DEVICE_NOTIFICATION:
			ReceiveFrame<AoEResponseHeader>(response,
							aoeHeader.length(),
							aoeHeader.errorCode());
			continue;

		case AoEHeader::READ:
		case AoEHeader::READ_WRITE:
			ReceiveFrame<AoEReadResponseHeader>(
				response, aoeHeader.length(),
				aoeHeader.errorCode());
			continue;

		default:
			LOG_WARN("Unkown AMS command id");
			response->Notify(ADSERR_CLIENT_SYNCRESINVALID);
			socket->Skip(aoeHeader.length());
		}
	}
}
