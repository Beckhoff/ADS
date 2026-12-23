// SPDX-License-Identifier: MIT
/**
   Copyright (c) Beckhoff Automation GmbH & Co. KG
 */

#include <AdsLib.h>

#include "AdsDevice.h"
#include "AdsNotificationOOI.h"
#include "AmsConnection.h"
#include "AmsRouter.h"
#include "Frame.h"
#include "NotificationDispatcher.h"
#include "RingBuffer.h"
#include "SymbolAccess.h"
#include "SysServAccess.h"
#include "wrap_endian.h"
#if defined(BHF_ADS_TLS)
#include "TlsSocket.h"

#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <vector>

#include <fructose/fructose.h>
using namespace fructose;

struct TestAmsAddr : test_base<TestAmsAddr> {
	std::ostream &out;

	TestAmsAddr(std::ostream &outstream)
		: out(outstream)
	{
	}

	void testAmsAddrCompare(const std::string &)
	{
		static const AmsAddr testee{ AmsNetId{ 192, 168, 0, 231, 1, 1 },
					     1000 };
		static const AmsAddr lower_last{
			AmsNetId{ 192, 168, 0, 231, 1, 0 }, 1000
		};
		static const AmsAddr lower_middle{
			AmsNetId{ 192, 168, 0, 1, 1, 1 }, 1000
		};
		static const AmsAddr lower_port{
			AmsNetId{ 192, 168, 0, 231, 1, 1 }, 999
		};

		fructose_assert(lower_last < testee);
		fructose_assert(lower_middle < testee);
		fructose_assert(lower_port < testee);
		fructose_assert(!(testee < lower_last));
		fructose_assert(!(testee < lower_middle));
		fructose_assert(!(testee < lower_port));
		fructose_assert(!(testee < testee));
	}
};

struct TestIpV4 : test_base<TestIpV4> {
	std::ostream &out;

	TestIpV4(std::ostream &outstream)
		: out(outstream)
	{
	}

	void testComparsion(const std::string &)
	{
		static const IpV4 testee{ "192.168.0.1" };
		static const IpV4 localhost{ "localhost" };
		static const IpV4 lower{ "192.167.0.1" };
		static const IpV4 higher{ "193.0.0.0" };

		fructose_assert_eq(0xC0A80001, testee.value);
		fructose_assert_eq(0x7F000001U, localhost.value);
		fructose_assert_eq(0xC0A70001, lower.value);
		fructose_assert_eq(0xC1000000, higher.value);
		fructose_assert_exception(IpV4{ "192.168.0." },
					  std::runtime_error); // too short
		fructose_assert_exception(IpV4{ "0.0.0.257" },
					  std::runtime_error); // too high
		fructose_assert_exception(IpV4{ "-1.0.0.254" },
					  std::runtime_error); // too low
		fructose_assert_exception(IpV4{ "192.d.0.254" },
					  std::runtime_error); // invalid
		fructose_assert(lower < testee);
		fructose_assert(testee < higher);
	}
};

struct TestRingBuffer : test_base<TestRingBuffer> {
	static const int NUM_TEST_LOOPS = 1024;
	std::ostream &out;

	TestRingBuffer(std::ostream &outstream)
		: out(outstream)
	{
	}

	void testBytesFree(const std::string &)
	{
		RingBuffer testee{ 1 };
		const auto data = testee.write;
		fructose_assert(0 == testee.BytesAvailable());
		fructose_assert(1 == testee.BytesFree());
		fructose_assert(testee.write == testee.read);

		*testee.write = 0xA5;
		testee.Write(1);
		fructose_assert(1 == testee.BytesAvailable());
		fructose_assert(0 == testee.BytesFree());
		fructose_assert(0xA5 == *testee.read);
		fructose_assert(data + 1 == testee.write);

		testee.ReadFromLittleEndian<uint8_t>();
		fructose_assert(0 == testee.BytesAvailable());
		fructose_assert(1 == testee.BytesFree());
		fructose_assert(testee.write == testee.read);

		*testee.write = 0x5A;
		testee.Write(1);
		fructose_assert(1 == testee.BytesAvailable());
		fructose_assert(0 == testee.BytesFree());
		fructose_assert(0x5A == *testee.read);
	}

	void testWriteChunk(const std::string &)
	{
		RingBuffer testee{ 1 };

		for (int i = 0; i < NUM_TEST_LOOPS; ++i) {
			fructose_assert(1 == testee.WriteChunk());
			testee.Write(1);
			fructose_assert(0 == testee.WriteChunk());
			testee.ReadFromLittleEndian<uint8_t>();
		}
	}
};

struct TestSymbolEntry : test_base<TestSymbolEntry> {
	std::ostream &out;

	union TestBuffer {
		AdsSymbolEntry header;
		uint8_t raw[128];
	};

	static TestBuffer CreateTestBuffer(const uint32_t entryLength = 0)
	{
		TestBuffer b;
		memset(&b, 0, sizeof(b));
		b.header.entryLength = bhf::ads::htole<uint32_t>(entryLength);
		return b;
	}

	TestSymbolEntry(std::ostream &outstream)
		: out(outstream)
	{
	}

	void testAllEmptyStrings(const std::string &)
	{
		const auto testData =
			CreateTestBuffer(sizeof(AdsSymbolEntry) + 3);
		const auto allEmpty = bhf::ads::SymbolEntry::Parse(
			testData.raw, sizeof(AdsSymbolEntry) + 3);
		fructose_assert(allEmpty.second.name.empty());
		fructose_assert(allEmpty.second.typeName.empty());
		fructose_assert(allEmpty.second.comment.empty());
	}

	void testBufferTooShort(const std::string &)
	{
		const auto testData = CreateTestBuffer();
		// Buffer too short to hold header
		for (size_t i = 0; i < sizeof(testData.header); ++i) {
			fructose_assert_exception(
				bhf::ads::SymbolEntry::Parse(testData.raw, i),
				AdsException);
		}
	}

	void testCommentLengthLargerThanBuffer(const std::string &)
	{
		auto testData = CreateTestBuffer(sizeof(TestBuffer));
		testData.header.commentLength = bhf::ads::htole<uint16_t>(
			sizeof(testData) - sizeof(AdsSymbolEntry));
		fructose_assert_exception(
			bhf::ads::SymbolEntry::Parse(testData.raw,
						     sizeof(testData)),
			AdsException);
	}

	void testCommentLengthOverflow(const std::string &)
	{
		auto testData = CreateTestBuffer(sizeof(TestBuffer));
		testData.header.commentLength = bhf::ads::htole<uint16_t>(
			std::numeric_limits<uint16_t>::max());
		fructose_assert_exception(
			bhf::ads::SymbolEntry::Parse(testData.raw,
						     sizeof(testData)),
			AdsException);
	}

	void testCommentOnly(const std::string &)
	{
		auto testData = CreateTestBuffer(sizeof(AdsSymbolEntry) + 4);
		testData.header.commentLength = bhf::ads::htole<uint16_t>(1);
		testData.raw[sizeof(AdsSymbolEntry) + 2] = 'x';
		const auto onlyComment = bhf::ads::SymbolEntry::Parse(
			testData.raw, sizeof(testData));
		fructose_assert(onlyComment.second.name.empty());
		fructose_assert(onlyComment.second.typeName.empty());
		fructose_assert(onlyComment.second.comment == "x");
	}

	void testEntryLengthLargerThanBuffer(const std::string &)
	{
		auto testData = CreateTestBuffer(sizeof(TestBuffer) + 1);
		testData.header.nameLength = bhf::ads::htole<uint16_t>(1);
		testData.raw[sizeof(AdsSymbolEntry) + 0] = 'n'; // name string
		testData.header.typeLength = bhf::ads::htole<uint16_t>(1);
		testData.raw[sizeof(AdsSymbolEntry) + 2] = 't'; // type string
		testData.header.commentLength = bhf::ads::htole<uint16_t>(1);
		testData.raw[sizeof(AdsSymbolEntry) + 4] =
			'n'; // comment string
		fructose_assert_exception(
			bhf::ads::SymbolEntry::Parse(testData.raw,
						     sizeof(testData)),
			AdsException);
	}

	void testEntryLengthOverflow(const std::string &)
	{
		const auto testData =
			CreateTestBuffer(std::numeric_limits<uint32_t>::max());
		fructose_assert_exception(
			bhf::ads::SymbolEntry::Parse(testData.raw,
						     sizeof(testData)),
			AdsException);
	}

	void testEntryLengthTooShort(const std::string &)
	{
		auto testData = CreateTestBuffer();
		// entryLength too short to hold header and three empty NUL terminated strings
		for (uint32_t i = 0; i < sizeof(testData.header) + 3; ++i) {
			testData.header.entryLength =
				bhf::ads::htole<uint32_t>(i);
			fructose_assert_exception(
				bhf::ads::SymbolEntry::Parse(testData.raw,
							     sizeof(testData)),
				AdsException);
		}
	}

	void testNameLengthLargerThanBuffer(const std::string &)
	{
		auto testData = CreateTestBuffer(sizeof(TestBuffer));
		testData.header.nameLength = bhf::ads::htole<uint16_t>(
			sizeof(testData) - sizeof(AdsSymbolEntry));
		fructose_assert_exception(
			bhf::ads::SymbolEntry::Parse(testData.raw,
						     sizeof(testData)),
			AdsException);
	}

	void testNameLengthOverflow(const std::string &)
	{
		auto testData = CreateTestBuffer(sizeof(TestBuffer));
		testData.header.nameLength = bhf::ads::htole<uint16_t>(
			std::numeric_limits<uint16_t>::max());
		fructose_assert_exception(
			bhf::ads::SymbolEntry::Parse(testData.raw,
						     sizeof(testData)),
			AdsException);
	}

	void testNameOnly(const std::string &)
	{
		auto testData = CreateTestBuffer(sizeof(AdsSymbolEntry) + 4);
		testData.header.nameLength = bhf::ads::htole<uint16_t>(1);
		testData.raw[sizeof(AdsSymbolEntry) + 0] = 'x';
		const auto onlyName = bhf::ads::SymbolEntry::Parse(
			testData.raw, sizeof(testData));
		fructose_assert(onlyName.second.name == "x");
		fructose_assert(onlyName.second.typeName.empty());
		fructose_assert(onlyName.second.comment.empty());
	}

	void testTypeLengthLargerThanBuffer(const std::string &)
	{
		auto testData = CreateTestBuffer(sizeof(TestBuffer));
		testData.header.typeLength = bhf::ads::htole<uint16_t>(
			sizeof(testData) - sizeof(AdsSymbolEntry));
		fructose_assert_exception(
			bhf::ads::SymbolEntry::Parse(testData.raw,
						     sizeof(testData)),
			AdsException);
	}

	void testTypeLengthOverflow(const std::string &)
	{
		auto testData = CreateTestBuffer(sizeof(TestBuffer));
		testData.header.typeLength = bhf::ads::htole<uint16_t>(
			std::numeric_limits<uint16_t>::max());
		fructose_assert_exception(
			bhf::ads::SymbolEntry::Parse(testData.raw,
						     sizeof(testData)),
			AdsException);
	}

	void testTypeOnly(const std::string &)
	{
		auto testData = CreateTestBuffer(sizeof(AdsSymbolEntry) + 4);
		testData.header.typeLength = bhf::ads::htole<uint16_t>(1);
		testData.raw[sizeof(AdsSymbolEntry) + 1] = 'x';
		const auto onlyType = bhf::ads::SymbolEntry::Parse(
			testData.raw, sizeof(testData));
		fructose_assert(onlyType.second.name.empty());
		fructose_assert(onlyType.second.typeName == "x");
		fructose_assert(onlyType.second.comment.empty());
	}
};

struct TestEndian : test_base<TestEndian> {
	void testLreal(const std::string &)
	{
		// The ADS LREAL -1.5 in little-endian IEEE 754 format.
		const uint8_t bytes[] = { 0, 0, 0, 0, 0, 0, 0xf8, 0xbf };
		const auto encoded = bhf::ads::htole(-1.5);
		static_assert(sizeof(encoded) == sizeof(bytes), "LREAL size");
		fructose_assert_eq(-1.5, bhf::ads::letoh<double>(bytes));
		fructose_assert(!std::memcmp(&encoded, bytes, sizeof(encoded)));
	}

	void testPackedHeaderLength(const std::string &)
	{
		const uint8_t bytes[] = { 0, 0, 0x78, 0x56, 0x34, 0x12 };
		// The four-byte length starts two bytes into this packed header.
		alignas(uint32_t) const AmsTcpHeader header{ bytes };
		fructose_assert_eq(0x12345678u, header.length());
	}

	void testUnalignedTimestamp(const std::string &)
	{
		alignas(uint64_t)
			const uint8_t bytes[] = { 0,	0x21, 0x43, 0x65, 0x87,
						  0xcd, 0xab, 0xdb, 0x01 };
		const auto timestamp = UINT64_C(0x01dbabcd87654321);
		const auto encoded = bhf::ads::htole(timestamp);
		fructose_assert_eq(timestamp,
				   bhf::ads::letoh<uint64_t>(bytes + 1));
		fructose_assert(
			!std::memcmp(&encoded, bytes + 1, sizeof(encoded)));
	}
};

struct TestFrame : test_base<TestFrame> {
	std::ostream &out;

	TestFrame(std::ostream &outstream)
		: out(outstream)
	{
	}

	/** pop() used to bound itself by capacity(), which stays at the size
	 * of the allocation, so a drained frame kept reading from m_Pos.
	 */
	void testPopBeyondEnd(const std::string &)
	{
		const uint8_t data[] = { 1, 2, 3, 4, 5, 6, 7, 8 };
		Frame testee{ sizeof(data), data };

		fructose_assert(sizeof(data) == testee.size());
		fructose_assert(0x04030201 == testee.pop_letoh<uint32_t>());
		fructose_assert(4 == testee.size());
		fructose_assert(0x08070605 == testee.pop_letoh<uint32_t>());
		fructose_assert(0 == testee.size());

		/** empty now, but capacity() still reports the allocation */
		fructose_assert(sizeof(data) == testee.capacity());
		fructose_assert(0 == testee.pop_letoh<uint32_t>());
		fructose_assert(0 == testee.size());
	}

	void testPopLargerThanFrame(const std::string &)
	{
		const uint8_t data[] = { 1, 2 };
		Frame testee{ sizeof(data), data };

		/** a T that never fitted into the frame at all */
		fructose_assert(sizeof(data) == testee.size());
		fructose_assert(0 == testee.pop_letoh<uint32_t>());
		fructose_assert(0 == testee.size());
	}

