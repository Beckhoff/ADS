// SPDX-License-Identifier: MIT
/**
   Copyright (c) Beckhoff Automation GmbH & Co. KG
 */

#include "TlsSocket.h"
#include "Log.h"

#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/provider.h>
#include <openssl/store.h>
#include <openssl/x509.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <vector>

#if defined(MSG_NOSIGNAL)
static const int SEND_FLAGS = MSG_NOSIGNAL;
#else
static const int SEND_FLAGS = 0;
#endif

/** the first error OpenSSL queued for this thread, the queue gets cleared */
static std::string ErrorString()
{
	const auto error = ERR_get_error();
	ERR_clear_error();
	if (!error) {
		return "unknown error";
	}
	char text[256];
	ERR_error_string_n(error, text, sizeof(text));
	return text;
}

using StoreInfo =
	std::unique_ptr<OSSL_STORE_INFO, decltype(&OSSL_STORE_INFO_free)>;

/**
 * Load everything from uri: a PEM file or anything an OpenSSL provider
 * supports, like "pkcs11:..." for a token. OpenSSL tries uri as a file
 * first, so Windows paths with a drive letter work, too.
 */
static std::vector<StoreInfo> LoadObjects(OSSL_LIB_CTX *const libCtx,
					  const std::string &uri)
{
	std::unique_ptr<OSSL_STORE_CTX, decltype(&OSSL_STORE_close)> store{
		OSSL_STORE_open_ex(uri.c_str(), libCtx, nullptr, nullptr,
				   nullptr, nullptr, nullptr, nullptr),
		OSSL_STORE_close
	};
	if (!store) {
		throw std::invalid_argument("opening '" + uri +
					    "' failed: " + ErrorString());
	}

	std::vector<StoreInfo> objects;
	while (!OSSL_STORE_eof(store.get())) {
		StoreInfo info{ OSSL_STORE_load(store.get()),
				OSSL_STORE_INFO_free };
		if (info) {
			objects.push_back(std::move(info));
			continue;
		}
		/** at the end, OpenSSL flags an error, too */
		if (!OSSL_STORE_eof(store.get()) &&
		    OSSL_STORE_error(store.get())) {
			throw std::invalid_argument(
				"loading '" + uri +
				"' failed: " + ErrorString());
		}
	}
	return objects;
}

/**
 * The OpenSSL provider uri needs, beyond the default one, or nothing. The
 * scheme of a URI tells, tpm2-openssl also writes keys, only it can
 * decode, to PEM files.
 */
static std::string RequiredProvider(const std::string &uri)
{
	static const std::pair<const char *, const char *> SCHEMES[] = {
		{ "handle:", "tpm2" },
		{ "object:", "tpm2" },
		{ "pkcs11:", "pkcs11" },
	};
	for (const auto &scheme : SCHEMES) {
		if (!uri.compare(0, std::strlen(scheme.first), scheme.first)) {
			return scheme.second;
		}
	}
	std::ifstream file{ uri };
	std::string line;
	while (std::getline(file, line)) {
		if (!line.compare(0, 32, "-----BEGIN TSS2 PRIVATE KEY-----")) {
			return "tpm2";
		}
	}
	return {};
}

static std::string ToHex(const uint8_t *const data, const size_t length)
{
	static const char DIGITS[] = "0123456789abcdef";
	std::string hex;
	for (size_t i = 0; i < length; ++i) {
		hex += DIGITS[data[i] >> 4];
		hex += DIGITS[data[i] & 0xf];
	}
	return hex;
}

