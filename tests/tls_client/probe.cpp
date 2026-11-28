// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Oleg Kozhevnikov

#include <NaWServer/ws_client.h>
#ifdef _WIN32
#include <NaWServer/backends/windows_tcp.h>
#else
#include <NaWServer/backends/linux_tcp.h>
#endif

#include <algorithm>
#include <array>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <vector>

namespace
{

	using namespace NaWServer;
#ifdef _WIN32
	using SocketTransport = tcp::WindowsTransport;
#else
	using SocketTransport = tcp::LinuxTransport;
#endif

	constexpr std::size_t payload_size = 20000;

#if NAWSERVER_TLS_CLIENT
	std::vector<std::uint8_t> readPem(const char *path)
	{
		std::ifstream file(path, std::ios::binary | std::ios::ate);
		const std::streamoff size = file.tellg();
		if(size <= 0 || size > 32768) return {};

		std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size) + 1);
		file.seekg(0);
		if(!file.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(size))) return {};

		return bytes;
	}

	const char *connectErrorName(WSClientError error)
	{
		if(error == WSClientError::Tls) return "TLS";
		if(error == WSClientError::Timeout) return "TIMEOUT";
		if(error == WSClientError::InvalidArgument) return "ARGUMENT";
		return "OTHER";
	}
#endif

	int verifyConnection(WSClient &socket)
	{
		constexpr std::string_view text = "NaWServer outbound WebSocket";
		if(!socket.sendText(text)) return 5;

		auto event = socket.receive(2000);
		if(event.type != WSClientEventType::Text ||
		    std::string_view(reinterpret_cast<const char *>(event.payload.data()), event.payload.size()) != text)
			return 6;

		std::array<std::uint8_t, payload_size> payload{};
		for(unsigned iteration = 0; iteration < 3; ++iteration)
		{
			for(std::size_t index = 0; index < payload.size(); ++index)
				payload[index] = static_cast<std::uint8_t>((index + iteration) % 251);

			if(!socket.sendBinary({payload.data(), payload.size()})) return 7;

			event = socket.receive(2000);
			if(event.type != WSClientEventType::Binary || event.payload.size() != payload.size() ||
			    !std::equal(payload.begin(), payload.end(), event.payload.data()))
				return 8;
		}

		const std::uint8_t ping[] = {0x12, 0x34};
		if(!socket.ping({ping, sizeof(ping)})) return 9;

		event = socket.receive(2000);
		if(event.type != WSClientEventType::Pong || event.payload.size() != sizeof(ping) ||
		    !std::equal(std::begin(ping), std::end(ping), event.payload.data()))
			return 10;

		if(!socket.close(1000) || socket.connected()) return 11;

		std::cout << "OK\n";
		return 0;
	}

	int run(SocketTransport &transport, std::uint16_t port, int argc, char **argv)
	{
		std::array<std::uint8_t, payload_size> receive{};
		std::array<char, 1024> handshake{};
		std::array<std::uint8_t, 1024> transmit{};
		WSClientOptions options;
		options.connect_timeout_ms = 1500;
		options.message_limit = payload_size;
		WSClient client(transport,
		    {receive.data(), receive.size(), handshake.data(), handshake.size(), transmit.data(), transmit.size()},
		    options);
		WSClientEndpoint endpoint;
		endpoint.address = "127.0.0.1";
		endpoint.port = port;
		endpoint.path = "/echo";

#if NAWSERVER_TLS_CLIENT
		WSClientTlsOptions tls;
		std::vector<std::uint8_t> ca, certificate, key;
		if(argc == 4 || argc == 6)
		{
			tls.server_name = argv[2];
			ca = readPem(argv[3]);
			if(ca.empty()) return 2;

			tls.ca = {ca.data(), ca.size()};
			if(argc == 6)
			{
				certificate = readPem(argv[4]);
				key = readPem(argv[5]);
				if(certificate.empty() || key.empty()) return 2;

				tls.client_certificate = {certificate.data(), certificate.size()};
				tls.private_key = {key.data(), key.size()};
				tls.tls12_only = true;
			}
			endpoint.tls = &tls;
		}
		else if(argc != 2) return 2;
#else
		(void)argv;
		if(argc != 2) return 2;
#endif

		const auto connected = client.connect(endpoint);
		if(!connected)
		{
#if NAWSERVER_TLS_CLIENT
			std::cout << "CONNECT_ERROR " << connectErrorName(connected.error) << ' ' << connected.native_error << '\n';
#else
			std::cout << "CONNECT_ERROR " << static_cast<int>(connected.error) << ' ' << connected.native_error << '\n';
#endif
			return 4;
		}
		return verifyConnection(client);
	}

}

int main(int argc, char **argv)
{
	if(argc < 2) return 2;

	char *end = nullptr;
	const auto number = std::strtoul(argv[1], &end, 10);
	if(!number || number > 65535 || number == 443 || !end || *end) return 2;

	SocketTransport transport;
	if(transport.start().status != tcp::Status::Ok) return 3;

	const auto result = run(transport, static_cast<std::uint16_t>(number), argc, argv);
	return transport.stop().status == tcp::Status::Ok ? result : 12;
}