	void testPopUnaligned(const std::string &)
	{
		const uint8_t data[] = { 'x', 0x78, 0x56, 0x34, 0x12 };
		Frame testee{ sizeof(data), data };
		testee.remove(1);
		fructose_assert_eq(0x12345678u, testee.pop_letoh<uint32_t>());
		fructose_assert(0 == testee.size());
	}
};

static size_t g_NumDispatched = 0;
static void DispatchCallback(const AmsAddr *, const AdsNotificationHeader *,
			     uint32_t)
{
	++g_NumDispatched;
}

static size_t g_NumEntered = 0;
static void ThrowingCallback(const AmsAddr *, const AdsNotificationHeader *,
			     uint32_t)
{
	if (1 == ++g_NumEntered) {
		throw std::runtime_error("notification callback failed");
	}
	++g_NumDispatched;
}

struct TestNotificationDispatcher : test_base<TestNotificationDispatcher> {
	static const uint32_t HNOTIFY = 0xdeadbeef;
	std::ostream &out;

	TestNotificationDispatcher(std::ostream &outstream)
		: out(outstream)
	{
	}

	static long NeverDelete(uint32_t, uint32_t)
	{
		return 0;
	}

	/** an AdsNotificationStream with a single stamp and a single sample.
	 * cbLength counts the stream from behind its own field, so it is the
	 * length AmsConnection stored for us minus that field.
	 */
	static std::vector<uint8_t> Payload(uint32_t cbLength,
					    uint32_t numStamps,
					    uint32_t numSamples,
					    uint32_t hNotify, uint32_t size)
	{
		const uint32_t words[] = {
			cbLength,   numStamps, 0,
			0, // timestamp
			numSamples, hNotify,   size,
		};
		std::vector<uint8_t> payload;
		for (const auto word : words) {
			const auto le = bhf::ads::htole(word);
			const auto pos = reinterpret_cast<const uint8_t *>(&le);
			payload.insert(payload.end(), pos, pos + sizeof(le));
		}
		return payload;
	}

	/** emulate AmsConnection::ReceiveNotification(), which stores the
	 * length in front of the payload
	 */
	static void Feed(RingBuffer &ring, const std::vector<uint8_t> &payload,
			 uint32_t length)
	{
		for (size_t i = 0; i < sizeof(length); ++i) {
			*ring.write = (length >> (8 * i)) & 0xFF;
			ring.Write(1);
		}
		for (uint32_t i = 0; i < length; ++i) {
			*ring.write = payload[i];
			ring.Write(1);
		}
	}

	/** one well formed stream carrying a single one byte sample */
	static void FeedGood(NotificationDispatcher &dispatcher)
	{
		auto good = Payload(0, 1, 1, HNOTIFY, 1);
		good.push_back(0xa5);
		const auto length = static_cast<uint32_t>(good.size());
		/** patch cbLength now that we know how long the stream is */
		const auto le = bhf::ads::htole(
			length - static_cast<uint32_t>(sizeof(uint32_t)));
		memcpy(good.data(), &le, sizeof(le));
		Feed(dispatcher.ring, good, length);
		dispatcher.Notify();
	}

	static bool WaitFor(const std::function<bool()> &done)
	{
		const auto deadline = std::chrono::steady_clock::now() +
				      std::chrono::seconds(2);
		while (std::chrono::steady_clock::now() < deadline) {
			if (done()) {
				return true;
			}
			std::this_thread::sleep_for(
				std::chrono::milliseconds(1));
		}
		return false;
	}

	/** Feed a malformed notification followed by a well formed one. The
	 * dispatcher has to skip exactly the bad one and still deliver the
	 * good one. Draining the ring is not a useful assertion on its own,
	 * it runs empty while the parser is still spinning through its loops.
	 */
	static bool Dispatch(uint32_t length, uint32_t numStamps,
			     uint32_t numSamples, uint32_t size)
	{
		NotificationDispatcher dispatcher{ NeverDelete };
		g_NumDispatched = 0;
		dispatcher.Emplace(HNOTIFY, std::make_shared<Notification>(
						    &DispatchCallback, 0, 1,
						    AmsAddr{}, 0));

		/** a stream too short to hold its own length never gets far
		 * enough for cbLength to be read
		 */
		const uint32_t cbLength =
			(length < sizeof(uint32_t)) ?
				0 :
				length -
					static_cast<uint32_t>(sizeof(uint32_t));
		Feed(dispatcher.ring,
		     Payload(cbLength, numStamps, numSamples, HNOTIFY, size),
		     length);
		dispatcher.Notify();

		FeedGood(dispatcher);

		return WaitFor([]() { return 1 == g_NumDispatched; }) &&
		       !dispatcher.ring.BytesAvailable();
	}

	/** The callback belongs to the user and runs on our thread, so a
	 * throw used to end the process through std::terminate. One failed
	 * callback must cost that notification and nothing else.
	 */
	void testThrowingCallback(const std::string &)
	{
		NotificationDispatcher dispatcher{ NeverDelete };
		g_NumDispatched = 0;
		g_NumEntered = 0;
		dispatcher.Emplace(HNOTIFY, std::make_shared<Notification>(
						    &ThrowingCallback, 0, 1,
						    AmsAddr{}, 0));

		FeedGood(dispatcher);
		FeedGood(dispatcher);

		/** the first callback threw, the second one has to arrive */
		fructose_assert(WaitFor([]() { return 1 == g_NumDispatched; }));
		fructose_assert(2 == g_NumEntered);
		fructose_assert(!dispatcher.ring.BytesAvailable());
	}

	void testTruncatedNotification(const std::string &)
	{
		/** a length below the stream header underflowed fullLength */
		fructose_assert(Dispatch(0, 0, 0, 0));
		fructose_assert(Dispatch(4, 0, 0, 0));
		fructose_assert(Dispatch(7, 0, 0, 0));
	}

	/** The counts below are deliberately not UINT32_MAX. Anything above
	 * zero is already more than fits and the parser bails on the first
	 * iteration, so the extra range buys no coverage. It only costs: if
	 * the bound regresses the parser runs one iteration per count and
	 * nothing can interrupt it, because ~NotificationDispatcher() joins
	 * the thread. 4G of those under qemu is a hung CI job rather than a
	 * red one.
	 */
	void testNumStampsTooBig(const std::string &)
	{
		fructose_assert(Dispatch(8, 0xffff, 0, 0));
	}

	void testNumSamplesTooBig(const std::string &)
	{
		fructose_assert(Dispatch(20, 1, 0xffff, 0));
	}

	void testSampleSizeTooBig(const std::string &)
	{
		/** a size is not a loop count, so UINT32_MAX is free here */
		fructose_assert(Dispatch(28, 1, 1, 0xffffffff));
	}

	void testEmptyNotification(const std::string &)
	{
		/** a well formed notification without any stamp */
		fructose_assert(Dispatch(8, 0, 0, 0));
	}
};

struct TestAmsResponse : test_base<TestAmsResponse> {
	std::ostream &out;

	TestAmsResponse(std::ostream &outstream)
		: out(outstream)
	{
	}

	/** AmsConnection::Write() publishes the invokeId and then releases
	 * the slot again when the send came up short. If Release() leaves
	 * the invokeId behind, GetPending() matches a late response against
	 * a slot whose request pointer is gone and ReceiveFrame() walks it.
	 */
	void testReleaseFreesTheSlot(const std::string &)
	{
		static const AmsAddr destination{};
		AmsRequest request{ destination, 30000, 2 };
		AmsResponse testee;

		testee.request.store(&request);
		testee.invokeId.store(0xdeadbeef);

		testee.Release();
		fructose_assert(nullptr == testee.request.load());
		fructose_assert(0 == testee.invokeId.load());
	}
};

struct TestTcpSocket : test_base<TestTcpSocket> {
	std::ostream &out;

	TestTcpSocket(std::ostream &outstream)
		: out(outstream)
	{
	}

	/** a TCP socket bound to an ephemeral port on the loopback interface */
	struct LoopbackPort {
		SOCKET sock;
		std::string address;

		LoopbackPort()
		{
			InitSocketLibrary();
			sockaddr_in addr;
			memset(&addr, 0, sizeof(addr));
			addr.sin_family = AF_INET;
			addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
			socklen_t length = sizeof(addr);
			sock = socket(AF_INET, SOCK_STREAM, 0);
			if ((INVALID_SOCKET == sock) ||
			    bind(sock, reinterpret_cast<sockaddr *>(&addr),
				 length) ||
			    getsockname(sock,
					reinterpret_cast<sockaddr *>(&addr),
					&length)) {
				throw std::system_error(WSAGetLastError(),
							std::system_category());
			}
			address = "127.0.0.1:" +
				  std::to_string(ntohs(addr.sin_port));
		}

		~LoopbackPort()
		{
			closesocket(sock);
			WSACleanup();
		}

		/** For up to backlog connections, the kernel completes the
		 * handshake without anyone calling accept().
		 */
		void Listen(int backlog)
		{
			if (listen(sock, backlog)) {
				throw std::system_error(WSAGetLastError(),
							std::system_category());
			}
		}

		/** take the next connection, to play the peer of a testee */
		SOCKET Accept() const
		{
			const SOCKET peer = accept(sock, nullptr, nullptr);
			if (INVALID_SOCKET == peer) {
				throw std::system_error(WSAGetLastError(),
							std::system_category());
			}
			return peer;
		}

		/** read until we got bytesToRead or the other side closed, keep
		 * the bytes in data, if given
		 */
		static size_t Read(SOCKET peer, size_t bytesToRead,
				   uint8_t *const data = nullptr)
		{
			char buffer[256];
			size_t total = 0;
			while (total < bytesToRead) {
				const auto chunk = static_cast<int>(std::min(
					sizeof(buffer), bytesToRead - total));
				const int bytesRead =
					recv(peer,
					     data ? reinterpret_cast<char *>(
							    data + total) :
						    buffer,
					     chunk, 0);
				if (bytesRead <= 0) {
					break;
				}
				total += bytesRead;
			}
			return total;
		}

		static void Send(SOCKET peer, const AoEHeader &header,
				 const void *payload, uint32_t length)
		{
			const AmsTcpHeader tcpHeader{ static_cast<uint32_t>(
				sizeof(header) + length) };
			send(peer, reinterpret_cast<const char *>(&tcpHeader),
			     static_cast<int>(sizeof(tcpHeader)), 0);
			send(peer, reinterpret_cast<const char *>(&header),
			     static_cast<int>(sizeof(header)), 0);
			send(peer, reinterpret_cast<const char *>(payload),
			     static_cast<int>(length), 0);
		}
	};

	/** TcpSocket keeps its descriptor to itself, but we want to know
	 * whether it is blocking.
	 */
	struct Testee : TcpSocket {
		Testee(const std::string &address, uint32_t connectTmms)
			: TcpSocket(bhf::ads::GetListOfAddresses(address).get(),
				    connectTmms)
		{
		}

		bool IsBlocking() const
		{
#if !(defined(_WIN32) && !defined(__CYGWIN__))
			return !(O_NONBLOCK & fcntl(m_Socket, F_GETFL));
#else
			/** Winsock has no way to read the mode back */
			return true;
#endif
		}
	};

	/** Linux drops the SYN for a listener whose backlog is full, so
	 * connecting there runs into our timeout. Other systems complete the
	 * handshake anyway or refuse it, which is why only Linux runs the
	 * tests using this.
	 */
	struct FullBacklog : LoopbackPort {
		std::vector<std::unique_ptr<Testee> > connections;

		FullBacklog()
		{
			Listen(0);
			/** how many connections a backlog of 0 takes is up to
			 * the kernel, the first timeout tells us it is full
			 */
			for (int i = 0; i < 16; ++i) {
				try {
					connections.push_back(
						std::make_unique<Testee>(
							address, 100));
				} catch (const Socket::TimeoutEx &) {
					return;
				}
			}
			throw std::runtime_error("backlog never filled up");
		}
	};

	/** we connect non-blocking, but everything else relies on getting a
	 * blocking socket, just like before
	 */
	void testConnect(const std::string &)
	{
		LoopbackPort server;
		server.Listen(1);

		const Testee testee{ server.address, 1000 };
		fructose_assert(testee.IsBlocking());
		fructose_assert_eq(0x7F000001U, testee.Connect());
	}

	/** a refused connect() has to fail right away, rather than waiting
	 * for the deadline or being mistaken for a timeout
	 */
	void testConnectRefused(const std::string &)
	{
		/** bound, but not listening, so the kernel refuses us */
		const LoopbackPort closed;

		const auto start = std::chrono::steady_clock::now();
		fructose_assert_exception(Testee(closed.address, 10000),
					  std::system_error);
		fructose_assert(std::chrono::steady_clock::now() - start <
				std::chrono::seconds(5));
	}

	/** Once the peer closed the connection our writes start to fail. That
	 * has to be an error we can return, a SIGPIPE would kill the process
	 * and with it this test.
	 */
	void testWriteAfterPeerClosed(const std::string &)
	{
		LoopbackPort server;
		server.Listen(1);

		const Testee testee{ server.address, 1000 };
		closesocket(server.Accept());

		Frame frame{ 64 };
		frame.prepend(uint32_t{ 0 });
		size_t written = frame.size();
		for (int i = 0; written && (i < 100); ++i) {
			std::this_thread::sleep_for(
				std::chrono::milliseconds(10));
			written = testee.write(frame);
		}
		fructose_assert_eq(0U, written);
	}

	/** A peer can reset the connection instead of closing it, e.g. when it
	 * crashed. Reading has to fail then, too, instead of returning nothing
	 * for us to try again. Windows reports the reset again and again.
	 */
	void testReadAfterPeerReset(const std::string &)
	{
		LoopbackPort server;
		server.Listen(1);

		const Testee testee{ server.address, 1000 };
		const SOCKET peer = server.Accept();
		const linger reset{ 1, 0 };
		setsockopt(peer, SOL_SOCKET, SO_LINGER,
			   reinterpret_cast<const char *>(&reset),
			   sizeof(reset));
		closesocket(peer);

		uint8_t buffer[1];
		fructose_assert_exception(testee.read(buffer, sizeof(buffer),
						      nullptr),
					  std::runtime_error);
	}

