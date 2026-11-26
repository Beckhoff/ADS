// SPDX-License-Identifier: MIT
/**
   Copyright (c) Beckhoff Automation GmbH & Co. KG
 */

#pragma once

#include "AdsDef.h"
#include "AmsSocket.h"
#include "TlsConfig.h"

#include <openssl/ssl.h>

#include <chrono>
#include <memory>
#include <mutex>
#include <vector>

namespace bhf
{
namespace ads
{
/**
 * Right after the TLS handshake, the client introduces itself with a
 * TlsConnectInfo and the target answers with one. Only then, AMS frames
 * follow. On the wire, the fixed part is 64 bytes, little endian. It has
 * room for a hostname of 31 characters and its NUL. A longer one continues
 * right after the fixed part, before username and password.
 */
struct TlsConnectInfo {
	static const size_t SIZE = 64;
	static const uint8_t VERSION = 1;
	/** the room for the hostname within the fixed part */
	static const size_t HOSTNAME_SIZE = 32;
	/** TwinCAT refuses a hostname longer than this, including its NUL */
	static const size_t HOSTNAME_MAX = 1024;

	static const uint16_t FLAG_RESPONSE = 0x0001;
	static const uint16_t FLAG_AMS_ALLOWED = 0x0002;
	static const uint16_t FLAG_SERVER_INFO = 0x0004;
	static const uint16_t FLAG_OWN_FILE = 0x0008;
	static const uint16_t FLAG_SELF_SIGNED = 0x0010;
	static const uint16_t FLAG_IP_ADDR = 0x0020;
	static const uint16_t FLAG_IGNORE_CN = 0x0040;
	static const uint16_t FLAG_ADD_REMOTE = 0x0080;
	/** check the password, even if the certificate is trusted already */
	static const uint16_t FLAG_FORCE_PWD_CHECK = 0x0100;

	/** fixed part and what follows it, set by Decode() */
	uint16_t length;
	uint16_t flags;
	uint8_t version;
	uint8_t error;
	AmsNetId netId;
	/**
	 * Set by Decode(), if the hostname doesn't fit the fixed part: its
	 * length including the NUL. The rest of it follows the fixed part.
	 */
	uint16_t hostnameLength;
	/** Encode() cuts it to HOSTNAME_MAX - 1 characters */
	std::string hostname;
	std::string username;
	std::string password;

	/** the fixed part followed by the rest of hostname and credentials */
	std::vector<uint8_t> Encode() const;

	/**
	 * Parse the fixed part, length tells how much follows it. Of a long
	 * hostname, this is just the beginning, see hostnameLength.
	 */
	static TlsConnectInfo Decode(const uint8_t (&data)[SIZE]);

	static const char *ErrorText(uint8_t error);
};

/**
 * Decode a hex string like a fingerprint. Upper and lower case
 * work, ':' and ' ' between bytes are ignored.
 * @throw std::invalid_argument for anything else
 */
std::vector<uint8_t> ParseHex(const std::string &hex);
}
}

/**
 * Secure ADS (ADS-S) is ADS over TLS. After connecting like a TcpSocket,
 * this runs the TLS handshake and the TlsConnectInfo exchange, all within
 * connectTmms. Afterwards, it carries AMS frames like an AmsSocket, but
 * encrypted and without the AMS/TCP header: a receive thread reads while
 * other threads write.
 */
struct TlsSocket : AmsSocket {
	TlsSocket(const struct addrinfo *host, uint32_t connectTmms,
		  const bhf::ads::TlsConfig &config,
		  const AmsNetId &localNetId);

	bool Write(Frame &frame) const override;
	AoEHeader ReadHeader() const override;
	void ShutdownWrite() override;

	/**
	 * Check for incomplete or contradicting settings, before we connect.
	 * @throw std::invalid_argument
	 */
	static void Validate(const bhf::ads::TlsConfig &config);

    private:
	using Deadline = std::chrono::steady_clock::time_point;

	struct Free {
		void operator()(OSSL_LIB_CTX *ctx) const
		{
			OSSL_LIB_CTX_free(ctx);
		}
		void operator()(SSL_CTX *ctx) const
		{
			SSL_CTX_free(ctx);
		}
		void operator()(SSL *ssl) const
		{
			SSL_free(ssl);
		}
	};
	/**
	 * Only set, if the key needs an OpenSSL provider, see
	 * CreateLibCtx(). Declared before m_Ctx, so it gets freed last.
	 */
	std::unique_ptr<OSSL_LIB_CTX, Free> m_LibCtx;
	std::unique_ptr<SSL_CTX, Free> m_Ctx;
	/** declared after m_Ctx, so it gets freed first */
	std::unique_ptr<SSL, Free> m_Ssl;

	/**
	 * An SSL object is not thread-safe, so every call into m_Ssl takes
	 * m_SslMutex. Because the socket is non-blocking, these calls never
	 * wait for the network while holding it. m_WriteMutex keeps the TLS
	 * records of one frame together.
	 */
	mutable std::mutex m_SslMutex;
	mutable std::mutex m_WriteMutex;
	bool m_Established;

	TlsSocket(const struct addrinfo *host, uint32_t connectTmms,
		  const bhf::ads::TlsConfig &config, const AmsNetId &localNetId,
		  Deadline start);
	size_t ReadSome(uint8_t *buffer, size_t maxBytes,
			timeval *timeout) const override;
	static OSSL_LIB_CTX *CreateLibCtx(const bhf::ads::TlsConfig &config);
	void ConfigureCertificate(const bhf::ads::TlsConfig &config);
	void Handshake(const Deadline *deadline);
	void CheckFingerprint(const std::string &fingerprint) const;
	void ExchangeConnectInfo(const bhf::ads::TlsConfig &config,
				 const AmsNetId &localNetId,
				 const Deadline *deadline);
	bool Retry(int error, const Deadline *deadline) const;
	void ReadAll(uint8_t *buffer, size_t length,
		     const Deadline *deadline) const;
	void WriteAll(const std::vector<uint8_t> &data,
		      const Deadline *deadline) const;

	/** our own BIO, see BioWrite() */
	static BIO_METHOD *BioMethod();
	static int BioWrite(BIO *bio, const char *buffer, int length);
	static int BioRead(BIO *bio, char *buffer, int length);
	static long BioCtrl(BIO *bio, int cmd, long num, void *ptr);
};
