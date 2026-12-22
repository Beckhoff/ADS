// SPDX-License-Identifier: MIT
/**
   Copyright (c) 2015 - 2022 Beckhoff Automation GmbH & Co. KG
 */

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace bhf
{
namespace ads
{
/** Read a little-endian scalar from sizeof(T) possibly unaligned bytes. */
template <class T> inline T letoh(const void *buffer)
{
	T result;
	std::memcpy(&result, buffer, sizeof(result));
#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
	auto bytes = reinterpret_cast<unsigned char *>(&result);
	std::reverse(bytes, bytes + sizeof(result));
#endif
	return result;
}

/** A packed field may not be aligned enough to bind to a reference. */
template <class T> inline T letoh(const T value)
{
	return letoh<T>(static_cast<const void *>(&value));
}

template <class T> T htole(const T value)
{
	return letoh(value);
}
}
}