	void testConnectTimeout(const std::string &)
	{
		const FullBacklog server;

		const auto start = std::chrono::steady_clock::now();
		fructose_assert_exception(Testee(server.address, 200),
					  Socket::TimeoutEx);
		const auto elapsed = std::chrono::steady_clock::now() - start;
		fructose_assert(elapsed >= std::chrono::milliseconds(200));
		fructose_assert(elapsed < std::chrono::seconds(5));
	}

	/** the timeout has to make it from each public interface down to the
	 * socket and come back as an ADS error code
	 */
	void testConnectTimeoutApi(const std::string &)
	{
		static const AmsNetId netId{ 192, 168, 0, 231, 1, 1 };
		const FullBacklog server;
		bhf::ads::GatewayConfig gw{ server.address };
		gw.connectTmms = 100;

		fructose_assert_eq(ADSERR_CLIENT_SYNCTIMEOUT,
				   bhf::ads::AddLocalRoute(netId, gw));
		fructose_assert_eq(ADSERR_CLIENT_SYNCTIMEOUT,
				   AdsAddRouteEx(netId, server.address.c_str(),
						 100));
		try {
			const AdsDevice device{ gw, netId, AMSPORT_R0_PLC_TC3 };
			fructose_fail("AdsDevice connected to a full backlog");
		} catch (const AdsException &ex) {
			fructose_assert_eq(ADSERR_CLIENT_SYNCTIMEOUT,
					   ex.errorCode);
		}
	}
};

struct TestAmsConnection : test_base<TestAmsConnection> {
	std::ostream &out;

	TestAmsConnection(std::ostream &outstream)
		: out(outstream)
	{
#if defined(SIGPIPE)
		/** our fake peers write to testees, which might be gone */
		std::signal(SIGPIPE, SIG_IGN);
#endif
	}

	using LoopbackPort = TestTcpSocket::LoopbackPort;

	struct LocalRouter : Router {
		long GetLocalAddress(uint16_t port, AmsAddr *pAddr) override
		{
			*pAddr =
				AmsAddr{ AmsNetId{ 127, 0, 0, 1, 1, 1 }, port };
			return 0;
		}
	};

	struct Testee : AmsConnection {
		Testee(Router &router, const std::string &address)
			: AmsConnection(
				  router,
				  bhf::ads::GetListOfAddresses(address).get(),
				  bhf::ads::GatewayConfig{ address },
				  AmsNetId{})
		{
		}
	};

	static long ReadState(AmsConnection &testee, uint32_t tmms)
	{
		static const AmsAddr destination{
			AmsNetId{ 127, 0, 0, 1, 2, 1 }, 10000
		};
		AmsRequest request{ destination, Router::PORT_BASE,
				    AoEHeader::READ_STATE };
		return testee.AdsRequest(request, tmms);
	}

	static std::chrono::milliseconds Since(const Timepoint &start)
	{
		return std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now() - start);
	}

	/** A peer that closes the connection will never answer. The request
	 * waiting for it has to fail right away, not after its timeout. The
	 * same goes for every request after that.
	 */
	void testPeerClosedFailsRequests(const std::string &)
	{
		static const uint32_t TIMEOUT_MS = 5000;
		LoopbackPort server;
		server.Listen(1);
		LocalRouter router;
		Testee testee{ router, server.address };

		std::thread closingPeer([&]() {
			const SOCKET peer = server.Accept();
			LoopbackPort::Read(peer, sizeof(AmsTcpHeader) +
							 sizeof(AoEHeader));
			closesocket(peer);
		});

		auto start = std::chrono::steady_clock::now();
		fructose_assert_eq(GLOBALERR_TCP_SEND,
				   ReadState(testee, TIMEOUT_MS));
		fructose_assert(Since(start).count() < TIMEOUT_MS / 2);
		closingPeer.join();

		start = std::chrono::steady_clock::now();
		fructose_assert_eq(GLOBALERR_TCP_SEND,
				   ReadState(testee, TIMEOUT_MS));
		fructose_assert(Since(start).count() < TIMEOUT_MS / 2);
	}

	/** A peer that closes the connection in the middle of a response cut
	 * it off. The request it belongs to has to fail right away, too, and
	 * not wait for the rest of the response forever.
	 */
	void testPeerClosedInResponseFailsRequest(const std::string &)
	{
		static const uint32_t TIMEOUT_MS = 5000;
		LoopbackPort server;
		server.Listen(1);
		LocalRouter router;
		Testee testee{ router, server.address };

		std::thread closingPeer([&]() {
			const SOCKET peer = server.Accept();
			uint8_t frame[sizeof(AmsTcpHeader) + sizeof(AoEHeader)];
			LoopbackPort::Read(peer, sizeof(frame), frame);
			const AoEHeader request{ frame + sizeof(AmsTcpHeader) };

			// announce the response, but close before its payload
			const AoEHeader response{
				request.sourceAddr(), request.sourcePort(),
				request.targetAddr(), request.targetPort(),
				request.cmdId(),      sizeof(AoEResponseHeader),
				request.invokeId()
			};
			const AmsTcpHeader tcpHeader{
				sizeof(response) + sizeof(AoEResponseHeader)
			};
			send(peer, reinterpret_cast<const char *>(&tcpHeader),
			     static_cast<int>(sizeof(tcpHeader)), 0);
			send(peer, reinterpret_cast<const char *>(&response),
			     static_cast<int>(sizeof(response)), 0);
			closesocket(peer);
		});

		const auto start = std::chrono::steady_clock::now();
		fructose_assert_eq(GLOBALERR_TCP_SEND,
				   ReadState(testee, TIMEOUT_MS));
		fructose_assert(Since(start).count() < TIMEOUT_MS / 2);
		closingPeer.join();
	}

	/** play a peer, which adds and deletes notifications, until we close
	 * the connection
	 */
	static void
	AnswerNotifications(SOCKET peer,
			    std::promise<uint32_t> *deleted = nullptr)
	{
		uint32_t nextHandle = 1;
		uint8_t frame[sizeof(AmsTcpHeader) + sizeof(AoEHeader)];
		while (sizeof(frame) ==
		       LoopbackPort::Read(peer, sizeof(frame), frame)) {
			const AoEHeader request{ frame + sizeof(AmsTcpHeader) };
			uint32_t handle = 0;
			const bool isDelete =
				request.cmdId() ==
					AoEHeader::DEL_DEVICE_NOTIFICATION &&
				request.length() == sizeof(handle);
			auto data =
				isDelete ?
					reinterpret_cast<uint8_t *>(&handle) :
					nullptr;
			if (LoopbackPort::Read(peer, request.length(), data) !=
			    request.length()) {
				break;
			}

			// the result and for a new notification its handle
			const uint32_t payload[] = { 0, bhf::ads::htole(
								nextHandle) };
			uint32_t length = sizeof(payload[0]);
			if (AoEHeader::ADD_DEVICE_NOTIFICATION ==
			    request.cmdId()) {
				length = sizeof(payload);
				++nextHandle;
			}
			const AoEHeader response{
				request.sourceAddr(), request.sourcePort(),
				request.targetAddr(), request.targetPort(),
				request.cmdId(),      length,
				request.invokeId()
			};
			const AmsTcpHeader tcpHeader{ static_cast<uint32_t>(
				sizeof(response) + length) };
			send(peer, reinterpret_cast<const char *>(&tcpHeader),
			     static_cast<int>(sizeof(tcpHeader)), 0);
			send(peer, reinterpret_cast<const char *>(&response),
			     static_cast<int>(sizeof(response)), 0);
			send(peer, reinterpret_cast<const char *>(payload),
			     static_cast<int>(length), 0);
			if (isDelete && deleted) {
				deleted->set_value(bhf::ads::letoh(handle));
				deleted = nullptr;
			}
		}
	}

	static void IgnoreNotification(const AmsAddr *,
				       const AdsNotificationHeader *, uint32_t)
	{
	}

	/** Deleting a route destroys its connection, but our port keeps the
	 * notifications we added through it. Deleting them later, one by one
	 * or by closing the port, has to fail, instead of asking the destroyed
	 * connection to delete them on the peer.
	 */
	void testDelRouteBeforeNotifications(const std::string &)
	{
		static const AmsNetId netId{ 127, 0, 0, 1, 102, 1 };
		LoopbackPort server;
		server.Listen(1);
		std::thread peer([&]() {
			const SOCKET s = server.Accept();
			AnswerNotifications(s);
			closesocket(s);
		});

		fructose_assert_eq(0, bhf::ads::AddLocalRoute(netId,
							      server.address));
		const long port = AdsPortOpenEx();
		const AmsAddr addr{ netId, AMSPORT_R0_PLC_TC3 };
		AdsNotificationAttrib attrib{};
		attrib.cbLength = sizeof(uint32_t);
		attrib.nTransMode = ADSTRANS_SERVERONCHA;
		attrib.nCycleTime = 1000000;
		uint32_t first = 0;
		uint32_t second = 0;
		fructose_assert_eq(0, AdsSyncAddDeviceNotificationReqEx(
					      port, &addr, 0x4020, 0, &attrib,
					      &IgnoreNotification, 0, &first));
		fructose_assert_eq(0, AdsSyncAddDeviceNotificationReqEx(
					      port, &addr, 0x4020, 4, &attrib,
					      &IgnoreNotification, 0, &second));
		fructose_assert(first != second);

		bhf::ads::DelLocalRoute(netId);
		peer.join();

		fructose_assert_eq(
			GLOBALERR_MISSING_ROUTE,
			AdsSyncDelDeviceNotificationReqEx(port, &addr, first));
		fructose_assert_eq(0, AdsPortCloseEx(port));
	}

	/** A request in flight keeps its connection. Deleting the route
	 * meanwhile must neither destroy the connection under the request nor
	 * fail it, the response still has to get through.
	 */
	void testDelRouteDuringRequest(const std::string &)
	{
		static const AmsNetId netId{ 127, 0, 0, 1, 103, 1 };
		LoopbackPort server;
		server.Listen(1);
		std::promise<void> requested;
		std::promise<void> deleted;
		auto routeDeleted = deleted.get_future();

		std::thread peer([&]() {
			const SOCKET s = server.Accept();
			uint8_t frame[sizeof(AmsTcpHeader) + sizeof(AoEHeader)];
			LoopbackPort::Read(s, sizeof(frame), frame);
			const AoEHeader request{ frame + sizeof(AmsTcpHeader) };
			requested.set_value();
			routeDeleted.wait();

			// the result, the ADS state and the device state
			const uint16_t payload[] = {
				0, 0, bhf::ads::htole<uint16_t>(ADSSTATE_RUN), 0
			};
			const AoEHeader response{
				request.sourceAddr(), request.sourcePort(),
				request.targetAddr(), request.targetPort(),
				request.cmdId(),      sizeof(payload),
				request.invokeId()
			};
			const AmsTcpHeader tcpHeader{ sizeof(response) +
						      sizeof(payload) };
			send(s, reinterpret_cast<const char *>(&tcpHeader),
			     static_cast<int>(sizeof(tcpHeader)), 0);
			send(s, reinterpret_cast<const char *>(&response),
			     static_cast<int>(sizeof(response)), 0);
			send(s, reinterpret_cast<const char *>(payload),
			     static_cast<int>(sizeof(payload)), 0);

			// wait for the close of the testee
			LoopbackPort::Read(s, 1);
			closesocket(s);
		});

		fructose_assert_eq(0, bhf::ads::AddLocalRoute(netId,
							      server.address));
		const long port = AdsPortOpenEx();
		const AmsAddr addr{ netId, AMSPORT_R0_PLC_TC3 };
		uint16_t adsState = 0;
		uint16_t devState = 0;
		auto status = std::async(std::launch::async, [&]() {
			return AdsSyncReadStateReqEx(port, &addr, &adsState,
						     &devState);
		});

		requested.get_future().wait();
		bhf::ads::DelLocalRoute(netId);
		deleted.set_value();

		fructose_assert_eq(0, status.get());
		fructose_assert_eq(ADSSTATE_RUN, adsState);
		peer.join();
		fructose_assert_eq(0, AdsPortCloseEx(port));
	}

	/** When we close a connection, we wait until the peer has seen that
	 * and closed its side, too.
	 */
	void testCloseWaitsForPeer(const std::string &)
	{
		LoopbackPort server;
		server.Listen(1);
		LocalRouter router;
		std::atomic<bool> peerAccepted{ false };
		std::atomic<bool> peerClosed{ false };
		std::thread slowPeer;
		{
			Testee testee{ router, server.address };
			slowPeer = std::thread([&]() {
				const SOCKET peer = server.Accept();
				peerAccepted = true;
				/** returns as soon as testee is done sending */
				LoopbackPort::Read(peer, 1);
				std::this_thread::sleep_for(
					std::chrono::milliseconds(20));
				peerClosed = true;
				closesocket(peer);
			});
			/** starting the peer must not count against the time
			 * testee waits for it
			 */
			while (!peerAccepted) {
				std::this_thread::sleep_for(
					std::chrono::milliseconds(1));
			}
		}
		fructose_assert(peerClosed);
		slowPeer.join();
	}

	/** A peer that keeps its side open must not hold us up for long. */
	void testCloseGivesUpOnSilentPeer(const std::string &)
	{
		LoopbackPort server;
		server.Listen(1);
		LocalRouter router;
		SOCKET silentPeer;
		Timepoint start;
		{
			Testee testee{ router, server.address };
			silentPeer = server.Accept();
			start = std::chrono::steady_clock::now();
		}
		const auto waited = Since(start).count();
		fructose_assert(waited >= 500);
		fructose_assert(waited < 5000);
		closesocket(silentPeer);
	}
};

struct TestAmsRouter : test_base<TestAmsRouter> {
	std::ostream &out;

	TestAmsRouter(std::ostream &outstream)
		: out(outstream)
	{
	}

	using LoopbackPort = TestTcpSocket::LoopbackPort;

