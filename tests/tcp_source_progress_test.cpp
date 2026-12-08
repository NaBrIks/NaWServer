// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Oleg Kozhevnikov

#include <NaWServer/backends/tcp.h>
#include "backends/tcp/http_connection_manager.h"
#include "backends/tcp/queued_transport.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

namespace
{
	using namespace NaWServer;
	using namespace NaWServer::tcp;
	using namespace NaWServer::tcp::detail;

	void check(bool value, int line)
	{
		if(!value)
		{
			std::printf("SOURCE_PROGRESS_FAIL %d\n", line);
			std::fflush(stdout);
			std::_Exit(1);
		}
	}

#define CHECK(value) check(static_cast<bool>(value), __LINE__)

	class Native final : public Transport
	{
		std::string_view input_;
		bool block_next_;

	public:
		std::string output;
		bool closed = false;
		bool aborted = false;

		Native(std::string_view input, bool direct) : input_(input), block_next_(direct)
		{
		}

		ListenerResult openListener(const char *, std::uint16_t, int) override
		{
			return {Status::Ok, 0, {1, true}, 12345, {}};
		}

		AcceptResult accept(Handle) override
		{
			return {Status::Ok, 0, {2, true}, {}};
		}

		IoResult readSome(Handle, std::uint8_t *bytes, std::size_t capacity) override
		{
			if(input_.empty()) return {IoStatus::WouldBlock, 0, 0};
			const auto size = std::min(capacity, input_.size());
			std::memcpy(bytes, input_.data(), size);
			input_.remove_prefix(size);
			return {IoStatus::Progress, size, 0};
		}

		IoResult writeSome(Handle, const std::uint8_t *bytes, std::size_t size) override
		{
			if(block_next_)
			{
				block_next_ = false;
				return {IoStatus::WouldBlock, 0, 0};
			}
			const auto written = std::min(size, std::size_t{3});
			output.append(reinterpret_cast<const char *>(bytes), written);
			return {IoStatus::Progress, written, 0};
		}

		WaitResult wait(const Interest *, Ready *, std::size_t, std::uint32_t) override
		{
			return {WaitStatus::Timeout, 0, 0};
		}

		OperationResult shutdownWrite(Handle) override
		{
			return {};
		}

		CloseResult close(Handle &handle) override
		{
			if(handle.value == 2)
			{
				CHECK(!closed);
				closed = true;
			}
			handle = {};
			return {Status::Ok, 0, true};
		}

		CloseResult abort(Handle &handle) override
		{
			aborted = true;
			return close(handle);
		}
	};

	struct Scenario
	{
		std::size_t ceiling;
		std::size_t payload;
		bool close_delimited;
		bool head = false;
		bool overreport = false;
	};

	struct Probe
	{
		Scenario scenario;
		std::size_t bytes_read = 0;
		unsigned reads = 0;
		unsigned ends = 0;
		unsigned releases = 0;

		static BodyReadResult read(void *context, std::size_t offset, std::uint8_t *bytes, std::size_t capacity)
		{
			auto &probe = *static_cast<Probe *>(context);
			++probe.reads;
			CHECK(offset == probe.bytes_read);
			CHECK(capacity && capacity <= probe.scenario.ceiling - offset);
			if(probe.scenario.overreport && offset == 32)
			{
				CHECK(capacity == 5);
				return {BodyReadStatus::Data, capacity + 1};
			}
			if(offset == probe.scenario.payload)
			{
				++probe.ends;
				return {BodyReadStatus::End, 0};
			}
			const auto count = std::min(capacity, probe.scenario.payload - offset);
			for(std::size_t index = 0; index < count; ++index)
				bytes[index] = static_cast<std::uint8_t>((offset + index) % 251);
			probe.bytes_read += count;
			return {BodyReadStatus::Data, count};
		}

		static void release(void *context)
		{
			++static_cast<Probe *>(context)->releases;
		}
	};

	class Handler final : public HttpRequestHandler
	{
	public:
		ExchangeDisposition handle(HttpExchange &) override
		{
			return ExchangeDisposition::Drop;
		}
	};

