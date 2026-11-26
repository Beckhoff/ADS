// SPDX-License-Identifier: MIT
/**
   Copyright (c) Beckhoff Automation GmbH & Co. KG
 */

#pragma once

#include <cstdint>
#include <string>

namespace bhf
{
namespace ads
{
/**
 * Secure ADS (ADS-S) runs ADS over TLS 1.2 or 1.3, whichever the target
 * speaks, to TCP port 8016 of the target, instead of plain ADS to TCP port
 * 48898. A default constructed TlsConfig selects plain ADS.
 */
struct TlsConfig {
	enum class Mode : uint8_t {
		/** plain ADS, no TLS */
		NONE,
		/**
		 * certFile is signed by a CA, which also signed the certificate
		 * of the target. caFile contains that CA.
		 */
		SHARED_CA,
		/**
		 * certFile is self-signed, the target is identified by the
		 * fingerprint of its certificate.
		 */
		SELF_SIGNED,
	};

	Mode mode = Mode::NONE;

	/**
	 * SHARED_CA, SELF_SIGNED: our certificate, followed by its chain, and
	 * its private key, both in one PEM file or behind one OpenSSL store
	 * URI. The key can stay in hardware, e.g. "pkcs11:token=...;object=..."
	 * for a YubiKey with pkcs11-provider, "handle:0x81000001" or a PEM file
	 * with a "TSS2 PRIVATE KEY" for a TPM with tpm2-openssl. Such keys are
	 * detected and the provider they need gets loaded, it only has to be
	 * installed. Nothing prompts for a passphrase or PIN, so a key in a
	 * file must not be encrypted and a PIN has to come from the URI. To
	 * create a self-signed one:
	 *   openssl req -x509 -newkey rsa:2048 -nodes -days 3650
	 *     -subj "/CN=$(hostname)" -keyout cert.pem -out cert.pem
	 */
	std::string certFile;

	/** SHARED_CA: the CA certificates to verify the target as PEM file */
	std::string caFile;

	/**
	 * SELF_SIGNED: SHA-256 of the target's certificate as hex string,
	 * GetRemoteFingerprint() reads it from the target.
	 */
	std::string fingerprint;

	/**
	 * SELF_SIGNED, optional: a user on the target. With these credentials,
	 * the target adds a route for certFile, so later connections don't need
	 * them anymore.
	 */
	std::string username;

	/** SELF_SIGNED, optional: the password of username */
	std::string password;

	/** the name we announce to the target, defaults to our hostname */
	std::string hostname;
};
}
}
