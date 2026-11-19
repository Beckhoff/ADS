// SPDX-License-Identifier: MIT
/**
   Copyright (c) Beckhoff Automation GmbH & Co. KG
 */

#include <AdsLib.h>

#include "AdsDevice.h"
#include "AmsConnection.h"
#include "Frame.h"
#include "NotificationDispatcher.h"
#include "RingBuffer.h"
#include "SymbolAccess.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <functional>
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

		/** read until we got bytesToRead or the other side closed */
		static size_t Read(SOCKET peer, size_t bytesToRead)
		{
			char buffer[256];
			size_t total = 0;
			while (total < bytesToRead) {
				const auto chunk = static_cast<int>(std::min(
					sizeof(buffer), bytesToRead - total));
				const int bytesRead =
					recv(peer, buffer, chunk, 0);
				if (bytesRead <= 0) {
					break;
				}
				total += bytesRead;
			}
			return total;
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
	amsConnectionTest.add_test("testCloseWaitsForPeer",
				   &TestAmsConnection::testCloseWaitsForPeer);
	amsConnectionTest.add_test(
		"testCloseGivesUpOnSilentPeer",
		&TestAmsConnection::testCloseGivesUpOnSilentPeer);
	failedTests += amsConnectionTest.run();

	TestFrame frameTest(errorstream);
	frameTest.add_test("testPopBeyondEnd", &TestFrame::testPopBeyondEnd);
	frameTest.add_test("testPopLargerThanFrame",
			   &TestFrame::testPopLargerThanFrame);
	failedTests += frameTest.run();

	TestRingBuffer ringBufferTest(errorstream);
	ringBufferTest.add_test("testBytesFree",
				&TestRingBuffer::testBytesFree);
	ringBufferTest.add_test("testWriteChunk",
				&TestRingBuffer::testWriteChunk);
	failedTests += ringBufferTest.run();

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
	failedTests += tcpSocketTest.run();

	TestAmsSocket amsSocketTest(errorstream);
	amsSocketTest.add_test("testReadHeader",
			       &TestAmsSocket::testReadHeader);
	failedTests += amsSocketTest.run();

	return failedTests;
}