namespace bhf
{
namespace ads
{
std::vector<uint8_t> TlsConnectInfo::Encode() const
{
	/** credentials are sent with their terminating NUL */
	const size_t userLen = username.empty() ? 0 : username.size() + 1;
	const size_t pwdLen = username.empty() ? 0 : password.size() + 1;
	if ((userLen > 0xff) || (pwdLen > 0xff)) {
		throw std::invalid_argument("username or password too long");
	}
	/** like TwinCAT, we cut a hostname, that is too long */
	const auto name = hostname.substr(0, HOSTNAME_MAX - 1);
	const size_t nameLen = name.size() + 1;
	/** a long hostname continues after the fixed part */
	const size_t nameRest =
		(nameLen > HOSTNAME_SIZE) ? nameLen - HOSTNAME_SIZE : 0;
	const auto total = SIZE + nameRest + userLen + pwdLen;

	std::vector<uint8_t> data(SIZE);
	data[0] = static_cast<uint8_t>(total);
	data[1] = static_cast<uint8_t>(total >> 8);
	data[2] = static_cast<uint8_t>(flags);
	data[3] = static_cast<uint8_t>(flags >> 8);
	data[4] = version;
	data[5] = error;
	memcpy(&data[6], netId.b, sizeof(netId.b));
	data[12] = static_cast<uint8_t>(userLen);
	data[13] = static_cast<uint8_t>(pwdLen);
	/** the length of the hostname is only set, if it continues */
	if (nameRest) {
		data[14] = static_cast<uint8_t>(nameLen);
		data[15] = static_cast<uint8_t>(nameLen >> 8);
	}
	/** 16 reserved bytes, then the hostname */
	memcpy(&data[SIZE - HOSTNAME_SIZE], name.data(),
	       std::min<size_t>(name.size(), size_t{ HOSTNAME_SIZE }));
	if (nameRest) {
		data.insert(data.end(), name.begin() + HOSTNAME_SIZE,
			    name.end());
		data.push_back(0);
	}
	if (userLen) {
		data.insert(data.end(), username.begin(), username.end());
		data.push_back(0);
		data.insert(data.end(), password.begin(), password.end());
		data.push_back(0);
	}
	return data;
}

TlsConnectInfo TlsConnectInfo::Decode(const uint8_t (&data)[SIZE])
{
	TlsConnectInfo info;
	info.length = static_cast<uint16_t>(data[0] | (data[1] << 8));
	info.flags = static_cast<uint16_t>(data[2] | (data[3] << 8));
	info.version = data[4];
	info.error = data[5];
	memcpy(info.netId.b, &data[6], sizeof(info.netId.b));
	info.hostnameLength = static_cast<uint16_t>(data[14] | (data[15] << 8));
	const auto name =
		reinterpret_cast<const char *>(&data[SIZE - HOSTNAME_SIZE]);
	info.hostname.assign(name, strnlen(name, HOSTNAME_SIZE));
	return info;
}

const char *TlsConnectInfo::ErrorText(const uint8_t error)
{
	switch (error) {
	case 0:
		return "no error";
	case 1:
		return "unsupported TlsConnectInfo version";
	case 2:
		return "certificate doesn't match the hostname";
	case 3:
		return "unknown certificate";
	case 4:
		return "unknown user or wrong password";
	default:
		return "unknown error";
	}
}

std::vector<uint8_t> ParseHex(const std::string &hex)
{
	std::vector<uint8_t> bytes;
	int high = -1;
	for (const auto c : hex) {
		if ((':' == c) || (' ' == c)) {
			continue;
		}
		int nibble;
		if (('0' <= c) && (c <= '9')) {
			nibble = c - '0';
		} else if (('a' <= c) && (c <= 'f')) {
			nibble = c - 'a' + 10;
		} else if (('A' <= c) && (c <= 'F')) {
			nibble = c - 'A' + 10;
		} else {
			throw std::invalid_argument("'" + hex +
						    "' is not hex encoded");
		}
		if (high < 0) {
			high = nibble;
		} else {
			bytes.push_back(
				static_cast<uint8_t>((high << 4) | nibble));
			high = -1;
		}
	}
	if ((high >= 0) || bytes.empty()) {
		throw std::invalid_argument("'" + hex + "' is not hex encoded");
	}
	return bytes;
}
}
}

using bhf::ads::TlsConfig;
using bhf::ads::TlsConnectInfo;
using SteadyTime = std::chrono::steady_clock::time_point;

/**
 * Wait until sock is ready for reading or writing.
 * @return false, if the deadline passed before
 */