	void run(Scenario scenario, bool queued)
	{
		const auto request = !scenario.close_delimited ? "GET /file HTTP/1.1\r\nHost: test\r\nConnection: close\r\n\r\n" :
		    scenario.head ? "HEAD /file HTTP/1.1\r\nHost: test\r\n\r\n" : "GET /file HTTP/1.1\r\nHost: test\r\n\r\n";
		Native native(request, !queued);
		TcpOptions options;
		options.http_memory.enabled = true;
		options.keep_alive.enabled = true;
		options.no_progress_timeout_ms = 30;
		options.close_timeout_ms = 1;
		options.managed.io_slice_bytes = 32;
		options.managed.response_body_bytes = 32;
		options.transmission.enabled = queued;
		options.transmission.execution = TransmissionExecution::Cooperative;
		options.transmission.block_bytes = 32;
		options.transmission.maximum_blocks = 2;
		options.transmission.maximum_blocks_per_connection =
		    scenario.close_delimited && !scenario.overreport ? 2 : 1;
		options.transmission.maximum_bytes = 64;
		options.transmission.reserved_important_blocks = 0;
		options.transmission.step_bytes = 1;

		QueuedTransport queue(native, options.transmission, 3);
		Transport &transport = queued ? static_cast<Transport &>(queue) : static_cast<Transport &>(native);
		if(queued) CHECK(queue.valid() && queue.start());
		NaWServer::detail::BufferPool buffers;
		CHECK(buffers.initialize(options.buffer_memory, BufferGroup::Tcp));
		std::array<ConnectionSlot, 2> slots{};
		std::array<CloseState, 2> closes{};
		ConnectionRegistry registry(transport, queued ? &queue : nullptr, slots.data(), closes.data(), slots.size());
		Handler handler;
		Probe probe{scenario};
		HttpLimits limits;
		limits.max_connections = static_cast<std::uint16_t>(slots.size());
		limits.exchange_timeout_ms = 10000;
		HttpConnectionManager manager(transport, registry, buffers, options, limits, handler, &probe,
		    [](void *context, Token, http::wire::RequestParser &, ByteView, ResponseTransport response,
		        HttpRequestState &) -> ConnectionDisposition
		    {
			    auto &probe = *static_cast<Probe *>(context);
			    OwnedResponseSource source{{&probe, probe.scenario.ceiling, Probe::read, probe.scenario.close_delimited},
			        Probe::release};
			    CHECK(Response(response).sendOwnedSource(200, "application/octet-stream", std::move(source)) ==
			        SendResult::Ok);
			    return ConnectionDisposition::Http;
		    });
		CHECK(manager.valid());
		auto listener = transport.openListener(nullptr, 0, 1).handle;
		const auto client = transport.accept(listener).handle;
		CHECK(client.valid && manager.accept(client, 0));
		bool queued_at_end = false;
		// One logical tick per pump, with each TX block taking more than 30 ms.
		// The real cooperative queue must report native progress before that deadline.
		for(std::uint64_t now = 0; !native.closed; now += 5)
		{
			CHECK(now < limits.exchange_timeout_ms);
			(void)manager.pump(now);
			if(queued && !native.closed)
			{
				if(probe.ends && transport.writePressure(client).jobs) queued_at_end = true;
				(void)transport.wait(nullptr, nullptr, 0, 0);
			}
		}
		CHECK(manager.valid() && manager.cleanup() && registry.active() == 0);
		CHECK(transport.close(listener).released);
		if(queued) CHECK(queue.stop(100));

		CHECK(probe.releases == 1 && native.aborted == scenario.overreport);
		const auto split = native.output.find("\r\n\r\n");
		CHECK(split != std::string::npos);
		CHECK(native.output.find("Connection: close\r\n") != std::string::npos);
		CHECK(native.output.find("Transfer-Encoding:") == std::string::npos);
		const auto length_header = native.output.find("Content-Length:");
		if(scenario.close_delimited)
			CHECK(length_header == std::string::npos);
		else
			CHECK(native.output.find("Content-Length: 256\r\n") == length_header && length_header != std::string::npos);

		const auto expected = scenario.head ? std::size_t{0} : scenario.overreport ? 32 :
		    std::min(scenario.payload, scenario.ceiling);
		CHECK(native.output.size() - split - 4 == expected && probe.bytes_read == expected);
		CHECK(probe.ends == (!scenario.head && !scenario.overreport && scenario.payload < scenario.ceiling ? 1u : 0u));
		if(scenario.head) CHECK(probe.reads == 0);
		if(queued && scenario.payload == 117 && !scenario.head) CHECK(queued_at_end);
		for(std::size_t index = 0; index < expected; ++index)
			CHECK(static_cast<unsigned char>(native.output[split + 4 + index]) == index % 251);
	}
}

int main(int argc, char **argv)
{
	if(argc == 1)
		run({256, 256, false}, true);
	else
	{
		CHECK(argc == 2 && std::string_view(argv[1]) == "close-delimited");
		for(const auto queued : {false, true})
		{
			run({256, 117, true}, queued);
			run({37, 100, true}, queued);
			run({256, 0, true}, queued);
			run({37, 100, true, false, true}, queued);
			run({256, 117, true, true}, queued);
		}
	}
	std::puts("SOURCE_PROGRESS_PASS");
}
