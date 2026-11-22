// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Oleg Kozhevnikov

#include <NaWServer/ws_client.h>
#include "websocket/wire/frame_codec.h"
#include "websocket/wire/handshake.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace
{
	using namespace NaWServer;
	using namespace NaWServer::tcp;
	using namespace NaWServer::websocket::wire;
	unsigned checks = 0;

	void check(bool condition, int line)
	{
		++checks;
		if(!condition)
		{
			std::printf("WS_CLIENT_FAIL line=%d\n", line);
			std::fflush(stdout);
			std::abort();
		}
	}

#define CHECK(value) check(static_cast<bool>(value), __LINE__)

	std::string text(ByteView bytes)
	{
		return {reinterpret_cast<const char *>(bytes.data()), bytes.size()};
	}

	std::vector<std::uint8_t> frame(std::uint8_t opcode, std::string_view payload)
	{
		FrameHeader header;
		CHECK(makeFrameHeader(opcode, payload.size(), header));
		std::vector<std::uint8_t> bytes(header.bytes.begin(), header.bytes.begin() + header.size);
		bytes.insert(bytes.end(), payload.begin(), payload.end());
		return bytes;
	}

	class ScriptedTransport final : public Transport
	{
	public:
		std::uint64_t time = 1;
		std::deque<std::uint8_t> incoming;
		std::vector<std::uint8_t> outgoing;
		std::vector<std::uint8_t> greeting;
		std::string request;
		std::string selected_protocol;
		std::string extra_headers;
		std::string status_line;
		int response_status = 101;
		std::uint64_t incoming_ready_at = 0;
		bool bad_accept = false;
		bool reply_handshake = true;
		bool connection_pending = false;
		bool connection_ready = true;
		bool retain_close = false;
		bool reset_reads = false;
		bool end_reads = false;
		bool block_writes = false;
		bool entropy_available = true;
		std::size_t read_chunk = std::numeric_limits<std::size_t>::max();
		std::size_t write_chunk = std::numeric_limits<std::size_t>::max();
		unsigned writes = 0, write_block_every = 0, opens = 0, closes = 0, masks = 0;
		bool handshake_written = false;
		bool active = false;

		void queue(const std::vector<std::uint8_t> &bytes)
		{
			incoming.insert(incoming.end(), bytes.begin(), bytes.end());
		}

		void answer()
		{
			const std::string marker = "Sec-WebSocket-Key: ";
			const auto key_start = request.find(marker);
			CHECK(key_start != std::string::npos);
			const auto start = key_start + marker.size();
			const auto end = request.find("\r\n", start);
			char accept[29];
			CHECK(makeWebSocketAccept(std::string_view(request).substr(start, end - start), accept, sizeof(accept)));
			std::string response = status_line.empty() ?
			    "HTTP/1.1 " + std::to_string(response_status) + " Test\r\n" : status_line;
			response += "Upgrade: websocket\r\nConnection: keep-alive, Upgrade\r\nSec-WebSocket-Accept: ";
			response += bad_accept ? "wrong" : accept;
			response += "\r\n";
			if(!selected_protocol.empty())
				response += "Sec-WebSocket-Protocol: " + selected_protocol + "\r\n";

			response += extra_headers + "\r\n";
			incoming.insert(incoming.end(), response.begin(), response.end());
			queue(greeting);
		}

		ListenerResult openListener(const char *, std::uint16_t, int) override
		{
			return {Status::InvalidState, 0, {}, 0};
		}

		AcceptResult accept(Handle) override
		{
			return {Status::InvalidState, 0, {}};
		}

		ConnectResult openConnection(const char *, std::uint16_t) override
		{
			CHECK(!active);
			++opens;
			active = true;
			handshake_written = false;
			request.clear();
			incoming.clear();
			return {connection_pending ? Status::WouldBlock : Status::Ok, 0, {17, true}};
		}

		OperationResult finishConnection(Handle handle) override
		{
			CHECK(handle.valid && active);
			return {connection_ready ? Status::Ok : Status::WouldBlock, 0};
		}

		IoResult readSome(Handle handle, std::uint8_t *destination, std::size_t capacity) override
		{
			CHECK(handle.valid && active && destination && capacity);
			if(reset_reads)
				return {IoStatus::Fatal, 0, 91};

			if(time < incoming_ready_at)
				return {IoStatus::WouldBlock, 0, 0};

			if(incoming.empty())
				return {end_reads ? IoStatus::PeerClosed : IoStatus::WouldBlock, 0, 0};

			const auto size = std::min({capacity, read_chunk, incoming.size()});
			for(std::size_t index = 0; index < size; ++index)
			{
				destination[index] = incoming.front();
				incoming.pop_front();
			}
			return {IoStatus::Progress, size, 0};
		}

		IoResult writeSome(Handle handle, const std::uint8_t *bytes, std::size_t size) override
		{
			CHECK(handle.valid && active && bytes && size);
			++writes;
			if(block_writes || (write_block_every && writes % write_block_every == 0))
				return {IoStatus::WouldBlock, 0, 0};

			const auto count = std::min(write_chunk, size);
			if(!handshake_written)
			{
				request.append(reinterpret_cast<const char *>(bytes), count);
				if(request.find("\r\n\r\n") != std::string::npos)
				{
					handshake_written = true;
					if(reply_handshake)
						answer();
				}
			}
			else
				outgoing.insert(outgoing.end(), bytes, bytes + count);

			return {IoStatus::Progress, count, 0};
		}

		WaitResult wait(const Interest *interests, Ready *ready, std::size_t count, std::uint32_t timeout) override
		{
			CHECK(interests && ready && count == 1);
			ready[0] = {};
			const bool available = interests[0].write ? !block_writes :
			    !incoming.empty() && time >= incoming_ready_at;
			if(available)
			{
				++time;
				ready[0].writable = interests[0].write;
				ready[0].readable = interests[0].read;
				return {WaitStatus::Ready, 1, 0};
			}

			time += timeout;
			return {WaitStatus::Timeout, 0, 0};
		}

		OperationResult shutdownWrite(Handle) override
		{
			return {};
		}

		CloseResult close(Handle &handle) override
		{
			CHECK(handle.valid && active);
			++closes;
			if(retain_close)
				return {Status::Fatal, 92, false};

			handle = {};
			active = false;
			return {Status::Ok, 0, true};
		}

		static std::uint64_t clock(void *context)
		{
			return static_cast<ScriptedTransport *>(context)->time;
		}

		static bool random(void *context, std::uint8_t *bytes, std::size_t size)
		{
			auto &transport = *static_cast<ScriptedTransport *>(context);
			if(!transport.entropy_available)
				return false;

			const auto seed = ++transport.masks;
			for(std::size_t index = 0; index < size; ++index)
				bytes[index] = static_cast<std::uint8_t>(seed + index);
			return true;
		}

	};

	struct Fixture
	{
		ScriptedTransport transport;
		std::array<std::uint8_t, 256> message{};
		std::array<char, 1024> handshake{};
		std::array<std::uint8_t, 7> transmit{};

		WSClientOptions options()
		{
			WSClientOptions result;
			result.connect_timeout_ms = 100;
			result.io_timeout_ms = 100;
			result.message_timeout_ms = 50;
			result.close_timeout_ms = 50;
			result.message_limit = message.size();
			result.clock_context = result.random_context = &transport;
			result.milliseconds = ScriptedTransport::clock;
			result.random_bytes = ScriptedTransport::random;
			return result;
		}

		WSClientBuffers buffers()
		{
			return {message.data(), message.size(), handshake.data(), handshake.size(),
			        transmit.data(), transmit.size()};
		}

		WSClientEndpoint endpoint()
		{
			return {"127.0.0.1", 4455};
		}

	};

	void handshakeAndCoalescedData()
	{
		Fixture fixture;
		fixture.transport.greeting = frame(1, "hello");
		WSClient client(fixture.transport, fixture.buffers(), fixture.options());
		auto endpoint = fixture.endpoint();
		const WSClientHeader header{"X-Test", "value"};
		endpoint.headers = &header;
		endpoint.header_count = 1;
		CHECK(client.connect(endpoint));
		CHECK(client.connected());
		CHECK(fixture.transport.request.find("Host: 127.0.0.1:4455\r\n") != std::string::npos);
		CHECK(fixture.transport.request.find("X-Test: value\r\n") != std::string::npos);
		const auto event = client.receive(10);
		CHECK(event.type == WSClientEventType::Text && text(event.payload) == "hello");
		CHECK(client.abort());
		CHECK(fixture.transport.closes == 1);
	}

	void rejectedResponses()
	{
		for(unsigned test = 0; test < 8; ++test)
		{
			Fixture fixture;
			auto endpoint = fixture.endpoint();
			if(test == 0) fixture.transport.bad_accept = true;

			if(test == 1) fixture.transport.response_status = 403;

			if(test == 2) fixture.transport.selected_protocol = "unoffered";

			if(test == 3)
			{
				endpoint.subprotocol = "obswebsocket.json";
				fixture.transport.selected_protocol = "different";
			}

			if(test == 4) endpoint.subprotocol = "obswebsocket.json";

			if(test == 5) fixture.transport.extra_headers = "Sec-WebSocket-Extensions: permessage-deflate\r\n";

			if(test == 6) fixture.transport.extra_headers = "Transfer-Encoding: chunked\r\n";

			if(test == 7) fixture.transport.extra_headers = "Content-Length: 0\r\n";

			WSClient client(fixture.transport, fixture.buffers(), fixture.options());
			const auto result = client.connect(endpoint);
			CHECK(result.error == WSClientError::Handshake);
			CHECK(result.http_status == (test == 1 ? 403 : 101));
			CHECK(!client.connected() && fixture.transport.closes == 1);
		}
		Fixture fixture;
		fixture.transport.selected_protocol = "obswebsocket.json";
		auto endpoint = fixture.endpoint();
		endpoint.subprotocol = "obswebsocket.json";
		WSClient client(fixture.transport, fixture.buffers(), fixture.options());
		CHECK(client.connect(endpoint));
	}

	void rejectMalformedStatusLine()
	{
		for(const auto *line : {"HTTP/1.1 101\r\n", "HTTP/1.1 101 Test\x01invalid\r\n"})
		{
			Fixture fixture;
			fixture.transport.status_line = line;
			WSClient client(fixture.transport, fixture.buffers(), fixture.options());
			const auto result = client.connect(fixture.endpoint());
			CHECK(result.error == WSClientError::Handshake);
			CHECK(!client.connected() && fixture.transport.closes == 1);
		}
	}

	void rejectRequestInjection()
	{
		for(unsigned test = 0; test < 6; ++test)
		{
			Fixture fixture;
			auto endpoint = fixture.endpoint();
			WSClientHeader header{"X-Test", "value"};
			if(test == 0) endpoint.path = "/test\r\nX-Injected: yes";

			if(test == 1) endpoint.host = "localhost\r\nX-Injected: yes";

			if(test == 2) header.name = "X Test";

			if(test == 3) header.value = "value\r\nX-Injected: yes";

			if(test == 4) header.name = "Sec-WebSocket-Key";

			if(test == 5) header.name = "Content-Length";

			endpoint.headers = &header;
			endpoint.header_count = 1;
			WSClient client(fixture.transport, fixture.buffers(), fixture.options());
			CHECK(client.connect(endpoint).error == WSClientError::InvalidArgument);
			CHECK(fixture.transport.opens == 0 && fixture.transport.closes == 0);
		}
	}

	void partialWritesAndMasking()
	{
		Fixture fixture;
		fixture.transport.write_chunk = 3;
		fixture.transport.write_block_every = 3;
		fixture.transport.read_chunk = 1;
		WSClient client(fixture.transport, fixture.buffers(), fixture.options());
		CHECK(client.connect(fixture.endpoint()));
		fixture.transport.writes = 0;
		fixture.transport.outgoing.clear();
		const std::string source = "unchanged application-owned text";
		const auto original = source;
		CHECK(client.sendText(source));
		CHECK(source == original);
		const auto first = fixture.transport.outgoing;
		CHECK((first[1] & 0x80) != 0);
		CHECK(first.size() == source.size() + 6);
		std::array<std::uint8_t, 256> decoded_storage{};
		FrameDecoder decoder(decoded_storage.data(), decoded_storage.size(), decoded_storage.size());
		const auto decoded = decoder.consume(first.data(), first.size());
		CHECK(decoded.status == DecodeStatus::Message && !decoded.binary);
		CHECK(decoded.consumed == first.size() && text(decoded.payload) == source);
		fixture.transport.outgoing.clear();
		CHECK(client.sendText(source));
		CHECK(!std::equal(first.begin() + 2, first.begin() + 6, fixture.transport.outgoing.begin() + 2));
	}

	void partialFramesAndMessageDeadline()
	{
		Fixture fixture;
		WSClient client(fixture.transport, fixture.buffers(), fixture.options());
		CHECK(client.connect(fixture.endpoint()));
		const auto bytes = frame(1, "split message");
		fixture.transport.queue({bytes.begin(), bytes.begin() + 3});
		CHECK(client.receive(5).type == WSClientEventType::Idle);
		CHECK(client.connected());
		fixture.transport.queue({bytes.begin() + 3, bytes.end()});
		const auto message = client.receive(5);
		CHECK(message.type == WSClientEventType::Text && text(message.payload) == "split message");
		fixture.transport.queue({0x81});
		CHECK(client.receive(5).type == WSClientEventType::Idle);
		fixture.transport.time += 51;
		const auto timed_out = client.receive(5);
		CHECK(timed_out.type == WSClientEventType::Error && timed_out.error == WSClientError::Timeout);
		CHECK(!client.connected() && fixture.transport.closes == 1);
	}

	void controlsDoNotStartMessageDeadline()
	{
		Fixture fixture;
		WSClient client(fixture.transport, fixture.buffers(), fixture.options());
		CHECK(client.connect(fixture.endpoint()));
		fixture.transport.queue(frame(9, "ping"));
		CHECK(client.receive(5).type == WSClientEventType::Idle);
		const auto &sent = fixture.transport.outgoing;
		CHECK(!sent.empty() && (sent[0] & 0x0f) == 10 && (sent[1] & 0x80));
		std::array<std::uint8_t, 16> decoded_storage{};
		FrameDecoder decoder(decoded_storage.data(), decoded_storage.size(), decoded_storage.size());
		const auto pong = decoder.consume(sent.data(), sent.size());
		CHECK(pong.status == DecodeStatus::Pong && text(pong.payload) == "ping");
		fixture.transport.time += 51;
		CHECK(client.receive(5).type == WSClientEventType::Idle);
		CHECK(client.connected());
		fixture.transport.queue(frame(10, "pong"));
		CHECK(client.receive(5).type == WSClientEventType::Pong);
		fixture.transport.time += 51;
		CHECK(client.receive(5).type == WSClientEventType::Idle);
		CHECK(client.connected());
	}

	void closeAndReconnect()
	{
		Fixture fixture;
		WSClient client(fixture.transport, fixture.buffers(), fixture.options());
		CHECK(client.connect(fixture.endpoint()));
		fixture.transport.queue(frame(8, std::string("\x03\xe8", 2)));
		CHECK(client.close());
		CHECK(!client.connected() && fixture.transport.closes == 1);
		CHECK(client.connect(fixture.endpoint()));
		CHECK(fixture.transport.opens == 2);
		CHECK(client.abort());
		CHECK(fixture.transport.closes == 2);
		CHECK(client.abort());
		CHECK(fixture.transport.closes == 2);
	}

	void closeUsesIndependentDeadline()
	{
		Fixture fixture;
		WSClient client(fixture.transport, fixture.buffers(), fixture.options());
		CHECK(client.connect(fixture.endpoint()));
		// An unfinished fragmented message owns the old message deadline.
		fixture.transport.queue({0x01, 0x01, static_cast<std::uint8_t>('a')});
		CHECK(client.receive(5).type == WSClientEventType::Idle);
		fixture.transport.time += 40;
		fixture.transport.incoming_ready_at = fixture.transport.time + 15;
		fixture.transport.queue(frame(8, std::string("\x03\xe8", 2)));
		CHECK(client.close());
		CHECK(fixture.transport.time >= fixture.transport.incoming_ready_at);
		CHECK(!client.connected() && fixture.transport.closes == 1);
	}

	void failuresAndRetainedOwnership()
	{
		{
			Fixture fixture;
			WSClient client(fixture.transport, fixture.buffers(), fixture.options());
			CHECK(client.connect(fixture.endpoint()));
			fixture.transport.reset_reads = true;
			const auto event = client.receive(5);
			CHECK(event.type == WSClientEventType::Error && event.error == WSClientError::Transport);
			CHECK(fixture.transport.closes == 1 && !client.connected());
		}
		{
			Fixture fixture;
			WSClient client(fixture.transport, fixture.buffers(), fixture.options());
			CHECK(client.connect(fixture.endpoint()));
			fixture.transport.end_reads = true;
			const auto event = client.receive(5);
			CHECK(event.type == WSClientEventType::Error && event.error == WSClientError::PeerClosed);
			CHECK(fixture.transport.closes == 1);
		}
		{
			Fixture fixture;
			fixture.transport.retain_close = true;
			{
				WSClient client(fixture.transport, fixture.buffers(), fixture.options());
				CHECK(client.connect(fixture.endpoint()));
				CHECK(!client.takeUnclosedHandle().valid);
				CHECK(client.abort().error == WSClientError::Transport);
				CHECK(client.abort().error == WSClientError::Transport);
				CHECK(client.connect(fixture.endpoint()).error == WSClientError::InvalidState);
				auto retained = client.takeUnclosedHandle();
				CHECK(retained.valid && fixture.transport.active);
				CHECK(!client.takeUnclosedHandle().valid);
				CHECK(client.abort());
				CHECK(fixture.transport.closes == 1);
				fixture.transport.retain_close = false;
				CHECK(fixture.transport.close(retained).released);
				CHECK(!retained.valid && !fixture.transport.active);
			}
			CHECK(fixture.transport.closes == 2 && !fixture.transport.active);
		}
	}

	void boundedTimeoutsAndLimits()
	{
		for(unsigned test = 0; test < 4; ++test)
		{
			Fixture fixture;
			fixture.transport.connection_pending = test == 0;
			fixture.transport.connection_ready = test != 0;
			fixture.transport.reply_handshake = test != 1;
			fixture.transport.entropy_available = test != 2;
			WSClient client(fixture.transport, fixture.buffers(), fixture.options());
			const auto connected = client.connect(fixture.endpoint());
			if(test < 3)
			{
				CHECK(connected.error == (test == 2 ? WSClientError::Entropy : WSClientError::Timeout));
				CHECK(fixture.transport.time <= 110);
				CHECK(fixture.transport.closes == 1);
			}
			else
			{
				CHECK(connected);
				fixture.transport.queue(frame(2, std::string(257, 'x')));
				const auto event = client.receive(10);
				CHECK(event.type == WSClientEventType::Error && event.error == WSClientError::MessageTooLarge);
				CHECK(event.close_code == 1009 && fixture.transport.closes == 1);
			}
		}
	}

	void invalidPayloadAndStalledSend()
	{
		Fixture fixture;
		WSClient client(fixture.transport, fixture.buffers(), fixture.options());
		CHECK(client.connect(fixture.endpoint()));
		CHECK(client.sendText(std::string("\xc0\xaf", 2)).error == WSClientError::InvalidArgument);
		CHECK(client.sendBinary({fixture.transmit.data(), 1}).error == WSClientError::InvalidArgument);
		CHECK(client.ping({fixture.message.data(), 126}).error == WSClientError::InvalidArgument);
		CHECK(client.connected() && fixture.transport.outgoing.empty());
		fixture.transport.block_writes = true;
		const auto started = fixture.transport.time;
		CHECK(client.sendText("blocked").error == WSClientError::Timeout);
		CHECK(fixture.transport.time - started == 100);
		CHECK(fixture.transport.closes == 1);
	}

	void maskedServerIsRejected()
	{
		Fixture fixture;
		WSClient client(fixture.transport, fixture.buffers(), fixture.options());
		CHECK(client.connect(fixture.endpoint()));
		fixture.transport.queue({0x81, 0x81, 1, 2, 3, 4, static_cast<std::uint8_t>('x' ^ 1)});
		const auto event = client.receive(5);
		CHECK(event.type == WSClientEventType::Error && event.error == WSClientError::Protocol);
		CHECK(event.close_code == 1002 && fixture.transport.closes == 1);
	}

}

int main()
{
	handshakeAndCoalescedData();
	rejectedResponses();
	rejectMalformedStatusLine();
	rejectRequestInjection();
	partialWritesAndMasking();
	partialFramesAndMessageDeadline();
	controlsDoNotStartMessageDeadline();
	closeAndReconnect();
	closeUsesIndependentDeadline();
	failuresAndRetainedOwnership();
	boundedTimeoutsAndLimits();
	invalidPayloadAndStalledSend();
	maskedServerIsRejected();
	std::printf("WS_CLIENT_PASS checks=%u\n", checks);
}
