// SPDX-License-Identifier: MIT
/**
   Copyright (c) 2016 - 2022 Beckhoff Automation GmbH & Co. KG
 */

#include "AdsDevice.h"
#include "AdsException.h"
#include "AdsLib.h"
#include "Log.h"
#include <cstdio>
#include <limits>
#include <map>
#include <mutex>
#include <utility>

static AmsNetId *AddRoute(AmsNetId ams, const bhf::ads::GatewayConfig &gw)
{
	const auto error = bhf::ads::AddLocalRoute(ams, gw);
	if (error) {
		throw AdsException(error);
	}
	return new AmsNetId{ ams };
}

namespace
{
struct Callback {
	explicit Callback(AdsNotificationCallback callback)
		: function(std::move(callback))
	{
	}

	/** held while the function runs, recursive, so the function can delete
	 * its own notification
	 */
	std::recursive_mutex mutex;
	bool deleted = false;
	const AdsNotificationCallback function;
};

/** Callbacks by the hUser we registered them with */
struct Callbacks {
	std::mutex mutex;
	std::map<uint32_t, std::shared_ptr<Callback> > map;
	uint32_t next = 0;
};

Callbacks &GetCallbacks()
{
	/** Never destroyed, as notifications keep coming until the router is
	 * destroyed, which can happen after our statics are.
	 */
	static auto *const callbacks = new Callbacks;
	return *callbacks;
}

uint32_t AddCallback(AdsNotificationCallback callback)
{
	const auto shared = std::make_shared<Callback>(std::move(callback));
	auto &callbacks = GetCallbacks();
	std::lock_guard<std::mutex> lock(callbacks.mutex);
	/** once next wrapped around, skip those still in use */
	while (!callbacks.map.emplace(callbacks.next, shared).second) {
		++callbacks.next;
	}
	return callbacks.next++;
}

void DeleteCallback(uint32_t hUser)
{
	/** destroyed after the locks are released, as its captures might
	 * delete notifications, too
	 */
	std::shared_ptr<Callback> callback;
	{
		auto &callbacks = GetCallbacks();
		std::lock_guard<std::mutex> lock(callbacks.mutex);
		const auto it = callbacks.map.find(hUser);
		if (it == callbacks.map.end()) {
			return;
		}
		callback = std::move(it->second);
		callbacks.map.erase(it);
	}
	/** wait for a running callback, it might use what our caller deletes
	 * next
	 */
	std::lock_guard<std::recursive_mutex> lock(callback->mutex);
	callback->deleted = true;
}

AdsHandle RegisterNotification(const AdsDevice &device, uint32_t indexGroup,
			       uint32_t indexOffset,
			       const AdsNotificationAttrib &attributes,
			       PAdsNotificationFuncEx callback, uint32_t hUser,
			       ResourceDeleter<uint32_t> deleter)
{
	// Allocate the handle and its deleter before the backend can call us.
	auto handle = std::make_unique<uint32_t>();
	const auto error = AdsSyncAddDeviceNotificationReqEx(
		device.GetLocalPort(), &device.m_Addr, indexGroup, indexOffset,
		&attributes, callback, hUser, handle.get());
	if (error) {
		throw AdsException(error);
	}
	if (!*handle) {
		throw AdsException(ADSERR_DEVICE_INVALIDDATA);
	}
	// The C API already returned the handle in host byte order.
	return { handle.release(), std::move(deleter) };
}

/** TcAdsDll declares PAdsNotificationFuncEx without const and with its own
 * calling convention
 */
#if defined(USE_TWINCAT_ROUTER)
void TCADSDLL_API OnNotification(ADS_CONST AmsAddr *pAddr,
				 AdsNotificationHeader *pNotification,
				 ads_ui32 hUser) noexcept
#else
void OnNotification(const AmsAddr *pAddr,
		    const AdsNotificationHeader *pNotification,
		    uint32_t hUser) noexcept
#endif
try {
	std::shared_ptr<Callback> callback;
	{
		auto &callbacks = GetCallbacks();
		std::lock_guard<std::mutex> lock(callbacks.mutex);
		const auto it = callbacks.map.find(hUser);
		if (it == callbacks.map.end()) {
			return;
		}
		callback = it->second;
	}
	// Do not hold the table lock while running user code.
	try {
		std::lock_guard<std::recursive_mutex> lock(callback->mutex);
		if (!callback->deleted) {
			callback->function(pAddr, pNotification);
		}
	} catch (const std::exception &e) {
		LOG_ERROR("Notification callback failed: " << e.what());
	} catch (...) {
		LOG_ERROR("Notification callback failed");
	}
} catch (...) {
	// Even logging an exception can allocate. Never unwind into TcAdsDll.
	std::fputs("AdsLib: notification dispatch failed\n", stderr);
}
}