static bool Await(const SOCKET sock, const bool writing,
		  const SteadyTime *const deadline)
{
	for (;;) {
		timeval timeout;
		timeval *pTimeout = nullptr;
		if (deadline) {
			const auto remaining =
				*deadline - std::chrono::steady_clock::now();
			if (remaining <= SteadyTime::duration::zero()) {
				return false;
			}
			const auto usec =
				std::chrono::duration_cast<
					std::chrono::microseconds>(remaining)
					.count();
			timeout.tv_sec = static_cast<decltype(timeout.tv_sec)>(
				usec / 1000000);
			timeout.tv_usec =
				static_cast<decltype(timeout.tv_usec)>(usec %
								       1000000);
			pTimeout = &timeout;
		}

		fd_set sockets;
		FD_ZERO(&sockets);
		FD_SET(sock, &sockets);
		const int state = NATIVE_SELECT(sock + 1,
						writing ? nullptr : &sockets,
						writing ? &sockets : nullptr,
						nullptr, pTimeout);
		/**
		 * On errors, we let the next TLS call run into them. Only a
		 * select() that timed out early or was interrupted by a signal
		 * has to wait for the rest.
		 */
		if ((state > 0) ||
		    ((state < 0) && (EINTR != WSAGetLastError()))) {
			return true;
		}
	}
}

static std::string GetHostname()
{
	char name[256] = {};
	if (gethostname(name, static_cast<int>(sizeof(name) - 1))) {
		return {};
	}
	return name;
}

TlsSocket::TlsSocket(const struct addrinfo *const host,
		     const uint32_t connectTmms, const TlsConfig &config,
		     const AmsNetId &localNetId)
	: TlsSocket(host, connectTmms, config, localNetId,
		    std::chrono::steady_clock::now())
{
}

TlsSocket::TlsSocket(const struct addrinfo *const host,
		     const uint32_t connectTmms, const TlsConfig &config,
		     const AmsNetId &localNetId, const Deadline start)
	: AmsSocket(host, connectTmms)
	, m_LibCtx(CreateLibCtx(config))
	, m_Ctx(SSL_CTX_new_ex(m_LibCtx.get(), nullptr, TLS_client_method()))
	, m_Established(false)
{
	/** connectTmms covers the TCP connect, the handshake and the rest */
	const auto deadline = start + std::chrono::milliseconds(connectTmms);

	if (!m_Ctx) {
		throw std::runtime_error("SSL_CTX_new() failed: " +
					 ErrorString());
	}
	/**
	 * TwinCAT speaks TLS 1.2 by default and TLS 1.3, if configured so, but
	 * never both. So we offer both and let the target choose.
	 */
	if (!SSL_CTX_set_min_proto_version(m_Ctx.get(), TLS1_2_VERSION) ||
	    !SSL_CTX_set_max_proto_version(m_Ctx.get(), TLS1_3_VERSION)) {
		throw std::runtime_error("selecting TLS 1.2 to 1.3 failed: " +
					 ErrorString());
	}

	switch (config.mode) {
	case TlsConfig::Mode::SHARED_CA:
		ConfigureCertificate(config);
		if (1 != SSL_CTX_load_verify_locations(
				 m_Ctx.get(), config.caFile.c_str(), nullptr)) {
			throw std::invalid_argument(
				"loading '" + config.caFile +
				"' failed: " + ErrorString());
		}
		/**
		 * Targets are usually addressed by IP and the name in their
		 * certificate is of no use to us, so we don't check it. Anyway,
		 * the CA makes sure, we talk to one of ours.
		 */
		SSL_CTX_set_verify(m_Ctx.get(), SSL_VERIFY_PEER, nullptr);
		break;

	case TlsConfig::Mode::SELF_SIGNED:
		ConfigureCertificate(config);
		/**
		 * Without a CA, a verification would always fail. Instead,
		 * CheckFingerprint() pins the certificate after the handshake.
		 */
		SSL_CTX_set_verify(m_Ctx.get(), SSL_VERIFY_NONE, nullptr);
		break;

	default:
		throw std::invalid_argument("not a Secure ADS mode");
	}

	m_Ssl.reset(SSL_new(m_Ctx.get()));
	BIO *const bio = m_Ssl ? BIO_new(BioMethod()) : nullptr;
	if (!bio) {
		throw std::runtime_error("setting up TLS failed: " +
					 ErrorString());
	}
	BIO_set_data(bio, this);
	BIO_set_init(bio, 1);
	/** m_Ssl owns the BIO from now on */
	SSL_set_bio(m_Ssl.get(), bio, bio);
	SSL_set_connect_state(m_Ssl.get());

	if (SetNonBlocking(m_Socket, true)) {
		throw std::runtime_error("switching to non-blocking failed");
	}
	Handshake(&deadline);
	if (TlsConfig::Mode::SELF_SIGNED == config.mode) {
		CheckFingerprint(config.fingerprint);
	}
	m_Established = true;
	ExchangeConnectInfo(config, localNetId, &deadline);
}

