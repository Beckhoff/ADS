// SPDX-License-Identifier: MIT
/**
    Copyright (C) 2023 Beckhoff Automation GmbH & Co. KG
    Author: Jan Ole Hüser <j.hueser@beckhoff.com>
 */

#include "AdsLib.h"
#include "GatewayConfig.h"
#include "Log.h"
#include "RegistryAccessTest.h"
#include "bhf/ParameterList.h"
#include "bhf/StringToInteger.h"
#include "bhf/WindowsQuirks.h"
#include <iostream>
#include <cstring>

[[noreturn]] static void usage(const std::string &errorMessage = {})
{
	(errorMessage.empty() ? std::cout : std::cerr) << errorMessage <<
		R"~~~(
USAGE:
	[<target[:port]>] [OPTIONS...] <command> [CMD_OPTIONS...] [<command_parameter>...]

	target: AmsNetId, hostname or IP address of your target
	port: AmsPort if omitted the default is command specific

OPTIONS:
	--gw=<hostname> or IP address of your AmsNetId target (mandatory in standalone mode)
	--help Show this message on stdout
	--localams=<netid> Specify your own AmsNetId (by default derived from local IP + ".1.1")
	--log-level=<verbosity> Messages will be shown if their own level is equal or less to verbosity.
		0 verbose | Show all messages, even if they are only useful to developers
		1 info    | (DEFAULT) Show everything, but the verbose stuff
		2 warn    | Don't show informational messages, just warnings and errors
		3 error   | Don't care about warnigs, show errors only
		4 silent  | Stay silent, don't log anything
	--tls-cert=<file> Your certificate and its private key (PEM), or an OpenSSL store URI (needs --tls-gw)
	--tls-fingerprint=<sha256> of the certificate of --tls-gw
	--tls-gw=<hostname> or IP address of your AmsNetId target, like --gw, but with Secure ADS and self-signed
		certificates. Needs --tls-cert and --tls-fingerprint, see adstool(1).

COMMANDS:
	registry testdeletekey <key>
		Test the deletion of a registry key.
	examples:
		$ AdsTest 5.24.37.144.1.1 registry testdeletekey

)~~~";
	exit(errorMessage.empty() ? 0 : 1);
}

typedef int (*CommandFunc)(const AmsNetId, const uint16_t,
			   const bhf::ads::GatewayConfig &, bhf::Commandline &);
using CommandMap = std::map<const std::string, CommandFunc>;

static int RunRegistry(const AmsNetId netid, const uint16_t port,
		       const bhf::ads::GatewayConfig &gw,
		       bhf::Commandline &args)
{
	const auto command =
		args.Pop<std::string>("registry command is missing");

	if (!command.compare("testdeletekey")) {
		return bhf::adstest::testDeleteRegistryKey(gw, netid, port);
	}

	LOG_ERROR(__FUNCTION__ << "(): Unknown registry command '" << command
			       << "'\n");
	return -1;
}

/**
 * --gw selects plain ADS, --tls-gw Secure ADS with self-signed certificates,
 * like adstool does. AdsLib checks, whether the --tls-* options are complete.
 */
static bhf::ads::GatewayConfig ParseGateway(const bhf::ParameterList &global)
{
	const auto plain = global.Get<std::string>("--gw");
	const auto secure = global.Get<std::string>("--tls-gw");
	const auto certFile = global.Get<std::string>("--tls-cert");
	const auto fingerprint = global.Get<std::string>("--tls-fingerprint");

	if (!plain.empty() && !secure.empty()) {
		usage("Use either --gw or --tls-gw\n");
	}
	/** never fall back to plain ADS, if Secure ADS was asked for */
	if (secure.empty() && (!certFile.empty() || !fingerprint.empty())) {
		usage("--tls-* options need --tls-gw\n");
	}
	if (secure.empty()) {
		return bhf::ads::GatewayConfig{ plain };
	}
	auto gw = bhf::ads::GatewayConfig{ secure };
	gw.tls.mode = bhf::ads::TlsConfig::Mode::SELF_SIGNED;
	gw.tls.certFile = certFile;
	gw.tls.fingerprint = fingerprint;
	return gw;
}

int ParseCommand(int argc, const char *argv[])
{
	auto args = bhf::Commandline{ usage, argc, argv };

	// drop argv[0] program name
	args.Pop<const char *>();

	const auto str = args.Pop<const char *>("Target is missing");
	if (!strcmp("--help", str)) {
		usage();
	}

	const auto split = std::strcspn(str, ":");
	const auto netId = std::string{ str, split };
	const auto port = bhf::try_stoi<uint16_t>(str + split);
	LOG_VERBOSE("NetId>" << netId << "< port>" << port << "<\n");

	bhf::ParameterList global = {
		{ "--gw" },	  { "--localams" },	   { "--log-level" },
		{ "--tls-cert" }, { "--tls-fingerprint" }, { "--tls-gw" },
	};
	args.Parse(global);
	const auto gw = ParseGateway(global);

	const auto localNetId = global.Get<std::string>("--localams");
	if (!localNetId.empty()) {
		bhf::ads::SetLocalAddress(make_AmsNetId(localNetId));
	}

	const auto logLevel = global.Get<size_t>("--log-level", 1);
	// highest loglevel is error==3, we allow 4 to disable all messages
	Logger::logLevel = std::min(logLevel, (size_t)4);

	const auto cmd = args.Pop<const char *>("Command is missing");

	const auto commands = CommandMap{
		{ "registry", RunRegistry },
	};
	const auto it = commands.find(cmd);
	if (it != commands.end()) {
		return it->second(make_AmsNetId(netId), port, gw, args);
	}
	usage(std::string{ "Unknown command >" } + cmd + "<\n");

	return 0;
}

int main(int argc, const char *argv[])
{
	bhf::ForceBinaryOutputOnWindows();
	return ParseCommand(argc, argv);
}