AdsDevice::AdsDevice(const bhf::ads::GatewayConfig &gw, AmsNetId netId,
		     uint16_t port)
	: m_NetId(AddRoute(netId, gw), { [](AmsNetId ams) {
			  bhf::ads::DelLocalRoute(ams);
			  return 0;
		  } })
	, m_Addr({ netId, port })
	, m_LocalPort(new long{ AdsPortOpenEx() }, { AdsPortCloseEx })
{
}

long AdsDevice::DeleteNotificationHandle(uint32_t handle) const
{
	if (handle) {
		return AdsSyncDelDeviceNotificationReqEx(GetLocalPort(),
							 &m_Addr, handle);
	}
	return 0;
}

long AdsDevice::CloseFile(uint32_t handle) const
{
	return ReadWriteReqEx2(SYSTEMSERVICE_FCLOSE, handle, 0, nullptr, 0,
			       nullptr, nullptr);
}

long AdsDevice::DeleteSymbolHandle(uint32_t handle) const
{
	return WriteReqEx(ADSIGRP_SYM_RELEASEHND, 0, sizeof(handle), &handle);
}

DeviceInfo AdsDevice::GetDeviceInfo() const
{
	DeviceInfo info;
	auto error = AdsSyncReadDeviceInfoReqEx(GetLocalPort(), &m_Addr,
						&info.name[0], &info.version);

	if (error) {
		throw AdsException(error);
	}
	return info;
}

AdsHandle AdsDevice::GetHandle(const uint32_t offset) const
{
	static const auto deleter =
		ResourceDeleter<uint32_t>{ [](uint32_t) { return 0; } };
	return { new uint32_t{ offset }, deleter };
}

AdsHandle AdsDevice::GetHandle(const std::string &symbolName) const
{
	uint32_t handle = 0;
	uint32_t bytesRead = 0;
	uint32_t error = ReadWriteReqEx2(ADSIGRP_SYM_HNDBYNAME, 0,
					 sizeof(handle), &handle,
					 symbolName.size(), symbolName.c_str(),
					 &bytesRead);

	if (error || (sizeof(handle) != bytesRead)) {
		throw AdsException(error);
	}

	handle = bhf::ads::letoh(handle);
	return { new uint32_t{ handle },
		 { std::bind(&AdsDevice::DeleteSymbolHandle, this,
			     std::placeholders::_1) } };
}

AdsHandle
AdsDevice::GetHandle(const uint32_t indexGroup, const uint32_t indexOffset,
		     const AdsNotificationAttrib &notificationAttributes,
		     PAdsNotificationFuncEx callback,
		     const uint32_t hUser) const
{
	return RegisterNotification(
		*this, indexGroup, indexOffset, notificationAttributes,
		callback, hUser, { [this](uint32_t notification) {
			return DeleteNotificationHandle(notification);
		} });
}

AdsHandle
AdsDevice::GetHandle(const uint32_t indexGroup, const uint32_t indexOffset,
		     const AdsNotificationAttrib &notificationAttributes,
		     AdsNotificationCallback callback) const
{
	if (!callback) {
		throw AdsException(ADSERR_CLIENT_INVALIDPARM);
	}
	const auto hUser = AddCallback(std::move(callback));
	try {
		return RegisterNotification(
			*this, indexGroup, indexOffset, notificationAttributes,
			&OnNotification, hUser,
			{ [this, hUser](uint32_t notification) {
				const auto status =
					DeleteNotificationHandle(notification);
				DeleteCallback(hUser);
				return status;
			} });
	} catch (...) {
		DeleteCallback(hUser);
		throw;
	}
}