/**
 * Keys in hardware need an OpenSSL provider, which isn't loaded by default.
 * Loading it into the default library context would change OpenSSL for
 * the whole process, so such keys get a library context of their own.
 * @return nullptr for the default library context
 */
OSSL_LIB_CTX *TlsSocket::CreateLibCtx(const TlsConfig &config)
{
	const auto provider = RequiredProvider(config.certFile);
	if (provider.empty()) {
		return nullptr;
	}

	std::unique_ptr<OSSL_LIB_CTX, Free> libCtx{ OSSL_LIB_CTX_new() };
	if (!libCtx || !OSSL_PROVIDER_load(libCtx.get(), "default")) {
		throw std::runtime_error("creating an OpenSSL library context "
					 "failed: " +
					 ErrorString());
	}
	if (!OSSL_PROVIDER_load(libCtx.get(), provider.c_str())) {
		throw std::invalid_argument("'" + config.certFile +
					    "' needs the OpenSSL provider '" +
					    provider + "': " + ErrorString());
	}
	return libCtx.release();
}

void TlsSocket::ConfigureCertificate(const TlsConfig &config)
{
	/** our certificate comes first, then its chain */
	std::vector<X509 *> certs;
	EVP_PKEY *key = nullptr;
	const auto objects = LoadObjects(m_LibCtx.get(), config.certFile);
	for (const auto &info : objects) {
		switch (OSSL_STORE_INFO_get_type(info.get())) {
		case OSSL_STORE_INFO_CERT:
			certs.push_back(OSSL_STORE_INFO_get0_CERT(info.get()));
			break;

		case OSSL_STORE_INFO_PKEY:
			key = key ? key : OSSL_STORE_INFO_get0_PKEY(info.get());
			break;
		}
	}
	if (certs.empty() || !key) {
		throw std::invalid_argument("'" + config.certFile +
					    "' needs a certificate and its "
					    "private key");
	}
	bool ok = (1 == SSL_CTX_use_certificate(m_Ctx.get(), certs.front())) &&
		  (1 == SSL_CTX_use_PrivateKey(m_Ctx.get(), key)) &&
		  (1 == SSL_CTX_check_private_key(m_Ctx.get()));
	for (size_t i = 1; ok && (i < certs.size()); ++i) {
		ok = (1 == SSL_CTX_add1_chain_cert(m_Ctx.get(), certs[i]));
	}
	if (!ok) {
		throw std::invalid_argument("using '" + config.certFile +
					    "' failed: " + ErrorString());
	}
}

void TlsSocket::Handshake(const Deadline *const deadline)
{
	for (;;) {
		int status;
		int error;
		{
			std::lock_guard<std::mutex> lock(m_SslMutex);
			ERR_clear_error();
			status = SSL_connect(m_Ssl.get());
			error = SSL_get_error(m_Ssl.get(), status);
		}
		if (1 == status) {
			LOG_VERBOSE("TLS handshake done with "
				    << SSL_get_cipher_name(m_Ssl.get()));
			return;
		}
		const auto verified = SSL_get_verify_result(m_Ssl.get());
		if ((SSL_ERROR_SSL == error) && (X509_V_OK != verified) &&
		    (SSL_VERIFY_PEER & SSL_get_verify_mode(m_Ssl.get()))) {
			LOG_ERROR("TLS: verifying the target failed: "
				  << X509_verify_cert_error_string(verified));
		}
		if (!Retry(error, deadline)) {
			LOG_ERROR("TLS handshake timed out");
			throw TimeoutEx("TLS handshake timeout");
		}
	}
}