	/** Routes through one gateway share its connection, but each AmsNetId
	 * counts its own AddRoute() calls. A route goes away, once deleted as
	 * often as added, the connection with the last route.
	 */
	void testRoutesShareConnection(const std::string &)
	{
		static const AmsNetId target{ 127, 0, 0, 1, 1, 1 };
		static const AmsNetId master{ 127, 0, 0, 1, 3, 1 };
		LoopbackPort server;
		server.Listen(1);
		std::thread peer([&]() {
			const SOCKET s = server.Accept();
			// until the testee closes
			LoopbackPort::Read(s, SIZE_MAX);
			closesocket(s);
		});

		{
			const bhf::ads::GatewayConfig gw{ server.address };
			AmsRouter testee;
			fructose_assert_eq(0, testee.AddRoute(target, gw));
			fructose_assert_eq(0, testee.AddRoute(master, gw));
			fructose_assert_eq(0, testee.AddRoute(target, gw));
			const std::weak_ptr<AmsConnection> connection =
				testee.GetConnection(target);
			fructose_assert(testee.GetConnection(master) ==
					connection.lock());

			testee.DelRoute(target);
			fructose_assert(!!testee.GetConnection(target));
			testee.DelRoute(target);
			fructose_assert(!testee.GetConnection(target));
			fructose_assert(!!testee.GetConnection(master));

			testee.DelRoute(master);
			fructose_assert(!testee.GetConnection(master));
			fructose_assert(connection.expired());
		}
		peer.join();
	}

	/** When the peer closes the connection, e.g. because the target
	 * restarted, adding one of its routes again has to give that route a
	 * new connection and keep its count. Other routes through the gateway
	 * follow, once they are added again, too, and the closed connection
	 * goes away with the last of them.
	 */
	void testAddRouteReconnects(const std::string &)
	{
		static const AmsNetId target{ 127, 0, 0, 1, 1, 1 };
		static const AmsNetId master{ 127, 0, 0, 1, 3, 1 };
		LoopbackPort server;
		server.Listen(1);
		std::promise<void> restart;
		auto restarting = restart.get_future();
		std::thread peer([&]() {
			// the target restarts and closes our first connection
			const SOCKET first = server.Accept();
			restarting.wait();
			closesocket(first);

			const SOCKET second = server.Accept();
			// until the testee closes
			LoopbackPort::Read(second, SIZE_MAX);
			closesocket(second);
		});

		bool reconnected = false;
		{
			const bhf::ads::GatewayConfig gw{ server.address };
			AmsRouter testee;
			fructose_assert_eq(0, testee.AddRoute(target, gw));
			fructose_assert_eq(0, testee.AddRoute(master, gw));
			const std::weak_ptr<AmsConnection> closed =
				testee.GetConnection(target);

			// once a request failed, we know the peer closed
			restart.set_value();
			const AmsAddr destination{ target, AMSPORT_R0_PLC_TC3 };
			AmsRequest request{ destination, testee.OpenPort(),
					    AoEHeader::READ_STATE };
			fructose_assert_eq(GLOBALERR_TCP_SEND,
					   testee.AdsRequest(request));

			fructose_assert_eq(0, testee.AddRoute(target, gw));
			const auto connection = testee.GetConnection(target);
			reconnected = connection &&
				      (connection != closed.lock());
			fructose_assert(reconnected);
			fructose_assert(testee.GetConnection(master) ==
					closed.lock());

			fructose_assert_eq(0, testee.AddRoute(master, gw));
			fructose_assert(testee.GetConnection(master) ==
					connection);
			fructose_assert(closed.expired());

			for (const auto &ams :
			     { target, target, master, master }) {
				fructose_assert(!!testee.GetConnection(ams));
				testee.DelRoute(ams);
			}
			fructose_assert(!testee.GetConnection(target));
			fructose_assert(!testee.GetConnection(master));
		}
		if (!reconnected) {
			// the peer still waits for a second connection
			const TcpSocket dummy{ bhf::ads::GetListOfAddresses(
						       server.address)
						       .get(),
					       1000 };
		}
		peer.join();
	}
};

struct TestAdsNotification : test_base<TestAdsNotification> {
	using LoopbackPort = TestTcpSocket::LoopbackPort;

	static AdsNotificationAttrib Attrib()
	{
		AdsNotificationAttrib attrib{};
		attrib.cbLength = sizeof(uint32_t);
		attrib.nTransMode = ADSTRANS_SERVERONCHA;
		attrib.nCycleTime = 1000000;
		return attrib;
	}

	struct Listener : LoopbackPort {
		Listener()
		{
			Listen(1);
		}
	};

	struct Peer {
		explicit Peer(AmsNetId netId)
			: device(listener.address, netId, AMSPORT_R0_PLC_TC3)
			, socket(listener.Accept())
			, thread([this]() {
				TestAmsConnection::AnswerNotifications(
					socket, &deleted);
				shutdown(socket, SHUT_WR);
			})
		{
		}
		~Peer()
		{
			shutdown(socket, SHUT_RDWR);
			thread.join();
			closesocket(socket);
		}

		Listener listener;
		AdsDevice device;
		SOCKET socket;
		std::promise<uint32_t> deleted;
		std::thread thread;

		// Send after registration returns, when the dispatcher knows the handle.
		void Notify(uint32_t hNotify, uint32_t value) const
		{
			AmsAddr client;
			const auto status = AdsGetLocalAddressEx(
				device.GetLocalPort(), &client);
			if (status) {
				throw AdsException(status);
			}
			const auto le = bhf::ads::htole(value);
			const auto pos = reinterpret_cast<const uint8_t *>(&le);
			// cbLength counts six words of headers and the sample
			auto payload = TestNotificationDispatcher::Payload(
				6 * sizeof(uint32_t) + sizeof(le), 1, 1,
				hNotify, sizeof(le));
			payload.insert(payload.end(), pos, pos + sizeof(le));
			const auto length =
				static_cast<uint32_t>(payload.size());
			const AoEHeader notification{
				client.netId,
				client.port,
				device.m_Addr.netId,
				device.m_Addr.port,
				AoEHeader::DEVICE_NOTIFICATION,
				length,
				0
			};
			LoopbackPort::Send(socket, notification, payload.data(),
					   length);
		}
	};

	static uint32_t Sample(const AdsNotificationHeader *header)
	{
		uint32_t value;
		memcpy(&value, header + 1, sizeof(value));
		return bhf::ads::letoh(value);
	}

	/** the value a callback passed on, 0 if it didn't within 2 seconds */
	static uint32_t Await(std::future<uint32_t> value)
	{
		if (std::future_status::ready !=
		    value.wait_for(std::chrono::seconds(2))) {
			return 0;
		}
		return value.get();
	}

	/** A callback can carry its state, instead of getting it through
	 * hUser. Each one has to get the notifications of its own handle.
	 */
	void testCallbacksCarryState(const std::string &)
	{
		static const AmsNetId netId{ 127, 0, 0, 1, 104, 1 };
		Peer peer{ netId };
		std::promise<uint32_t> first;
		std::promise<uint32_t> second;
		const AdsNotification a{
			peer.device, 0x4020, 0, Attrib(),
			[&first](const AmsAddr *,
				 const AdsNotificationHeader *header) {
				const auto sample = Sample(header);
				if (!sample) {
					throw std::runtime_error(
						"unexpected zero sample");
				}
				first.set_value(sample);
			}
		};
		const AdsNotification b{
			peer.device, 0x4020, 4, Attrib(),
			[&second](const AmsAddr *,
				  const AdsNotificationHeader *header) {
				second.set_value(Sample(header));
			}
		};
		peer.Notify(1, 0); // throwing must not cost the next sample
		peer.Notify(1, 0x11);
		peer.Notify(2, 0x22);
		fructose_assert_eq(0x11U, Await(first.get_future()));
		fructose_assert_eq(0x22U, Await(second.get_future()));
	}

	/** The route can go away while a callback is running. Its notification
	 * may then be the last owner of the dispatcher on which it runs.
	 */
	void testCallbackDeletesItself(const std::string &)
	{
		static const AmsNetId netId{ 127, 0, 0, 1, 105, 1 };
		struct Subscriber : Peer {
			using Peer::Peer;
			std::promise<uint32_t> completed;
			std::promise<AdsHandle> subscription;
		};
		auto owner = std::make_shared<Subscriber>(netId);
		std::weak_ptr<Subscriber> weak = owner;
		owner->subscription.set_value(owner->device.GetHandle(
			0x4020, 0, Attrib(),
			[weak](const AmsAddr *,
			       const AdsNotificationHeader *header) {
				if (const auto subscriber = weak.lock()) {
					auto notification =
						subscriber->subscription
							.get_future()
							.get();
					bhf::ads::DelLocalRoute(netId);
					notification.reset();
					subscriber->completed.set_value(
						Sample(header));
				}
			}));
		owner->Notify(1, 0x11);
		fructose_assert_eq(0x11U, Await(owner->completed.get_future()));
	}

	/** Unregistering must wait for user code that is still using its captures,
	 * even after the server has acknowledged the delete.
	 */
	void testDeleteWaitsForCallback(const std::string &)
	{
		static const AmsNetId netId{ 127, 0, 0, 1, 106, 1 };
		const uint32_t handle = 1;
		Peer peer{ netId };
		struct Progress {
			std::promise<void> entered;
			std::promise<void> left;
		};
		const auto progress = std::make_shared<Progress>();
		std::promise<void> release;
		const auto released = release.get_future().share();
		auto callbackLeft = progress->left.get_future();
		auto notification = std::make_unique<AdsNotification>(
			peer.device, 0x4020, 0, Attrib(),
			[progress, released](const AmsAddr *,
					     const AdsNotificationHeader *) {
				progress->entered.set_value();
				// Bound the wait even if the test fails before releasing us.
				released.wait_for(std::chrono::seconds(10));
				progress->left.set_value();
			});
		peer.Notify(handle, 0x11);
		fructose_assert(std::future_status::ready ==
				progress->entered.get_future().wait_for(
					std::chrono::seconds(2)));

		auto deleting = std::async(std::launch::async, [&]() {
			notification.reset();
			return callbackLeft.wait_for(std::chrono::seconds(0)) ==
			       std::future_status::ready;
		});
		const auto deleted = Await(peer.deleted.get_future());
		fructose_assert_eq(handle, deleted);
		if (handle == deleted) {
			// The port releases its lock after processing the reply and
			// erasing the handle. Only the local callback can now hold up deletion.
			fructose_assert_eq(ADSERR_CLIENT_REMOVEHASH,
					   AdsSyncDelDeviceNotificationReqEx(
						   peer.device.GetLocalPort(),
						   &peer.device.m_Addr,
						   handle));
			const auto pending = deleting.wait_for(
				std::chrono::milliseconds(100));
			fructose_assert(pending == std::future_status::timeout);
		}
		release.set_value();
		fructose_assert(deleting.get());
	}

	void testFailedRegistrationReleasesCallback(const std::string &)
	{
		static const AmsNetId netId{ 127, 0, 0, 1, 107, 1 };
		Peer peer{ netId };
		bhf::ads::DelLocalRoute(netId);
		std::weak_ptr<int> capture;
		try {
			auto state = std::make_shared<int>(0);
			capture = state;
			const AdsNotification notification{
				peer.device, 0x4020, 0, Attrib(),
				[state](const AmsAddr *,
					const AdsNotificationHeader *) {
					++*state;
				}
			};
			fructose_fail("subscribed through a deleted route");
		} catch (const AdsException &ex) {
			fructose_assert_eq(GLOBALERR_MISSING_ROUTE,
					   ex.errorCode);
		}
		fructose_assert(capture.expired());
	}

	void testPointerCallbackKeepsHandle(const std::string &)
	{
		static const AmsNetId netId{ 127, 0, 0, 1, 108, 1 };
		Peer peer{ netId };
		{
			const auto handle = peer.device.GetHandle(
				0x4020, 0, Attrib(),
				&TestAmsConnection::IgnoreNotification, 0);
			fructose_assert_eq(1U, *handle);
		}
		fructose_assert_eq(1U, Await(peer.deleted.get_future()));
	}
};

struct TestAmsSocket : test_base<TestAmsSocket> {
	std::ostream &out;

	TestAmsSocket(std::ostream &outstream)
		: out(outstream)
	{
	}

	/** frames, which contradict their AMS/TCP header, are skipped */
	void testReadHeader(const std::string &)
	{
		static const uint8_t data[] = { 1, 2, 3, 4 };
		std::vector<uint8_t> stream;
		const auto append = [&stream](const void *bytes, size_t count) {
			const auto begin = static_cast<const uint8_t *>(bytes);
			stream.insert(stream.end(), begin, begin + count);
		};
		const auto appendFrame = [&](uint32_t aoeLength,
					     uint32_t invokeId) {
			const AmsTcpHeader amsTcpHeader(sizeof(AoEHeader) +
							sizeof(data));
			const AoEHeader aoeHeader({}, 851, {}, 30000,
						  AoEHeader::READ_STATE,
						  aoeLength, invokeId);
			append(&amsTcpHeader, sizeof(amsTcpHeader));
			append(&aoeHeader, sizeof(aoeHeader));
			append(data, sizeof(data));
		};

		/** too short to be AoE */
		const AmsTcpHeader tooShort(sizeof(data));
		append(&tooShort, sizeof(tooShort));
		append(data, sizeof(data));
		appendFrame(sizeof(data) - 1, 1);
		appendFrame(sizeof(data), 2);

		TestTcpSocket::LoopbackPort server;
		server.Listen(1);
		const AmsSocket testee{
			bhf::ads::GetListOfAddresses(server.address).get(), 1000
		};
		const SOCKET peer = accept(server.sock, nullptr, nullptr);
		fructose_assert(INVALID_SOCKET != peer);
		fructose_assert(
			static_cast<int>(stream.size()) ==
			send(peer,
			     reinterpret_cast<const char *>(stream.data()),
			     static_cast<int>(stream.size()), 0));
		/** a testee, that reads too much, fails rather than hangs */
		closesocket(peer);

		fructose_assert_eq(2U, testee.ReadHeader().invokeId());
		uint8_t received[sizeof(data)];
		testee.Read(received, sizeof(received));
		fructose_assert(!memcmp(data, received, sizeof(data)));
	}
};

struct TestStartupState : test_base<TestStartupState> {
	using LoopbackPort = TestTcpSocket::LoopbackPort;
	using Bytes = std::vector<uint8_t>;

	// A normal ADS Read or Write, never a request to change the live state.
	static bool Answer(SOCKET peer, uint16_t command, const Bytes &expected,
			   const Bytes &reply)
	{
		uint8_t headers[sizeof(AmsTcpHeader) + sizeof(AoEHeader)];
		if (LoopbackPort::Read(peer, sizeof(headers), headers) !=
		    sizeof(headers)) {
			return false;
		}
		const AoEHeader request{ headers + sizeof(AmsTcpHeader) };
		Bytes payload(expected.size());
		if (request.cmdId() != command ||
		    request.targetPort() != 10000 ||
		    request.length() != expected.size() ||
		    LoopbackPort::Read(peer, payload.size(), payload.data()) !=
			    payload.size() ||
		    payload != expected) {
			return false;
		}
		const auto length = static_cast<uint32_t>(reply.size());
		const AoEHeader response{ request.sourceAddr(),
					  request.sourcePort(),
					  request.targetAddr(),
					  request.targetPort(),
					  command,
					  length,
					  request.invokeId() };
		LoopbackPort::Send(peer, response, reply.data(), length);
		return true;
	}