long AdsDevice::GetLocalPort() const
{
	return *m_LocalPort;
}

AdsDeviceState AdsDevice::GetState() const
{
	uint16_t state[2];
	auto error = AdsSyncReadStateReqEx(GetLocalPort(), &m_Addr, &state[0],
					   &state[1]);

	if (error) {
		throw AdsException(error);
	}

	for (auto i : state) {
		if (i >= ADSSTATE::ADSSTATE_MAXSTATES) {
			throw std::out_of_range("Unknown ADSSTATE(" +
						std::to_string(i) + ')');
		}
	}
	return { static_cast<ADSSTATE>(state[0]),
		 static_cast<ADSSTATE>(state[1]) };
}

void AdsDevice::SetState(const ADSSTATE AdsState,
			 const ADSSTATE DeviceState) const
{
	auto error = AdsSyncWriteControlReqEx(GetLocalPort(), &m_Addr, AdsState,
					      DeviceState, 0, nullptr);

	if (error) {
		throw AdsException(error);
	}
}

void AdsDevice::SetTimeout(const uint32_t timeout) const
{
	const auto error = AdsSyncSetTimeoutEx(GetLocalPort(), timeout);
	if (error) {
		throw AdsException(error);
	}
}

uint32_t AdsDevice::GetTimeout() const
{
	uint32_t timeout = 0;
	const auto error = AdsSyncGetTimeoutEx(GetLocalPort(), &timeout);
	if (error) {
		throw AdsException(error);
	}
	return timeout;
}

AdsHandle AdsDevice::OpenFile(const std::string &filename,
			      const uint32_t flags) const
{
	uint32_t bytesRead = 0;
	uint32_t handle = 0;
	const auto error = ReadWriteReqEx2(SYSTEMSERVICE_FOPEN, flags,
					   sizeof(handle), &handle,
					   filename.length(), filename.c_str(),
					   &bytesRead);

	if (error) {
		throw AdsException(error);
	}
	if (bytesRead != sizeof(handle)) {
		throw AdsException(ADSERR_DEVICE_INVALIDDATA);
	}
	handle = bhf::ads::letoh(handle);
	return { new uint32_t{ handle },
		 { std::bind(&AdsDevice::CloseFile, this,
			     std::placeholders::_1) } };
}

long AdsDevice::ReadReqEx2(uint32_t group, uint32_t offset, size_t length,
			   void *buffer, uint32_t *bytesRead) const
{
	if (length > std::numeric_limits<uint32_t>::max()) {
		return ADSERR_DEVICE_INVALIDSIZE;
	}
	return AdsSyncReadReqEx2(*m_LocalPort, &m_Addr, group, offset,
				 static_cast<uint32_t>(length), buffer,
				 bytesRead);
}

long AdsDevice::ReadWriteReqEx2(uint32_t indexGroup, uint32_t indexOffset,
				size_t readLength, void *readData,
				size_t writeLength, const void *writeData,
				uint32_t *bytesRead) const
{
	if (readLength > std::numeric_limits<uint32_t>::max()) {
		return ADSERR_DEVICE_INVALIDSIZE;
	}
	if (writeLength > std::numeric_limits<uint32_t>::max()) {
		return ADSERR_DEVICE_INVALIDSIZE;
	}
	return AdsSyncReadWriteReqEx2(
		GetLocalPort(), &m_Addr, indexGroup, indexOffset,
		static_cast<uint32_t>(readLength), readData,
		static_cast<uint32_t>(writeLength), writeData, bytesRead);
}

long AdsDevice::WriteReqEx(uint32_t group, uint32_t offset, size_t length,
			   const void *buffer) const
{
	if (length > std::numeric_limits<uint32_t>::max()) {
		return ADSERR_DEVICE_INVALIDSIZE;
	}
	return AdsSyncWriteReqEx(GetLocalPort(), &m_Addr, group, offset,
				 static_cast<uint32_t>(length), buffer);
}