void TlsSocket::CheckFingerprint(const std::string &fingerprint) const
{
	const std::unique_ptr<X509, decltype(&X509_free)> peer{
		SSL_get1_peer_certificate(m_Ssl.get()), X509_free
	};
	if (!peer) {
		throw std::runtime_error("TLS: the target sent no certificate");
	}

	uint8_t sha256[EVP_MAX_MD_SIZE];
	unsigned int length = 0;
	if (!X509_digest(peer.get(), EVP_sha256(), sha256, &length)) {
		throw std::runtime_error("X509_digest() failed: " +
					 ErrorString());
	}
	const auto expected = bhf::ads::ParseHex(fingerprint);
	if ((expected.size() != length) ||
	    memcmp(expected.data(), sha256, length)) {
		LOG_ERROR("TLS: the target's certificate has the fingerprint "
			  << ToHex(sha256, length) << ", expected "
			  << fingerprint);
		throw std::runtime_error("TLS: fingerprint mismatch");
	}
}

void TlsSocket::ExchangeConnectInfo(const TlsConfig &config,
				    const AmsNetId &localNetId,
				    const Deadline *const deadline)
{
	TlsConnectInfo request{};
	request.version = TlsConnectInfo::VERSION;
	/** like the router, we fall back to our IP address + ".1.1" */
	request.netId = localNetId ? localNetId : AmsNetId{ Connect() };
	request.hostname = config.hostname.empty() ? GetHostname() :
						     config.hostname;
	if (TlsConfig::Mode::SELF_SIGNED == config.mode) {
		request.flags = TlsConnectInfo::FLAG_SELF_SIGNED;
		if (!config.username.empty()) {
			/**
			 * Ask the target to add a route for our certificate. Like
			 * the TwinCAT router, we want the credentials checked
			 * either way, so wrong ones fail, rather than going
			 * unnoticed while the certificate is still trusted.
			 */
			request.flags |= TlsConnectInfo::FLAG_ADD_REMOTE |
					 TlsConnectInfo::FLAG_IP_ADDR |
					 TlsConnectInfo::FLAG_IGNORE_CN |
					 TlsConnectInfo::FLAG_FORCE_PWD_CHECK;
			request.username = config.username;
			request.password = config.password;
		}
	}
	WriteAll(request.Encode(), deadline);

	uint8_t data[TlsConnectInfo::SIZE];
	ReadAll(data, sizeof(data), deadline);
	auto response = TlsConnectInfo::Decode(data);
	if (response.length < TlsConnectInfo::SIZE) {
		throw std::runtime_error("TlsConnectInfo: invalid length");
	}
	size_t bytesLeft = response.length - TlsConnectInfo::SIZE;
	if (response.hostnameLength > TlsConnectInfo::HOSTNAME_SIZE) {
		const size_t nameRest =
			response.hostnameLength - TlsConnectInfo::HOSTNAME_SIZE;
		if ((response.hostnameLength > TlsConnectInfo::HOSTNAME_MAX) ||
		    (nameRest > bytesLeft)) {
			throw std::runtime_error(
				"TlsConnectInfo: invalid hostname length");
		}
		std::vector<char> rest(nameRest);
		ReadAll(reinterpret_cast<uint8_t *>(rest.data()), rest.size(),
			deadline);
		bytesLeft -= nameRest;
		/** a NUL within the fixed part ends the hostname there */
		if (TlsConnectInfo::HOSTNAME_SIZE == response.hostname.size()) {
			response.hostname.append(
				rest.data(), strnlen(rest.data(), rest.size()));
		}
	}
	/** we don't need, what follows */
	while (bytesLeft) {
		const auto chunk = std::min(bytesLeft, sizeof(data));
		ReadAll(data, chunk, deadline);
		bytesLeft -= chunk;
	}

	if (!(response.flags & TlsConnectInfo::FLAG_RESPONSE)) {
		throw std::runtime_error("TlsConnectInfo: no response flag");
	}
	if (response.error) {
		LOG_ERROR("TlsConnectInfo: the target refused us: "
			  << TlsConnectInfo::ErrorText(response.error) << " ("
			  << std::dec << static_cast<int>(response.error)
			  << ')');
		throw std::runtime_error("TlsConnectInfo: refused");
	}
	/** like the TwinCAT router, we need the target's permission */
	if (!(response.flags & TlsConnectInfo::FLAG_AMS_ALLOWED)) {
		LOG_ERROR("TlsConnectInfo: the target didn't allow AMS");
		throw std::runtime_error("TlsConnectInfo: AMS not allowed");
	}
	LOG_VERBOSE("TlsConnectInfo: connected to '"
		    << response.hostname << "' (" << response.netId << ")");
}