	void testStartupState(const std::string &)
	{
		LoopbackPort server;
		server.Listen(1);
		const bhf::ads::SysServAccess device{ server.address,
						      { 127, 0, 0, 1, 220, 1 },
						      0 };
		const SOCKET peer = server.Accept();
		auto served = std::async(std::launch::async, [peer]() {
			// Index group 220, offset 1, four-byte state in little endian.
			const Bytes read{ 220, 0, 0, 0, 1, 0, 0, 0, 4, 0, 0, 0 };
			auto write = read;
			write.insert(write.end(), { 5, 0, 0, 0 });
			const bool ok =
				Answer(peer, AoEHeader::READ, read,
				       { 0, 0, 0, 0, 4, 0, 0, 0, 15, 0, 0,
					 0 }) &&
				Answer(peer, AoEHeader::WRITE, write,
				       { 0, 0, 0, 0 }) &&
				Answer(peer, AoEHeader::READ, read,
				       { 0, 0, 0, 0, 2, 0, 0, 0, 15, 0 });
			closesocket(peer);
			return ok;
		});
		fructose_assert_eq(15u, device.GetStartupState());
		fructose_assert_eq(0L, device.SetStartupState(ADSSTATE_RUN));
		long status = ADSERR_NOERR;
		try {
			device.GetStartupState();
		} catch (const AdsException &ex) {
			status = ex.errorCode;
		}
		fructose_assert_eq(ADSERR_DEVICE_INVALIDDATA, status);
		fructose_assert(served.get());
	}
};

/** how the tests reach a target, they give up connecting after 5 s */
static bhf::ads::GatewayConfig Gateway(const std::string &address,
				       const bhf::ads::TlsConfig &tls,
				       const uint32_t connectTmms = 5000)
{
	bhf::ads::GatewayConfig gw{ address };
	gw.connectTmms = connectTmms;
	gw.tls = tls;
	return gw;
}

#if defined(BHF_ADS_TLS)
#if defined(MSG_NOSIGNAL)
static const int NO_SIGPIPE = MSG_NOSIGNAL;
#else
static const int NO_SIGPIPE = 0;
#endif

static uint16_t Le16(const uint8_t *const data)
{
	return static_cast<uint16_t>(data[0] | (data[1] << 8));
}

static uint32_t Le32(const uint8_t *const data)
{
	return static_cast<uint32_t>(Le16(data)) |
	       (static_cast<uint32_t>(Le16(data + 2)) << 16);
}

static void AppendLe(std::vector<uint8_t> &data, const uint32_t value,
		     const size_t bytes)
{
	for (size_t i = 0; i < bytes; ++i) {
		data.push_back(static_cast<uint8_t>(value >> (8 * i)));
	}
}

static void CheckOpenSsl(const bool ok, const std::string &what)
{
	if (!ok) {
		char text[256] = "unknown error";
		const auto error = ERR_get_error();
		if (error) {
			ERR_error_string_n(error, text, sizeof(text));
		}
		ERR_clear_error();
		throw std::runtime_error(what + " failed: " + text);
	}
}

/**
 * An ECDSA key and a certificate for it, saved together in one PEM file for
 * TlsConfig. Both are generated at runtime, so the repository carries no
 * private keys.
 */
struct TestCertificate {
	const std::string certFile;
	std::string fingerprint;
	std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key;
	std::unique_ptr<X509, decltype(&X509_free)> cert;

	/** signed by issuer, self-signed without one */
	TestCertificate(const std::string &name,
			TestCertificate *const issuer = nullptr,
			const bool isCa = false)
		: certFile("AdsLibUnitTest-" + name + ".pem")
		, key(EVP_PKEY_Q_keygen(nullptr, nullptr, "EC", "P-256"),
		      EVP_PKEY_free)
		, cert(X509_new(), X509_free)
	{
		CheckOpenSsl(key && cert, "creating a key and a certificate");
		X509 *const x509 = cert.get();
		X509 *const signer = issuer ? issuer->cert.get() : x509;
		/** OpenSSL 4 only returns a const X509_NAME from a certificate */
		const std::unique_ptr<X509_NAME, decltype(&X509_NAME_free)>
			subject{ X509_NAME_new(), X509_NAME_free };
		CheckOpenSsl(
			subject &&
				X509_NAME_add_entry_by_txt(
					subject.get(), "CN", MBSTRING_ASC,
					reinterpret_cast<const unsigned char *>(
						name.c_str()),
					-1, -1, 0) &&
				X509_set_version(x509, X509_VERSION_3) &&
				ASN1_INTEGER_set(X509_get_serialNumber(x509),
						 1) &&
				ASN1_TIME_set_string(X509_getm_notBefore(x509),
						     "20200101000000Z") &&
				ASN1_TIME_set_string(X509_getm_notAfter(x509),
						     "20991231235959Z") &&
				X509_set_pubkey(x509, key.get()) &&
				X509_set_subject_name(x509, subject.get()) &&
				X509_set_issuer_name(
					x509, X509_get_subject_name(signer)),
			"filling in the certificate");

		X509V3_CTX ctx;
		X509V3_set_ctx_nodb(&ctx);
		X509V3_set_ctx(&ctx, signer, x509, nullptr, nullptr, 0);
		X509_EXTENSION *const constraints = X509V3_EXT_conf_nid(
			nullptr, &ctx, NID_basic_constraints,
			isCa ? "critical,CA:TRUE" : "CA:FALSE");
		const bool added = constraints &&
				   X509_add_ext(x509, constraints, -1);
		X509_EXTENSION_free(constraints);
		CheckOpenSsl(added, "adding basic constraints");
		CheckOpenSsl(X509_sign(x509,
				       issuer ? issuer->key.get() : key.get(),
				       EVP_sha256()),
			     "X509_sign()");

		Save(certFile, [this](BIO *out) {
			return PEM_write_bio_X509(out, cert.get()) &&
			       PEM_write_bio_PrivateKey(out, key.get(), nullptr,
							nullptr, 0, nullptr,
							nullptr);
		});

		uint8_t sha256[EVP_MAX_MD_SIZE];
		unsigned int length = 0;
		CheckOpenSsl(X509_digest(x509, EVP_sha256(), sha256, &length),
			     "X509_digest()");
		static const char DIGITS[] = "0123456789abcdef";
		for (unsigned int i = 0; i < length; ++i) {
			fingerprint += DIGITS[sha256[i] >> 4];
			fingerprint += DIGITS[sha256[i] & 0xf];
		}
	}

	~TestCertificate()
	{
		std::remove(certFile.c_str());
	}

    private:
	template <typename Writer>
	static void Save(const std::string &file, const Writer write)
	{
		const std::unique_ptr<BIO, decltype(&BIO_free)> out{
			BIO_new_file(file.c_str(), "w"), BIO_free
		};
		CheckOpenSsl(out && write(out.get()), "writing '" + file + "'");
	}
};

/**
 * Plays a TwinCAT target for a single connection on the loopback interface:
 * plain ADS, or Secure ADS with a certificate. It answers READ_STATE with
 * adsState. All its waits end after 5 s, so a broken client can't hang
 * the test run. It parses the wire format by itself rather than with the code
 * under test, which would hide our own mistakes.
 */
struct FakeTarget : TestTcpSocket::LoopbackPort {
	struct Config {
		/** Our certificate, clients need one signed by ca, if set */
		TestCertificate *cert = nullptr;
		TestCertificate *ca = nullptr;
		/** our answer to the TlsConnectInfo of the client */
		uint8_t connectInfoError = 0;
		uint16_t connectInfoFlags =
			bhf::ads::TlsConnectInfo::FLAG_RESPONSE |
			bhf::ads::TlsConnectInfo::FLAG_AMS_ALLOWED;
		std::string name = "fake-target";
		ADSSTATE adsState = ADSSTATE_RUN;
		/** like TwinCAT, we speak exactly one TLS version */
		int tlsVersion = TLS1_2_VERSION;
	};

	/** what the client did, read it only after Join() */
	bool clientCertificate = false;
	int tlsVersion = 0;
	bool connectInfoReceived = false;
	uint16_t connectInfoFlags = 0;
	AmsNetId connectInfoNetId;
	size_t connectInfoHostnameLength = 0;
	std::string connectInfoHostname;
	std::string connectInfoUser;
	std::string connectInfoPassword;
	AmsNetId amsSource;
	size_t requests = 0;

	explicit FakeTarget(const Config &c)
		: config(c)
	{
		Listen(4);
		server = std::thread(&FakeTarget::Run, this);
	}

	~FakeTarget()
	{
		Join();
	}

	/** returns, when the client is gone */
	void Join()
	{
		if (server.joinable()) {
			server.join();
		}
	}

    private:
	const Config config;
	std::thread server;

	/** wait up to 5 s for fd to become readable */
	static bool Await(const SOCKET fd)
	{
		fd_set readable;
		FD_ZERO(&readable);
		FD_SET(fd, &readable);
		timeval timeout{ 5, 0 };
		return 0 < NATIVE_SELECT(fd + 1, &readable, nullptr, nullptr,
					 &timeout);
	}

	static void Read(const SOCKET fd, SSL *const ssl, uint8_t *buffer,
			 size_t length)
	{
		while (length) {
			int status = -1;
			if (ssl) {
				status = SSL_read(ssl, buffer,
						  static_cast<int>(length));
			} else if (Await(fd)) {
				status = static_cast<int>(recv(
					fd, reinterpret_cast<char *>(buffer),
					static_cast<int>(length), 0));
			}
			if (status <= 0) {
				throw std::runtime_error("connection closed");
			}
			buffer += status;
			length -= static_cast<size_t>(status);
		}
	}

	static void Write(const SOCKET fd, SSL *const ssl,
			  const std::vector<uint8_t> &data)
	{
		size_t done = 0;
		while (done < data.size()) {
			const auto length = data.size() - done;
			const auto status =
				ssl ? SSL_write(ssl, &data[done],
						static_cast<int>(length)) :
				      static_cast<int>(send(
					      fd,
					      reinterpret_cast<const char *>(
						      &data[done]),
					      static_cast<int>(length),
					      NO_SIGPIPE));
			if (status <= 0) {
				throw std::runtime_error("connection closed");
			}
			done += static_cast<size_t>(status);
		}
	}

	void Run()
	{
		SOCKET client = INVALID_SOCKET;
		try {
			if (Await(sock)) {
				client = accept(sock, nullptr, nullptr);
			}
			if (INVALID_SOCKET == client) {
				return;
			}
			if (config.cert) {
				ServeTls(client);
			} else {
				Serve(client, nullptr);
			}
		} catch (const std::exception &) {
			/** the client is gone, the test checks what it left */
		}
		closesocket(client);
	}

	void ServeTls(SOCKET &client)
	{
		/** a blocking socket for OpenSSL, which gives up after 5 s */
#if defined(_WIN32) && !defined(__CYGWIN__)
		const DWORD timeout = 5000;
#else
		const timeval timeout{ 5, 0 };
#endif
		setsockopt(client, SOL_SOCKET, SO_RCVTIMEO,
			   reinterpret_cast<const char *>(&timeout),
			   sizeof(timeout));

		const std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> ctx{
			SSL_CTX_new(TLS_server_method()), SSL_CTX_free
		};
		CheckOpenSsl(
			ctx &&
				SSL_CTX_set_min_proto_version(
					ctx.get(), config.tlsVersion) &&
				SSL_CTX_set_max_proto_version(
					ctx.get(), config.tlsVersion) &&
				SSL_CTX_use_certificate(
					ctx.get(), config.cert->cert.get()) &&
				SSL_CTX_use_PrivateKey(ctx.get(),
						       config.cert->key.get()),
			"setting up the server");
		if (config.ca) {
			CheckOpenSsl(X509_STORE_add_cert(
					     SSL_CTX_get_cert_store(ctx.get()),
					     config.ca->cert.get()),
				     "X509_STORE_add_cert()");
			SSL_CTX_set_verify(
				ctx.get(),
				SSL_VERIFY_PEER |
					SSL_VERIFY_FAIL_IF_NO_PEER_CERT,
				nullptr);
		} else {
			/** like TwinCAT with self-signed certificates, we ask for
			 * one without a way to verify it
			 */
			SSL_CTX_set_verify(ctx.get(), SSL_VERIFY_PEER,
					   [](int, X509_STORE_CTX *) {
						   return 1;
					   });
		}
		const std::unique_ptr<SSL, decltype(&SSL_free)> ssl{
			SSL_new(ctx.get()), SSL_free
		};
		CheckOpenSsl(ssl && SSL_set_fd(ssl.get(),
					       static_cast<int>(client)),
			     "SSL_new()");
		CheckOpenSsl(1 == SSL_accept(ssl.get()), "SSL_accept()");
		const std::unique_ptr<X509, decltype(&X509_free)> peer{
			SSL_get1_peer_certificate(ssl.get()), X509_free
		};
		clientCertificate = nullptr != peer;
		tlsVersion = SSL_version(ssl.get());
		Serve(client, ssl.get());
	}

