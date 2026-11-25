// SPDX-License-Identifier: MIT
/**
   Copyright (c) Beckhoff Automation GmbH & Co. KG
 */

#pragma once

#include "Log.h"
#include <string>

#if !(defined(_WIN32) && !defined(__CYGWIN__))
#include <sys/stat.h>

namespace bhf
{
/** Warn, if others than the owner have any permissions on path */
inline void WarnIfAccessibleByOthers(const std::string &path)
{
	struct stat info;
	if (!stat(path.c_str(), &info) &&
	    (info.st_mode & (S_IRWXG | S_IRWXO))) {
		LOG_WARN("'" << path << "' is accessible by others\n");
	}
}
}
#else // defined(_WIN32) && !defined(__CYGWIN__)
namespace bhf
{
/** Windows controls access through ACLs, which the mode bits don't reflect */
inline void WarnIfAccessibleByOthers(const std::string &)
{
}
}
#endif