bool TlsSocket::Retry(const int error, const Deadline *const deadline) const
{
	switch (error) {
	case SSL_ERROR_WANT_READ:
		return Await(m_Socket, false, deadline);

	case SSL_ERROR_WANT_WRITE:
		return Await(m_Socket, true, deadline);

	case SSL_ERROR_ZERO_RETURN:
		throw std::runtime_error("TLS: connection closed by remote");

	default:
		/**
		 * Without a close_notify, the end of the connection is an
		 * error to OpenSSL, or nothing at all is queued.
		 */
		const auto queued = ERR_peek_error();
		if (!queued || (SSL_R_UNEXPECTED_EOF_WHILE_READING ==
				ERR_GET_REASON(queued))) {
			ERR_clear_error();
			throw std::runtime_error(
				"TLS: connection closed by remote");
		}
		throw std::runtime_error("TLS: " + ErrorString());
	}
}

void TlsSocket::ReadAll(uint8_t *buffer, size_t length,
			const Deadline *const deadline) const
{
	while (length) {
		int status;
		int error;
		{
			std::lock_guard<std::mutex> lock(m_SslMutex);
			ERR_clear_error();
			status = SSL_read(
				m_Ssl.get(), buffer,
				static_cast<int>(std::min<size_t>(
					length,
					std::numeric_limits<int>::max())));
			error = SSL_get_error(m_Ssl.get(), status);
		}
		if (status > 0) {
			buffer += status;
			length -= static_cast<size_t>(status);
		} else if (!Retry(error, deadline)) {
			LOG_ERROR(
				"TlsConnectInfo: no response from the target");
			throw TimeoutEx("TlsConnectInfo timeout");
		}
	}
}

void TlsSocket::WriteAll(const std::vector<uint8_t> &data,
			 const Deadline *const deadline) const
{
	for (;;) {
		int status;
		int error;
		{
			std::lock_guard<std::mutex> lock(m_SslMutex);
			ERR_clear_error();
			status = SSL_write(m_Ssl.get(), data.data(),
					   static_cast<int>(data.size()));
			error = SSL_get_error(m_Ssl.get(), status);
		}
		if (status > 0) {
			return;
		}
		if (!Retry(error, deadline)) {
			LOG_ERROR("TlsConnectInfo: sending timed out");
			throw TimeoutEx("TlsConnectInfo timeout");
		}
	}
}

AoEHeader TlsSocket::ReadHeader() const
{
	/** without an AMS/TCP header, the AoEHeader has the only length */
	AoEHeader header;
	Read(&header, sizeof(header));
	return header;
}

size_t TlsSocket::ReadSome(uint8_t *const buffer, const size_t maxBytes,
			   timeval *const timeout) const
{
	const auto length = static_cast<int>(std::min<size_t>(
		maxBytes,
		static_cast<size_t>(std::numeric_limits<int>::max())));
	for (;;) {
		int status;
		int error;
		{
			std::lock_guard<std::mutex> lock(m_SslMutex);
			ERR_clear_error();
			status = SSL_read(m_Ssl.get(), buffer, length);
			error = SSL_get_error(m_Ssl.get(), status);
		}
		if (status > 0) {
			return static_cast<size_t>(status);
		}
		if (SSL_ERROR_WANT_READ == error) {
			/** like Socket::read(), Select() throws on timeout */
			if (!Select(timeout)) {
				return 0;
			}
		} else {
			Retry(error, nullptr);
		}
	}
}

