// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Oleg Kozhevnikov

#pragma once

#include <NaWServer/backends/tcp_transport.h>
#include <NaWServer/request_body.h>
#include <memory>
#include <string_view>

#ifndef NAWSERVER_WS_CLIENT
#define NAWSERVER_WS_CLIENT 0
#endif

#ifndef NAWSERVER_TLS_CLIENT
#define NAWSERVER_TLS_CLIENT 0
#endif

#if NAWSERVER_WS_CLIENT
namespace NaWServer
{
	enum class WSClientError
	{
		None, InvalidArgument, InvalidState, OutOfMemory, Entropy, Connect,
		Timeout, Transport, Handshake, Protocol, MessageTooLarge, PeerClosed, Tls
	};

	struct WSClientResult
	{
		WSClientError error = WSClientError::None;
		int native_error = 0;
		int http_status = 0;
		explicit operator bool() const {
			return error == WSClientError::None;
		}
	};

	struct WSClientBuffers
	{
		std::uint8_t *message = nullptr;
		std::size_t message_capacity = 0;
		char *handshake = nullptr;
		std::size_t handshake_capacity = 0;
		std::uint8_t *transmit = nullptr;
		std::size_t transmit_capacity = 0;
	};

	struct WSClientOptions
	{
		std::uint32_t connect_timeout_ms = 3000;
		std::uint32_t io_timeout_ms = 3000;
		std::uint32_t message_timeout_ms = 5000;
		std::uint32_t close_timeout_ms = 500;
		std::size_t message_limit = 4096;
		void *random_context = nullptr;
		// Optional override. Every call must supply unpredictable bytes.
		// Native defaults use BCrypt, getrandom or active ESP RF entropy.
		bool (*random_bytes)(void *, std::uint8_t *, std::size_t) = nullptr;
		void *clock_context = nullptr;
		std::uint64_t (*milliseconds)(void *) = nullptr;
	};

	struct WSClientHeader
	{
		std::string_view name;
		std::string_view value;
	};

#if NAWSERVER_TLS_CLIENT
	struct WSClientTlsBytes
	{
		const std::uint8_t *data = nullptr;
		std::size_t size = 0;
	};

	struct WSClientTlsOptions
	{
		// Expected server name and TLS SNI. Independent of TCP IP and HTTP Host.
		const char *server_name = nullptr;
		// Trusted CA is mandatory. The client identity pair is optional.
		// PEM sizes include the trailing NUL; DER sizes are exact.
		WSClientTlsBytes ca, client_certificate, private_key;
		bool tls12_only = false;
	};
#endif

	struct WSClientEndpoint
	{
		const char *address = nullptr; // Numeric IPv4, resolved by the application.
		std::uint16_t port = 0;
		const char *host = nullptr; // HTTP Host, defaults to address:port.
		const char *path = "/";
		const char *subprotocol = nullptr; // One offered token, validated in the reply.
		const WSClientHeader *headers = nullptr;
		std::size_t header_count = 0;
#if NAWSERVER_TLS_CLIENT
		// Borrowed only during connect. Null selects plain WebSocket.
		const WSClientTlsOptions *tls = nullptr;
#endif
	};

	enum class WSClientEventType { Idle, Text, Binary, Pong, Closed, Error };

	struct WSClientEvent
	{
		WSClientEventType type = WSClientEventType::Idle;
		ByteView payload;
		std::uint16_t close_code = 0;
		WSClientError error = WSClientError::None;
	};

	// Outgoing RFC 6455 connection, distinct from the server's WebSocketClient peer.
	// One application owner calls all methods. No worker, callbacks or reconnect loop.
	// Buffers and transport outlive this object. Buffer ranges must be disjoint.
	// Message views last until the next receive/connect/abort or caller buffer write.
	// TX borrows the input for the duration of send and masks through bounded scratch.
	class WSClient
	{
		struct Impl;
		tcp::Transport &transport_;
		WSClientBuffers buffers_;
		WSClientOptions options_;
		std::unique_ptr<Impl> impl_;

	public:
		WSClient(tcp::Transport &transport, WSClientBuffers buffers, WSClientOptions options = {});
		~WSClient();
		WSClient(const WSClient &) = delete;
		WSClient &operator=(const WSClient &) = delete;

		WSClientResult connect(const WSClientEndpoint &endpoint);
		bool connected() const;
		WSClientResult sendText(std::string_view text);
		WSClientResult sendBinary(ByteView bytes);
		WSClientResult ping(ByteView bytes = {});
		// Finite polling. Idle preserves a partially received frame. The independent
		// message deadline prevents indefinite partial-frame retention across polls.
		// Ping is answered automatically, including between message fragments.
		// A control reply may take up to io_timeout_ms beyond the polling budget.
		WSClientEvent receive(std::uint32_t timeout_ms);
		WSClientResult close(std::uint16_t code = 1000);
		// At most one native close attempt. A retained handle stays owned here.
		WSClientResult abort();
		// Explicit ownership handoff after an unreleased native close. The caller
		// retains the transport and decides recovery; this client never retries.
		tcp::Handle takeUnclosedHandle();
	};
}
#endif
