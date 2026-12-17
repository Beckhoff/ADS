// SPDX-License-Identifier: MIT
/**
   Copyright (c) 2015 - 2022 Beckhoff Automation GmbH & Co. KG
 */

#pragma once

#if defined(USE_TWINCAT_ROUTER)
#include "TwinCAT/AdsDef.h"
#else
#include "standalone/AdsDef.h"
#endif

#include <iosfwd>
bool operator<(const AmsNetId &lhs, const AmsNetId &rhs);
bool operator<(const AmsAddr &lhs, const AmsAddr &rhs);
std::ostream &operator<<(std::ostream &os, const AmsNetId &netId);
AmsNetId make_AmsNetId(const std::string &addr);

/**
 * TwinCAT reports the NetId of a device, which belongs to the system it runs
 * on, relative to that system: the first four bytes are zero, e.g. 0.0.0.0.3.1.
 * Take them from systemNetId then, like TwinCAT's AmsNetId::GetAbsolute()
 * does. Any other NetId, including 0.0.0.0.0.0, stays as it is.
 */
void makeAbsolute(AmsNetId &netId, const AmsNetId &systemNetId);

namespace bhf
{
namespace ads
{
enum nSystemServiceOpenFile : uint32_t {
	SYSTEMSERVICE_OPENGENERIC /*[[deprecated]]*/ = 1,
};
}
}