	void Serve(const SOCKET client, SSL *const ssl)
	{
		if (ssl) {
			uint8_t info[64];
			Read(client, ssl, info, sizeof(info));
			const size_t length = Le16(info);
			const size_t userLen = info[12];
			const size_t pwdLen = info[13];
			/** set only, if the hostname continues after info */
			const size_t nameLen = Le16(&info[14]);
			const size_t nameRest = (nameLen > 32) ? nameLen - 32 :
								 0;
			if (sizeof(info) + nameRest + userLen + pwdLen !=
			    length) {
				throw std::runtime_error("bad TlsConnectInfo");
			}
			std::vector<uint8_t> hostname(&info[32], &info[64]);
			hostname.resize(32 + nameRest);
			Read(client, ssl, hostname.data() + 32, nameRest);
			std::vector<uint8_t> credentials(userLen + pwdLen);
			Read(client, ssl, credentials.data(),
			     credentials.size());
			connectInfoFlags = Le16(&info[2]);
			memcpy(connectInfoNetId.b, &info[6],
			       sizeof(connectInfoNetId.b));
			connectInfoHostnameLength = nameLen;
			connectInfoHostname.assign(
				reinterpret_cast<const char *>(hostname.data()),
				strnlen(reinterpret_cast<const char *>(
						hostname.data()),
					hostname.size()));
			connectInfoUser.assign(credentials.begin(),
					       credentials.begin() + userLen);
			connectInfoPassword.assign(credentials.begin() +
							   userLen,
						   credentials.end());
			connectInfoReceived = true;

			/** like TwinCAT, a long name continues after the info */
			const size_t responseNameLen = config.name.size() + 1;
			const size_t responseLength =
				sizeof(info) + ((responseNameLen > 32) ?
							responseNameLen - 32 :
							0);
			static const uint8_t TARGET_NETID[] = { 10, 20, 30,
								40, 1,	1 };
			std::vector<uint8_t> response;
			AppendLe(response, responseLength, 2);
			AppendLe(response, config.connectInfoFlags, 2);
			response.push_back(1);
			response.push_back(config.connectInfoError);
			response.insert(response.end(),
					std::begin(TARGET_NETID),
					std::end(TARGET_NETID));
			response.resize(14);
			AppendLe(response,
				 (responseNameLen > 32) ? responseNameLen : 0,
				 2);
			response.resize(32);
			response.insert(response.end(), config.name.begin(),
					config.name.end());
			response.resize(
				std::max(response.size() + 1, sizeof(info)));
			Write(client, ssl, response);
			if (config.connectInfoError ||
			    !(config.connectInfoFlags &
			      bhf::ads::TlsConnectInfo::FLAG_AMS_ALLOWED)) {
				return;
			}
		}

		for (;;) {
			uint8_t tcpHeader[6];
			uint8_t aoeHeader[32];
			if (!ssl) {
				Read(client, ssl, tcpHeader, sizeof(tcpHeader));
			}
			Read(client, ssl, aoeHeader, sizeof(aoeHeader));
			std::vector<uint8_t> data(Le32(&aoeHeader[20]));
			Read(client, ssl, data.data(), data.size());
			if (!ssl && (Le32(&tcpHeader[2]) !=
				     sizeof(aoeHeader) + data.size())) {
				throw std::runtime_error("bad AMS/TCP header");
			}
			memcpy(amsSource.b, &aoeHeader[8], sizeof(amsSource.b));

			std::vector<uint8_t> payload;
			if (4 == Le16(&aoeHeader[16])) {
				/** READ_STATE: result, ADS and device state */
				AppendLe(payload, 0, 4);
				AppendLe(payload, config.adsState, 2);
				AppendLe(payload, 0, 2);
			} else {
				AppendLe(payload, ADSERR_DEVICE_SRVNOTSUPP, 4);
			}

			std::vector<uint8_t> response;
			if (!ssl) {
				AppendLe(response, 0, 2);
				AppendLe(response,
					 static_cast<uint32_t>(
						 sizeof(aoeHeader) +
						 payload.size()),
					 4);
			}
			/** swap target and source, keep cmdId and invokeId */
			response.insert(response.end(), &aoeHeader[8],
					&aoeHeader[16]);
			response.insert(response.end(), &aoeHeader[0],
					&aoeHeader[8]);
			response.insert(response.end(), &aoeHeader[16],
					&aoeHeader[18]);
			AppendLe(response, 0x0005, 2);
			AppendLe(response,
				 static_cast<uint32_t>(payload.size()), 4);
			AppendLe(response, 0, 4);
			response.insert(response.end(), &aoeHeader[28],
					&aoeHeader[32]);
			response.insert(response.end(), payload.begin(),
					payload.end());
			Write(client, ssl, response);
			++requests;
		}
	}
};

struct TestTls : test_base<TestTls> {
	std::ostream &out;

	TestTls(std::ostream &outstream)
		: out(outstream)
	{
#if defined(SIGPIPE)
		/** the fake target writes to clients, which might be gone */
		std::signal(SIGPIPE, SIG_IGN);
#endif
	}

	static AmsNetId NetId(const uint8_t host)
	{
		return AmsNetId{ 192, 168, 0, host, 1, 1 };
	}

	static bhf::ads::TlsConfig SharedCa(const TestCertificate &client,
					    const TestCertificate &ca)
	{
		bhf::ads::TlsConfig tls;
		tls.mode = bhf::ads::TlsConfig::Mode::SHARED_CA;
		tls.certFile = client.certFile;
		tls.caFile = ca.certFile;
		tls.hostname = "unittest";
		return tls;
	}

	static bhf::ads::TlsConfig SelfSigned(const TestCertificate &client,
					      const std::string &fingerprint)
	{
		bhf::ads::TlsConfig tls;
		tls.mode = bhf::ads::TlsConfig::Mode::SELF_SIGNED;
		tls.certFile = client.certFile;
		tls.fingerprint = fingerprint;
		return tls;
	}

	void testConnectInfoEncode(const std::string &)
	{
		bhf::ads::TlsConnectInfo testee{};
		testee.flags = 0x1234;
		testee.version = 1;
		testee.netId = AmsNetId{ 192, 168, 0, 1, 1, 1 };
		testee.hostname = "host";
		testee.username = "user";
		testee.password = "pw";
		const auto data = testee.Encode();

		/** credentials follow with their NUL */
		fructose_assert_eq(size_t{ 64 + 5 + 3 }, data.size());
		fructose_assert_eq(72, Le16(&data[0]));
		fructose_assert_eq(0x1234, Le16(&data[2]));
		fructose_assert_eq(1, data[4]);
		fructose_assert_eq(0, data[5]);
		fructose_assert(!memcmp(testee.netId.b, &data[6], 6));
		fructose_assert_eq(5, data[12]);
		fructose_assert_eq(3, data[13]);
		for (size_t i = 14; i < 32; ++i) {
			fructose_assert_eq(0, data[i]);
		}
		fructose_assert(!memcmp("host", &data[32], 4));
		for (size_t i = 36; i < 64; ++i) {
			fructose_assert_eq(0, data[i]);
		}
		fructose_assert(!memcmp("user\0pw\0", &data[64], 8));

		/** without a user, there is no password either */
		testee.username.clear();
		const auto plain = testee.Encode();
		fructose_assert_eq(size_t{ 64 }, plain.size());
		fructose_assert_eq(64, Le16(&plain[0]));
		fructose_assert_eq(0, plain[12]);
		fructose_assert_eq(0, plain[13]);
	}

	void testConnectInfoLimits(const std::string &)
	{
		bhf::ads::TlsConnectInfo testee{};

		/** 31 characters and the NUL fit the fixed part */
		testee.hostname = std::string(31, 'h');
		const auto fits = testee.Encode();
		fructose_assert_eq(size_t{ 64 }, fits.size());
		fructose_assert_eq(0, Le16(&fits[14]));
		fructose_assert_eq(
			testee.hostname,
			std::string(reinterpret_cast<const char *>(&fits[32])));

		/** one more and the NUL continues after the fixed part */
		testee.hostname = std::string(32, 'h');
		const auto continues = testee.Encode();
		fructose_assert_eq(size_t{ 65 }, continues.size());
		fructose_assert_eq(65, Le16(&continues[0]));
		fructose_assert_eq(33, Le16(&continues[14]));
		fructose_assert_eq(testee.hostname,
				   std::string(reinterpret_cast<const char *>(
					   &continues[32])));

		/** the credentials follow the rest of the hostname */
		testee.hostname = std::string(40, 'h');
		testee.username = "user";
		testee.password = "pw";
		const auto credentials = testee.Encode();
		fructose_assert_eq(size_t{ 64 + 9 + 5 + 3 },
				   credentials.size());
		fructose_assert_eq(64 + 9 + 5 + 3, Le16(&credentials[0]));
		fructose_assert_eq(41, Le16(&credentials[14]));
		fructose_assert_eq(testee.hostname,
				   std::string(reinterpret_cast<const char *>(
					   &credentials[32])));
		fructose_assert((credentials.size() >= 81) &&
				!memcmp("user\0pw\0", &credentials[73], 8));
		testee.username.clear();
		testee.password.clear();

		/** TwinCAT refuses more than 1024 bytes with the NUL */
		testee.hostname = std::string(2000, 'h');
		const auto cut = testee.Encode();
		fructose_assert_eq(size_t{ 64 + 1024 - 32 }, cut.size());
		fructose_assert_eq(1024, Le16(&cut[14]));
		fructose_assert_eq(
			std::string(1023, 'h'),
			std::string(reinterpret_cast<const char *>(&cut[32])));
		testee.hostname.clear();

		/** userLen and pwdLen are one byte and include the NUL */
		testee.username = std::string(254, 'u');
		testee.password = std::string(254, 'p');
		const auto longest = testee.Encode();
		fructose_assert_eq(size_t{ 64 + 255 + 255 }, longest.size());
		fructose_assert_eq(64 + 255 + 255, Le16(&longest[0]));
		fructose_assert_eq(255, longest[12]);
		fructose_assert_eq(255, longest[13]);

		testee.username = std::string(255, 'u');
		fructose_assert_exception(testee.Encode(),
					  std::invalid_argument);
		testee.username = "u";
		testee.password = std::string(255, 'p');
		fructose_assert_exception(testee.Encode(),
					  std::invalid_argument);
	}

	void testConnectInfoDecode(const std::string &)
	{
		uint8_t data[bhf::ads::TlsConnectInfo::SIZE] = {};
		static const uint8_t netId[] = { 10, 20, 30, 40, 1, 1 };
		data[0] = 80;
		data[2] = 0x03;
		data[3] = 0x80;
		data[4] = 1;
		data[5] = 4;
		memcpy(&data[6], netId, sizeof(netId));
		/** a hostname of 32 characters leaves no room for a NUL */
		memset(&data[32], 'h', 32);

		const auto testee = bhf::ads::TlsConnectInfo::Decode(data);
		fructose_assert_eq(80, testee.length);
		fructose_assert_eq(0x8003, testee.flags);
		fructose_assert_eq(1, testee.version);
		fructose_assert_eq(4, testee.error);
		fructose_assert(!memcmp(netId, testee.netId.b, sizeof(netId)));
		fructose_assert_eq(0, testee.hostnameLength);
		fructose_assert_eq(std::string(32, 'h'), testee.hostname);

		/** a longer one continues after the fixed part */
		data[14] = 0x01;
		data[15] = 0x04;
		fructose_assert_eq(
			0x0401,
			bhf::ads::TlsConnectInfo::Decode(data).hostnameLength);
	}

	void testParseHex(const std::string &)
	{
		static const std::vector<uint8_t> expected{ 0x00, 0xa4, 0xcf,
							    0xff };
		fructose_assert(expected == bhf::ads::ParseHex("00a4cfff"));
		fructose_assert(expected == bhf::ads::ParseHex("00A4CFFF"));
		/** how fingerprints are often shown */
		fructose_assert(expected == bhf::ads::ParseHex("00:A4:CF:FF"));
		fructose_assert(expected == bhf::ads::ParseHex("00 a4 cf ff"));

		fructose_assert_exception(bhf::ads::ParseHex(""),
					  std::invalid_argument);
		fructose_assert_exception(bhf::ads::ParseHex(":"),
					  std::invalid_argument);
		fructose_assert_exception(bhf::ads::ParseHex("00a"),
					  std::invalid_argument);
		fructose_assert_exception(bhf::ads::ParseHex("0x00"),
					  std::invalid_argument);
		fructose_assert_exception(bhf::ads::ParseHex("g0"),
					  std::invalid_argument);
	}

	void testValidate(const std::string &)
	{
		using bhf::ads::TlsConfig;

		TlsConfig sharedCa;
		sharedCa.mode = TlsConfig::Mode::SHARED_CA;
		sharedCa.certFile = "cert.pem";
		fructose_assert_exception(TlsSocket::Validate(sharedCa),
					  std::invalid_argument);
		sharedCa.caFile = "ca.pem";
		TlsSocket::Validate(sharedCa);
		sharedCa.certFile.clear();
		fructose_assert_exception(TlsSocket::Validate(sharedCa),
					  std::invalid_argument);

		TlsConfig selfSigned;
		selfSigned.mode = TlsConfig::Mode::SELF_SIGNED;
		selfSigned.certFile = "cert.pem";
		fructose_assert_exception(TlsSocket::Validate(selfSigned),
					  std::invalid_argument);
		/** one byte short of SHA-256 */
		selfSigned.fingerprint = std::string(62, 'a');
		fructose_assert_exception(TlsSocket::Validate(selfSigned),
					  std::invalid_argument);
		selfSigned.fingerprint = std::string(64, 'a');
		TlsSocket::Validate(selfSigned);
		selfSigned.password = "password";
		fructose_assert_exception(TlsSocket::Validate(selfSigned),
					  std::invalid_argument);
		selfSigned.username = "user";
		TlsSocket::Validate(selfSigned);

		/** reported before connecting anywhere */
		TlsConfig incomplete;
		incomplete.mode = TlsConfig::Mode::SELF_SIGNED;
		fructose_assert_eq(ADSERR_CLIENT_INVALIDPARM,
				   bhf::ads::AddLocalRoute(NetId(240),
							   Gateway("127.0.0.1",
								   incomplete,
								   100)));
		selfSigned.fingerprint = "no hex";
		fructose_assert_eq(ADSERR_CLIENT_INVALIDPARM,
				   bhf::ads::AddLocalRoute(NetId(240),
							   Gateway("127.0.0.1",
								   selfSigned,
								   100)));
	}

	/** NULL settings are taken as empty, so they are reported, too */
	void testCApi(const std::string &)
	{
		const auto netId = NetId(241);
		fructose_assert_eq(ADSERR_CLIENT_INVALIDPARM,
				   AdsAddRouteSharedCa(netId, "127.0.0.1",
						       "cert.pem", nullptr,
						       100));
		fructose_assert_eq(
			ADSERR_CLIENT_INVALIDPARM,
			AdsAddRouteSelfSigned(netId, "127.0.0.1", "cert.pem",
					      nullptr, nullptr, nullptr, 100));

		TestCertificate server{ "target" };
		TestCertificate client{ "client" };
		FakeTarget::Config config;
		config.cert = &server;
		FakeTarget target{ config };
		fructose_assert_eq(
			0, AdsAddRouteSelfSigned(netId, target.address.c_str(),
						 client.certFile.c_str(),
						 server.fingerprint.c_str(),
						 nullptr, nullptr, 5000));
		AdsDelRoute(netId);
		target.Join();
		fructose_assert(target.connectInfoReceived);
	}

