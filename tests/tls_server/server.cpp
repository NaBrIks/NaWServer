// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Oleg Kozhevnikov

#include <NaWServer/backends/tcp.h>
#include <NaWServer/backends/tcp_sse.h>
#if defined(_WIN32)
#include <NaWServer/backends/windows_tcp.h>
#else
#include <NaWServer/backends/linux_tcp.h>
#endif
#if NAWSERVER_TLS_SERVER
#include <NaWServer/backends/tls_transport.h>
#include <fstream>
#include <vector>
#endif
#include <NaWServer/handler_static.h>
#include <NaWServer/http_server.h>
#include <NaWServer/route.h>
#include <NaWServer/sse.h>
#include <NaWServer/websocket.h>
#include <iostream>
#include <string>

namespace
{
	using namespace NaWServer;

#if NAWSERVER_TLS_SERVER
	std::vector<std::uint8_t> readPem(const char *path)
	{
		std::ifstream stream(path, std::ios::binary | std::ios::ate);
		const std::streamoff size = stream.tellg();
		if(size <= 0 || size > 32 * 1024) return {};

		// Leave one terminating NUL for the Mbed TLS PEM parser.
		std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size) + 1, 0);
		stream.seekg(0);
		if(!stream.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(size))) return {};

		return bytes;
	}

	tcp::TlsCertificateBytes credentialBytes(const std::vector<std::uint8_t> &bytes)
	{
		return {bytes.data(), bytes.size()};
	}

	const char *replacementStatus(tcp::Status status)
	{
		switch(status)
		{
		case tcp::Status::Ok: return "OK";
		case tcp::Status::WouldBlock: return "BUSY";
		case tcp::Status::InvalidArgument:
		case tcp::Status::Fatal: return "REJECTED";
		default: return "UNEXPECTED";
		}
	}
#endif

	struct EventEndpoint
	{
		sse::EventSource &events;

		SendResult operator()(Request &request, Response &response)
		{
			sse::Frame frame;
			if(sse::encode({"tls-fixture-event", "probe", "1", std::nullopt}, frame) != sse::EncodeResult::Ok)
				return SendResult::TransportError;

			const auto opened = events.open(request, response);
			if(opened.active && events.publish(opened.token, frame) != sse::Publish::Queued)
				return SendResult::TransportError;

			return opened.result;
		}
	};

} // namespace

int main(int argc, char *argv[])
{
	using namespace NaWServer;

#if defined(_WIN32)
	tcp::WindowsTransport native;
#else
	tcp::LinuxTransport native;
#endif
#if NAWSERVER_TLS_SERVER
	if(argc != 5)
	{
		std::cerr << "Expected two certificate and private key pairs\n";
		return 1;
	}

	const auto certificate = readPem(argv[1]);
	const auto private_key = readPem(argv[2]);
	if(certificate.empty() || private_key.empty())
	{
		std::cerr << "Expected readable, nonempty certificate and private key files\n";
		return 1;
	}

	tcp::TlsTransport tls(native);
	tcp::TlsServerOptions tls_options;
	tls_options.certificate = credentialBytes(certificate);
	tls_options.private_key = credentialBytes(private_key);
	const auto configured = tls.configure(tls_options);
	if(configured.status != tcp::Status::Ok)
	{
		std::cerr << "TLS configuration failed " << configured.native_error << '\n';
		return 1;
	}

	tcp::Transport &transport = tls;
#else
	(void)argv;
	if(argc != 1) return 1;
	tcp::Transport &transport = native;
#endif
	if(native.start().status != tcp::Status::Ok) return 1;

	TcpOptions options;
	options.bind_address = "127.0.0.1";
	options.port = 0;
	options.http_memory.enabled = true;
	options.buffer_memory.max_bytes = 256 * 1024;
	options.managed.stream_bytes_per_client = 96 * 1024;
	options.websocket_tx_block_size = 24 * 1024;
	TcpHttpBackend backend(transport, options);
	sse::TcpAdapter adapter(backend);
	sse::EventSource events(adapter);
	EventEndpoint endpoint{events};
	HandlerStaticUriText health("/health", "tls-fixture-ready");
	WebSocketLimits websocket_limits;
	websocket_limits.max_message_size = 20 * 1024;
	websocket_limits.max_pending_bytes = 24 * 1024;
	WebSocketEndpoint websocket("/ws", websocket_limits);
	websocket.onMessage([](WebSocketClient *client, const std::uint8_t *bytes, std::size_t size, bool binary)
	{
		if(binary)
		{
			(void)client->send_binary(bytes, size);
		}
		else
		{
			const std::string text(reinterpret_cast<const char *>(bytes), size);
			(void)client->send(text.c_str());
		}
	});
	Route stream("/events", HttpMethod::Get, EndpointRef(endpoint));
	HandlerBase *const routes[]{&health, &websocket, &stream};
	HttpServer server(backend, routes);
	if(!events.start()) return 2;

	if(server.begin() != HttpError::Ok)
	{
		(void)events.stop(3000);
		(void)native.stop();
		return 2;
	}

	std::cout << "PORT " << backend.port() << std::endl;
	// The runner owns stdin and always closes it after completing probes.
#if NAWSERVER_TLS_SERVER
	std::string command;
	while(std::getline(std::cin, command))
	{
		if(command == "bad-pair")
		{
			const auto next_certificate = readPem(argv[3]);
			const auto result = tls.replaceCredentials(credentialBytes(next_certificate), credentialBytes(private_key));
			std::cout << "REPLACE " << replacementStatus(result.status) << std::endl;
		}
		else if(command == "next")
		{
			const auto next_certificate = readPem(argv[3]);
			const auto next_private_key = readPem(argv[4]);
			const auto result = tls.replaceCredentials(credentialBytes(next_certificate), credentialBytes(next_private_key));
			std::cout << "REPLACE " << replacementStatus(result.status) << std::endl;
		}
		else if(command == "previous")
		{
			const auto result = tls.replaceCredentials(credentialBytes(certificate), credentialBytes(private_key));
			std::cout << "REPLACE " << replacementStatus(result.status) << std::endl;
		}
		else
		{
			std::cout << "REPLACE UNEXPECTED" << std::endl;
		}
	}
#else
	(void)std::cin.get();
#endif
	const bool sse_stopped = events.stop(3000);
	const bool http_stopped = server.end() == HttpError::Ok;
	const bool tcp_stopped = native.stop().status == tcp::Status::Ok;
	return sse_stopped && http_stopped && tcp_stopped ? 0 : 3;
}