bool TlsSocket::Write(Frame &frame) const
{
	/** the TLS records of one frame must not interleave with others */
	std::lock_guard<std::mutex> frameLock(m_WriteMutex);
	if (frame.size() >
	    static_cast<size_t>(std::numeric_limits<int>::max())) {
		LOG_ERROR("frame length: "
			  << frame.size() << " exceeds maximum length for TLS");
		return false;
	}
	for (;;) {
		int status;
		int error;
		{
			std::lock_guard<std::mutex> lock(m_SslMutex);
			ERR_clear_error();
			/** OpenSSL writes all of it, or nothing */
			status = SSL_write(m_Ssl.get(), frame.data(),
					   static_cast<int>(frame.size()));
			error = SSL_get_error(m_Ssl.get(), status);
		}
		if (status > 0) {
			return true;
		}
		if ((SSL_ERROR_WANT_WRITE == error) ||
		    (SSL_ERROR_WANT_READ == error)) {
			Await(m_Socket, SSL_ERROR_WANT_WRITE == error, nullptr);
		} else {
			LOG_ERROR("TLS write failed: " << ErrorString());
			return false;
		}
	}
}

void TlsSocket::ShutdownWrite()
{
	{
		std::lock_guard<std::mutex> lock(m_SslMutex);
		if (m_Established) {
			/** send close_notify, best effort, the socket is
			 * non-blocking
			 */
			ERR_clear_error();
			SSL_shutdown(m_Ssl.get());
		}
	}
	AmsSocket::ShutdownWrite();
}

void TlsSocket::Validate(const TlsConfig &config)
{
	switch (config.mode) {
	case TlsConfig::Mode::SHARED_CA:
		if (config.certFile.empty() || config.caFile.empty()) {
			throw std::invalid_argument(
				"shared CA needs a certificate and the CA");
		}
		return;

	case TlsConfig::Mode::SELF_SIGNED:
		if (config.certFile.empty()) {
			throw std::invalid_argument(
				"self-signed needs a certificate");
		}
		if (config.fingerprint.empty()) {
			throw std::invalid_argument(
				"self-signed needs the fingerprint of the target");
		}
		if (32 != bhf::ads::ParseHex(config.fingerprint).size()) {
			throw std::invalid_argument(
				"fingerprint must be a SHA-256 hash");
		}
		if (config.username.empty() && !config.password.empty()) {
			throw std::invalid_argument(
				"password without username");
		}
		return;

	default:
		throw std::invalid_argument("not a Secure ADS mode");
	}
}

/**
 * OpenSSL's own socket BIO uses write(), so a target, that closed the
 * connection, would kill the process with SIGPIPE. This one sends with
 * MSG_NOSIGNAL, where available.
 */
BIO_METHOD *TlsSocket::BioMethod()
{
	static BIO_METHOD *const method = []() {
		const auto m =
			BIO_meth_new(BIO_get_new_index() | BIO_TYPE_SOURCE_SINK,
				     "AdsLib socket");
		if (m) {
			BIO_meth_set_write(m, BioWrite);
			BIO_meth_set_read(m, BioRead);
			BIO_meth_set_ctrl(m, BioCtrl);
		}
		return m;
	}();
	return method;
}

int TlsSocket::BioWrite(BIO *const bio, const char *const buffer,
			const int length)
{
	BIO_clear_retry_flags(bio);
	const auto sock =
		static_cast<const TlsSocket *>(BIO_get_data(bio))->m_Socket;
	const auto status = send(sock, buffer, length, SEND_FLAGS);
	if (status >= 0) {
		return static_cast<int>(status);
	}
	switch (WSAGetLastError()) {
	case WSAEWOULDBLOCK:
	case EINTR:
		BIO_set_retry_write(bio);
		break;
	}
	return -1;
}

int TlsSocket::BioRead(BIO *const bio, char *const buffer, const int length)
{
	BIO_clear_retry_flags(bio);
	const auto sock =
		static_cast<const TlsSocket *>(BIO_get_data(bio))->m_Socket;
	const auto status = recv(sock, buffer, length, 0);
	/** 0 is the end of the connection */
	if (status >= 0) {
		return static_cast<int>(status);
	}
	switch (WSAGetLastError()) {
	case WSAEWOULDBLOCK:
	case EINTR:
		BIO_set_retry_read(bio);
		break;
	}
	return -1;
}

long TlsSocket::BioCtrl(BIO *, const int cmd, long, void *)
{
	/** OpenSSL flushes after each record, but we don't buffer anything */
	return (BIO_CTRL_FLUSH == cmd) ? 1 : 0;
}