	/** the connect timeout covers the TLS handshake, too */
	void testHandshakeTimeout(const std::string &)
	{
		TestCertificate client{ "client" };
		/** the kernel accepts the connection, but nobody speaks TLS */
		TestTcpSocket::LoopbackPort silent;
		silent.Listen(1);

		const auto start = std::chrono::steady_clock::now();
		fructose_assert_eq(
			ADSERR_CLIENT_SYNCTIMEOUT,
			bhf::ads::AddLocalRoute(
				NetId(244),
				Gateway(silent.address,
					SelfSigned(client, client.fingerprint),
					200)));
		const auto elapsed = std::chrono::steady_clock::now() - start;
		fructose_assert(elapsed >= std::chrono::milliseconds(200));
		fructose_assert(elapsed < std::chrono::seconds(5));
	}

	void testCertificateFile(const std::string &)
	{
		TestCertificate client{ "client" };
		/** room for all connections below, nobody accepts them */
		TestTcpSocket::LoopbackPort silent;
		silent.Listen(8);

		/**
		 * Keys in hardware need a provider, which is loaded for them.
		 * Missing or not, the token, the TPM handle and the fake TSS2 key
		 * don't exist.
		 */
		auto tls = SelfSigned(client, client.fingerprint);
		const std::string tss2{ "AdsLibUnitTest-tss2.pem" };
		{
			std::ofstream out{ tss2 };
			out << "-----BEGIN TSS2 PRIVATE KEY-----\n"
			    << "MAA=\n"
			    << "-----END TSS2 PRIVATE KEY-----\n";
		}
		for (const auto &uri :
		     { std::string{
			       "pkcs11:token=AdsLibUnitTest;object=missing" },
		       std::string{ "handle:0x81000001" }, tss2 }) {
			tls.certFile = uri;
			fructose_assert_eq(
				ADSERR_CLIENT_INVALIDPARM,
				bhf::ads::AddLocalRoute(NetId(243),
							Gateway(silent.address,
								tls, 200)));
		}
		std::remove(tss2.c_str());

		/** a certificate without its key */
		tls.certFile = "AdsLibUnitTest-nokey.pem";
		{
			std::ofstream out{ tls.certFile };
			std::ifstream in{ client.certFile };
			std::string line;
			while (std::getline(in, line) &&
			       line.compare(0, 16, "-----BEGIN PRIVA")) {
				out << line << '\n';
			}
		}
		fructose_assert_eq(ADSERR_CLIENT_INVALIDPARM,
				   bhf::ads::AddLocalRoute(
					   NetId(243),
					   Gateway(silent.address, tls, 200)));
		std::remove(tls.certFile.c_str());
	}

	void testConnectInfoRefused(const std::string &)
	{
		TestCertificate server{ "target" };
		TestCertificate client{ "client" };
		FakeTarget::Config config;
		config.cert = &server;
		/** unknown user */
		config.connectInfoError = 4;
		FakeTarget target{ config };
		auto tls = SelfSigned(client, server.fingerprint);
		tls.username = "Administrator";
		tls.password = "wrong";
		fructose_assert_eq(
			GLOBALERR_TARGET_PORT,
			bhf::ads::AddLocalRoute(NetId(245),
						Gateway(target.address, tls)));
		target.Join();
		fructose_assert(target.connectInfoReceived);
		fructose_assert_eq(size_t{ 0 }, target.requests);
	}

	/** Hostnames longer than 31 characters continue after the fixed part
	 * of the TlsConnectInfo, on both sides. Misplaced, the credentials or
	 * the AMS frames, that follow, would be garbage.
	 */
	void testLongHostname(const std::string &)
	{
		TestCertificate server{ "target" };
		TestCertificate client{ "client" };
		FakeTarget::Config config;
		config.cert = &server;
		config.name = std::string(50, 't');
		FakeTarget target{ config };
		auto tls = SelfSigned(client, server.fingerprint);
		tls.hostname = std::string(40, 'h');
		tls.username = "Administrator";
		tls.password = "1";
		{
			const AdsDevice device{ Gateway(target.address, tls),
						NetId(238),
						AMSPORT_R0_PLC_TC3 };
			fructose_assert_eq(ADSSTATE_RUN, device.GetState().ads);
		}
		target.Join();
		fructose_assert_eq(size_t{ 41 },
				   target.connectInfoHostnameLength);
		fructose_assert_eq(tls.hostname, target.connectInfoHostname);
		fructose_assert_eq(std::string("Administrator", 14),
				   target.connectInfoUser);
		fructose_assert_eq(std::string("1", 2),
				   target.connectInfoPassword);
		fructose_assert_eq(size_t{ 1 }, target.requests);
	}

	/** like the TwinCAT router, we need the target's permission */
	void testAmsNotAllowed(const std::string &)
	{
		TestCertificate server{ "target" };
		TestCertificate client{ "client" };
		FakeTarget::Config config;
		config.cert = &server;
		/** a response without an error, but without AMS_ALLOWED, too */
		config.connectInfoFlags =
			bhf::ads::TlsConnectInfo::FLAG_RESPONSE;
		FakeTarget target{ config };
		fructose_assert_eq(
			GLOBALERR_TARGET_PORT,
			bhf::ads::AddLocalRoute(
				NetId(237),
				Gateway(target.address,
					SelfSigned(client,
						   server.fingerprint))));
		target.Join();
		fructose_assert(target.connectInfoReceived);
		fructose_assert_eq(size_t{ 0 }, target.requests);
	}

	/** we speak whatever TLS version the target speaks, in both modes */
	void testTlsVersions(const std::string &)
	{
		TestCertificate ca{ "ca", nullptr, true };
		TestCertificate server{ "target", &ca };
		TestCertificate client{ "client", &ca };
		auto withCredentials = SelfSigned(client, server.fingerprint);
		withCredentials.username = "Administrator";
		withCredentials.password = "1";
		for (const auto version : { TLS1_2_VERSION, TLS1_3_VERSION }) {
			for (const bool shared : { false, true }) {
				FakeTarget::Config config;
				config.cert = &server;
				config.ca = shared ? &ca : nullptr;
				config.tlsVersion = version;
				FakeTarget target{ config };
				{
					const AdsDevice device{
						Gateway(target.address,
							shared ?
								SharedCa(client,
									 ca) :
								withCredentials),
						NetId(239), AMSPORT_R0_PLC_TC3
					};
					fructose_assert_eq(
						ADSSTATE_RUN,
						device.GetState().ads);
				}
				target.Join();
				fructose_assert_eq(version, target.tlsVersion);
				fructose_assert(target.clientCertificate);
				/** credentials go with their terminating NUL */
				fructose_assert_eq(
					shared ? std::string{} :
						 std::string("Administrator",
							     14),
					target.connectInfoUser);
			}
		}
	}

	void testSharedCa(const std::string &)
	{
		TestCertificate ca{ "ca", nullptr, true };
		TestCertificate otherCa{ "other-ca", nullptr, true };
		TestCertificate server{ "target", &ca };
		TestCertificate client{ "client", &ca };
		FakeTarget::Config config;
		config.cert = &server;
		config.ca = &ca;

		{
			FakeTarget target{ config };
			{
				const AdsDevice device{
					Gateway(target.address,
						SharedCa(client, ca)),
					NetId(246), AMSPORT_R0_PLC_TC3
				};
				fructose_assert_eq(ADSSTATE_RUN,
						   device.GetState().ads);
			}
			target.Join();
			fructose_assert(target.clientCertificate);
			fructose_assert_eq(0, target.connectInfoFlags);
			fructose_assert_eq(std::string{ "unittest" },
					   target.connectInfoHostname);
			fructose_assert(target.connectInfoUser.empty());
			fructose_assert(target.connectInfoPassword.empty());
			/** we announce the AmsNetId our frames come from */
			fructose_assert(!memcmp(target.amsSource.b,
						target.connectInfoNetId.b,
						sizeof(target.amsSource.b)));
			fructose_assert_eq(size_t{ 1 }, target.requests);
		}

		/** a target, that our CA didn't sign, is refused */
		FakeTarget target{ config };
		fructose_assert_eq(GLOBALERR_TARGET_PORT,
				   bhf::ads::AddLocalRoute(
					   NetId(246),
					   Gateway(target.address,
						   SharedCa(client, otherCa))));
		target.Join();
		fructose_assert(!target.connectInfoReceived);
	}

	void testSelfSigned(const std::string &)
	{
		TestCertificate server{ "target" };
		TestCertificate client{ "client" };
		FakeTarget::Config config;
		config.cert = &server;

		/** the way fingerprints are often shown works, too */
		std::string shown;
		for (size_t i = 0; i < server.fingerprint.size(); i += 2) {
			shown += i ? ":" : "";
			shown += static_cast<char>(
				std::toupper(server.fingerprint[i]));
			shown += static_cast<char>(
				std::toupper(server.fingerprint[i + 1]));
		}
		for (const auto &fingerprint : { server.fingerprint, shown }) {
			FakeTarget target{ config };
			{
				const AdsDevice device{
					Gateway(target.address,
						SelfSigned(client,
							   fingerprint)),
					NetId(247), AMSPORT_R0_PLC_TC3
				};
				fructose_assert_eq(ADSSTATE_RUN,
						   device.GetState().ads);
			}
			target.Join();
			fructose_assert(target.clientCertificate);
			fructose_assert_eq(static_cast<uint16_t>(
						   bhf::ads::TlsConnectInfo::
							   FLAG_SELF_SIGNED),
					   target.connectInfoFlags);
			fructose_assert(target.connectInfoUser.empty());
		}

		auto withCredentials = SelfSigned(client, server.fingerprint);
		withCredentials.username = "Administrator";
		withCredentials.password = "1";

		/** credentials ask the target to add a route for us */
		{
			FakeTarget target{ config };
			{
				const AdsDevice device{
					Gateway(target.address,
						withCredentials),
					NetId(247), AMSPORT_R0_PLC_TC3
				};
				fructose_assert_eq(ADSSTATE_RUN,
						   device.GetState().ads);
			}
			target.Join();
			fructose_assert_eq(
				static_cast<uint16_t>(
					bhf::ads::TlsConnectInfo::
						FLAG_SELF_SIGNED |
					bhf::ads::TlsConnectInfo::FLAG_IP_ADDR |
					bhf::ads::TlsConnectInfo::FLAG_IGNORE_CN |
					bhf::ads::TlsConnectInfo::
						FLAG_FORCE_PWD_CHECK |
					bhf::ads::TlsConnectInfo::
						FLAG_ADD_REMOTE),
				target.connectInfoFlags);
			fructose_assert_eq(std::string("Administrator", 14),
					   target.connectInfoUser);
			fructose_assert_eq(std::string("1", 2),
					   target.connectInfoPassword);
		}

		/** an impostor never gets to see the credentials */
		TestCertificate impostor{ "impostor" };
		config.cert = &impostor;
		FakeTarget target{ config };
		fructose_assert_eq(
			GLOBALERR_TARGET_PORT,
			bhf::ads::AddLocalRoute(NetId(247),
						Gateway(target.address,
							withCredentials)));
		target.Join();
		fructose_assert(!target.connectInfoReceived);
	}

	/** The point of it all: plain ADS and Secure ADS side by side, each
	 * device talks to its own target, all at the same time.
	 */
	void testPlainAndSecureInParallel(const std::string &)
	{
		static const size_t REQUESTS = 20;
		TestCertificate ca{ "ca", nullptr, true };
		TestCertificate caTarget{ "ca-target", &ca };
		TestCertificate caClient{ "ca-client", &ca };
		TestCertificate server{ "target" };
		TestCertificate client{ "client" };
		FakeTarget::Config plainConfig;
		plainConfig.adsState = ADSSTATE_RUN;
		FakeTarget::Config caConfig;
		caConfig.cert = &caTarget;
		caConfig.ca = &ca;
		caConfig.adsState = ADSSTATE_STOP;
		FakeTarget::Config selfSignedConfig;
		selfSignedConfig.cert = &server;
		selfSignedConfig.adsState = ADSSTATE_CONFIG;

		FakeTarget plain{ plainConfig };
		FakeTarget sharedCa{ caConfig };
		FakeTarget selfSigned{ selfSignedConfig };
		{
			const AdsDevice plainDevice{ plain.address, NetId(248),
						     AMSPORT_R0_PLC_TC3 };
			const AdsDevice caDevice{
				Gateway(sharedCa.address,
					SharedCa(caClient, ca)),
				NetId(249), AMSPORT_R0_PLC_TC3
			};
			const AdsDevice selfSignedDevice{
				Gateway(selfSigned.address,
					SelfSigned(client, server.fingerprint)),
				NetId(250), AMSPORT_R0_PLC_TC3
			};

			std::atomic<size_t> failures{ 0 };
			const auto poll = [&failures](const AdsDevice &device,
						      const ADSSTATE expected) {
				for (size_t i = 0; i < REQUESTS; ++i) {
					try {
						if (expected ==
						    device.GetState().ads) {
							continue;
						}
					} catch (const AdsException &) {
					}
					/** one is enough, skip the other timeouts */
					++failures;
					return;
				}
			};
			std::thread plainThread{ poll, std::cref(plainDevice),
						 ADSSTATE_RUN };
			std::thread caThread{ poll, std::cref(caDevice),
					      ADSSTATE_STOP };
			std::thread selfSignedThread{
				poll, std::cref(selfSignedDevice),
				ADSSTATE_CONFIG
			};
			plainThread.join();
			caThread.join();
			selfSignedThread.join();
			fructose_assert_eq(size_t{ 0 }, failures.load());
		}
		plain.Join();
		sharedCa.Join();
		selfSigned.Join();
		fructose_assert(!plain.connectInfoReceived);
		fructose_assert_eq(REQUESTS, plain.requests);
		fructose_assert_eq(REQUESTS, sharedCa.requests);
		fructose_assert_eq(REQUESTS, selfSigned.requests);
	}

	/** Reusing a plain connection would send Secure ADS in clear text.
	 * Even to the same host and port, we have to connect anew.
	 */
	void testSecureNeverReusesPlain(const std::string &)
	{
		TestCertificate client{ "client" };
		/** no target gets to check it */
		const auto secure = SelfSigned(client, client.fingerprint);
		FakeTarget target{ FakeTarget::Config{} };
		const AdsDevice device{ target.address, NetId(251),
					AMSPORT_R0_PLC_TC3 };
		fructose_assert_eq(ADSSTATE_RUN, device.GetState().ads);

		/** an AmsNetId has one route, plain or secure */
		fructose_assert_eq(ROUTERERR_PORTALREADYINUSE,
				   bhf::ads::AddLocalRoute(
					   NetId(251), Gateway(target.address,
							       secure, 200)));

		/** busy with the plain connection, the target doesn't answer
		 * the new one, so we run into the timeout
		 */
		fructose_assert_eq(ADSERR_CLIENT_SYNCTIMEOUT,
				   bhf::ads::AddLocalRoute(
					   NetId(252), Gateway(target.address,
							       secure, 200)));
		fructose_assert_eq(ADSSTATE_RUN, device.GetState().ads);
	}

	/** Routes to one host share a Secure ADS connection, but only with the
	 * TLS settings it was established with. Otherwise, a different
	 * fingerprint, certificate or credentials would go unchecked.
	 */
	void testSecureReuseNeedsSameSettings(const std::string &)
	{
		TestCertificate server{ "target" };
		TestCertificate client{ "client" };
		TestCertificate other{ "other" };
		FakeTarget::Config config;
		config.cert = &server;
		/** it accepts a single connection, so reuse is all we get */
		FakeTarget target{ config };
		auto tls = SelfSigned(client, server.fingerprint);
		tls.username = "Administrator";
		tls.password = "1";
		const auto add = [&target](
					 const uint8_t host,
					 const bhf::ads::TlsConfig &settings) {
			return bhf::ads::AddLocalRoute(NetId(host),
						       Gateway(target.address,
							       settings, 1000));
		};
		fructose_assert_eq(0, add(230, tls));

		/** the same route again and the fingerprint written apart */
		fructose_assert_eq(0, add(230, tls));
		auto shown = tls;
		shown.fingerprint.clear();
		for (size_t i = 0; i < server.fingerprint.size(); i += 2) {
			shown.fingerprint += i ? ":" : "";
			shown.fingerprint += server.fingerprint.substr(i, 2);
		}
		fructose_assert_eq(0, add(231, shown));
		/** without credentials, there is nothing to register */
		auto noCredentials = tls;
		noCredentials.username.clear();
		noCredentials.password.clear();
		fructose_assert_eq(0, add(232, noCredentials));

		auto otherFingerprint = tls;
		otherFingerprint.fingerprint = other.fingerprint;
		auto otherCert = tls;
		otherCert.certFile = other.certFile;
		auto otherHostname = tls;
		otherHostname.hostname = "other";
		auto otherPassword = tls;
		otherPassword.password = "2";
		for (const auto &different : { otherFingerprint, otherCert,
					       otherHostname, otherPassword }) {
			fructose_assert_eq(ROUTERERR_PORTALREADYINUSE,
					   add(233, different));
			/** for an AmsNetId, that has a route already, too */
			fructose_assert_eq(ROUTERERR_PORTALREADYINUSE,
					   add(230, different));
		}

		/** invalid settings fail, before looking at connections */
		auto invalid = tls;
		invalid.fingerprint = "no hex";
		fructose_assert_eq(ADSERR_CLIENT_INVALIDPARM,
				   add(230, invalid));

		{
			const AdsDevice device{
				Gateway(target.address, noCredentials),
				NetId(232), AMSPORT_R0_PLC_TC3
			};
			fructose_assert_eq(ADSSTATE_RUN, device.GetState().ads);
		}
		for (const uint8_t host : { 230, 230, 231, 232 }) {
			bhf::ads::DelLocalRoute(NetId(host));
		}
		target.Join();
		fructose_assert_eq(size_t{ 1 }, target.requests);
	}
};
#else
struct TestTls : test_base<TestTls> {
	std::ostream &out;

	TestTls(std::ostream &outstream)
		: out(outstream)
	{
	}

	/** never fall back to plain ADS */
	void testBuiltWithoutTls(const std::string &)
	{
		static const AmsNetId netId{ 192, 168, 0, 240, 1, 1 };
		const std::string fingerprint(64, 'a');
		bhf::ads::TlsConfig tls;
		tls.mode = bhf::ads::TlsConfig::Mode::SELF_SIGNED;
		tls.certFile = "cert.pem";
		tls.fingerprint = fingerprint;
		fructose_assert_eq(ADSERR_DEVICE_SRVNOTSUPP,
				   bhf::ads::AddLocalRoute(netId,
							   Gateway("127.0.0.1",
								   tls, 100)));
		fructose_assert_eq(
			ADSERR_DEVICE_SRVNOTSUPP,
			AdsAddRouteSelfSigned(netId, "127.0.0.1", "cert.pem",
					      fingerprint.c_str(), nullptr,
					      nullptr, 100));
	}
};
#endif

int main()
{
	std::ostream &errorstream = std::cout;
	int failedTests = 0;

	TestAmsAddr amsAddrTest(errorstream);
	amsAddrTest.add_test("testAmsAddrCompare",
			     &TestAmsAddr::testAmsAddrCompare);
	failedTests += amsAddrTest.run();

	TestIpV4 ipv4Test(errorstream);
	ipv4Test.add_test("testComparsion", &TestIpV4::testComparsion);
	failedTests += ipv4Test.run();

	TestAmsResponse amsResponseTest(errorstream);
	amsResponseTest.add_test("testReleaseFreesTheSlot",
				 &TestAmsResponse::testReleaseFreesTheSlot);
	failedTests += amsResponseTest.run();

	TestAmsConnection amsConnectionTest(errorstream);
	amsConnectionTest.add_test(
		"testPeerClosedFailsRequests",
		&TestAmsConnection::testPeerClosedFailsRequests);
	amsConnectionTest.add_test(
		"testPeerClosedInResponseFailsRequest",
		&TestAmsConnection::testPeerClosedInResponseFailsRequest);
	amsConnectionTest.add_test(
		"testDelRouteBeforeNotifications",
		&TestAmsConnection::testDelRouteBeforeNotifications);
	amsConnectionTest.add_test(
		"testDelRouteDuringRequest",
		&TestAmsConnection::testDelRouteDuringRequest);
	amsConnectionTest.add_test("testCloseWaitsForPeer",
				   &TestAmsConnection::testCloseWaitsForPeer);
	amsConnectionTest.add_test(
		"testCloseGivesUpOnSilentPeer",
		&TestAmsConnection::testCloseGivesUpOnSilentPeer);
	failedTests += amsConnectionTest.run();

	TestAmsRouter amsRouterTest(errorstream);
	amsRouterTest.add_test("testRoutesShareConnection",
			       &TestAmsRouter::testRoutesShareConnection);
	amsRouterTest.add_test("testAddRouteReconnects",
			       &TestAmsRouter::testAddRouteReconnects);
	failedTests += amsRouterTest.run();

	TestAdsNotification adsNotificationTest;
	adsNotificationTest.add_test(
		"testCallbackDeletesItself",
		&TestAdsNotification::testCallbackDeletesItself);
	adsNotificationTest.add_test(
		"testCallbacksCarryState",
		&TestAdsNotification::testCallbacksCarryState);
	adsNotificationTest.add_test(
		"testDeleteWaitsForCallback",
		&TestAdsNotification::testDeleteWaitsForCallback);
	adsNotificationTest.add_test(
		"testFailedRegistrationReleasesCallback",
		&TestAdsNotification::testFailedRegistrationReleasesCallback);
	adsNotificationTest.add_test(
		"testPointerCallbackKeepsHandle",
		&TestAdsNotification::testPointerCallbackKeepsHandle);
	failedTests += adsNotificationTest.run();

	TestEndian endianTest;
	endianTest.add_test("testLreal", &TestEndian::testLreal);
	endianTest.add_test("testPackedHeaderLength",
			    &TestEndian::testPackedHeaderLength);
	endianTest.add_test("testUnalignedTimestamp",
			    &TestEndian::testUnalignedTimestamp);
	failedTests += endianTest.run();

	TestFrame frameTest(errorstream);
	frameTest.add_test("testPopBeyondEnd", &TestFrame::testPopBeyondEnd);
	frameTest.add_test("testPopLargerThanFrame",
			   &TestFrame::testPopLargerThanFrame);
	frameTest.add_test("testPopUnaligned", &TestFrame::testPopUnaligned);
	failedTests += frameTest.run();

	TestRingBuffer ringBufferTest(errorstream);
	ringBufferTest.add_test("testBytesFree",
				&TestRingBuffer::testBytesFree);
	ringBufferTest.add_test("testWriteChunk",
				&TestRingBuffer::testWriteChunk);
	failedTests += ringBufferTest.run();

	TestStartupState startupStateTest;
	startupStateTest.add_test("testStartupState",
				  &TestStartupState::testStartupState);
	failedTests += startupStateTest.run();

	TestSymbolEntry symbolEntryTest(errorstream);
	symbolEntryTest.add_test("testAllEmptyStrings",
				 &TestSymbolEntry::testAllEmptyStrings);
	symbolEntryTest.add_test("testBufferTooShort",
				 &TestSymbolEntry::testBufferTooShort);
	symbolEntryTest.add_test(
		"testCommentLengthLargerThanBuffer",
		&TestSymbolEntry::testCommentLengthLargerThanBuffer);
	symbolEntryTest.add_test("testCommentLengthOverflow",
				 &TestSymbolEntry::testCommentLengthOverflow);
	symbolEntryTest.add_test("testCommentOnly",
				 &TestSymbolEntry::testCommentOnly);
	symbolEntryTest.add_test(
		"testEntryLengthLargerThanBuffer",
		&TestSymbolEntry::testEntryLengthLargerThanBuffer);
	symbolEntryTest.add_test("testEntryLengthOverflow",
				 &TestSymbolEntry::testEntryLengthOverflow);
	symbolEntryTest.add_test("testEntryLengthTooShort",
				 &TestSymbolEntry::testEntryLengthTooShort);
	symbolEntryTest.add_test(
		"testNameLengthLargerThanBuffer",
		&TestSymbolEntry::testNameLengthLargerThanBuffer);
	symbolEntryTest.add_test("testNameLengthOverflow",
				 &TestSymbolEntry::testNameLengthOverflow);
	symbolEntryTest.add_test("testNameOnly",
				 &TestSymbolEntry::testNameOnly);
	symbolEntryTest.add_test(
		"testTypeLengthLargerThanBuffer",
		&TestSymbolEntry::testTypeLengthLargerThanBuffer);
	symbolEntryTest.add_test("testTypeLengthOverflow",
				 &TestSymbolEntry::testTypeLengthOverflow);
	symbolEntryTest.add_test("testTypeOnly",
				 &TestSymbolEntry::testTypeOnly);
	failedTests += symbolEntryTest.run();

	TestNotificationDispatcher dispatcherTest(errorstream);
	dispatcherTest.add_test(
		"testThrowingCallback",
		&TestNotificationDispatcher::testThrowingCallback);
	dispatcherTest.add_test(
		"testTruncatedNotification",
		&TestNotificationDispatcher::testTruncatedNotification);
	dispatcherTest.add_test(
		"testNumStampsTooBig",
		&TestNotificationDispatcher::testNumStampsTooBig);
	dispatcherTest.add_test(
		"testNumSamplesTooBig",
		&TestNotificationDispatcher::testNumSamplesTooBig);
	dispatcherTest.add_test(
		"testSampleSizeTooBig",
		&TestNotificationDispatcher::testSampleSizeTooBig);
	dispatcherTest.add_test(
		"testEmptyNotification",
		&TestNotificationDispatcher::testEmptyNotification);
	failedTests += dispatcherTest.run();

	TestTcpSocket tcpSocketTest(errorstream);
	tcpSocketTest.add_test("testConnect", &TestTcpSocket::testConnect);
	tcpSocketTest.add_test("testConnectRefused",
			       &TestTcpSocket::testConnectRefused);
#ifdef __linux__
	/** see TestTcpSocket::FullBacklog, why these need Linux */
	tcpSocketTest.add_test("testConnectTimeout",
			       &TestTcpSocket::testConnectTimeout);
	tcpSocketTest.add_test("testConnectTimeoutApi",
			       &TestTcpSocket::testConnectTimeoutApi);
#endif
	tcpSocketTest.add_test("testWriteAfterPeerClosed",
			       &TestTcpSocket::testWriteAfterPeerClosed);
	tcpSocketTest.add_test("testReadAfterPeerReset",
			       &TestTcpSocket::testReadAfterPeerReset);
	failedTests += tcpSocketTest.run();

	TestAmsSocket amsSocketTest(errorstream);
	amsSocketTest.add_test("testReadHeader",
			       &TestAmsSocket::testReadHeader);
	failedTests += amsSocketTest.run();

	TestTls tlsTest(errorstream);
#if defined(BHF_ADS_TLS)
	tlsTest.add_test("testConnectInfoEncode",
			 &TestTls::testConnectInfoEncode);
	tlsTest.add_test("testConnectInfoLimits",
			 &TestTls::testConnectInfoLimits);
	tlsTest.add_test("testConnectInfoDecode",
			 &TestTls::testConnectInfoDecode);
	tlsTest.add_test("testParseHex", &TestTls::testParseHex);
	tlsTest.add_test("testValidate", &TestTls::testValidate);
	tlsTest.add_test("testCApi", &TestTls::testCApi);
	tlsTest.add_test("testHandshakeTimeout",
			 &TestTls::testHandshakeTimeout);
	tlsTest.add_test("testCertificateFile", &TestTls::testCertificateFile);
	tlsTest.add_test("testConnectInfoRefused",
			 &TestTls::testConnectInfoRefused);
	tlsTest.add_test("testLongHostname", &TestTls::testLongHostname);
	tlsTest.add_test("testAmsNotAllowed", &TestTls::testAmsNotAllowed);
	tlsTest.add_test("testSharedCa", &TestTls::testSharedCa);
	tlsTest.add_test("testSelfSigned", &TestTls::testSelfSigned);
	tlsTest.add_test("testTlsVersions", &TestTls::testTlsVersions);
	tlsTest.add_test("testPlainAndSecureInParallel",
			 &TestTls::testPlainAndSecureInParallel);
	tlsTest.add_test("testSecureNeverReusesPlain",
			 &TestTls::testSecureNeverReusesPlain);
	tlsTest.add_test("testSecureReuseNeedsSameSettings",
			 &TestTls::testSecureReuseNeedsSameSettings);
#else
	tlsTest.add_test("testBuiltWithoutTls", &TestTls::testBuiltWithoutTls);
#endif
	failedTests += tlsTest.run();

	return failedTests;
}
