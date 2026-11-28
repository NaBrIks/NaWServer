// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Oleg Kozhevnikov

#pragma once

#include <NaWServer/backends/tcp_transport.h>

#if NAWSERVER_TLS_SERVER
#include <memory>

namespace NaWServer::tcp
{

	struct TlsCertificateBytes
	{
		const std::uint8_t *data = nullptr;
		std::size_t size = 0;

		// Convenience for compiled-in PEM text, including its trailing NUL.
		template <std::size_t Size>
		static TlsCertificateBytes pem(const char (&bytes)[Size]) noexcept
		{
			return {reinterpret_cast<const std::uint8_t *>(bytes), Size};
		}
	};

	struct TlsServerOptions
	{
		// PEM input includes the trailing NUL. DER uses the exact byte length.
		TlsCertificateBytes certificate, private_key;
		std::uint16_t max_sessions = 4, max_handshakes = 1;
		std::uint32_t handshake_timeout_ms = 3000;
	};

	// One encrypted listener over the supplied native transport, which must
	// outlive this object. Stop the server (and SSE producers) before destruction.
	// Use direct TX. A retry after WouldBlock must offer the same write buffer and
	// length. No application buffer is dereferenced after its call returns.
	class TlsTransport final : public Transport
	{
		struct Impl;
		Transport &native_;
		std::unique_ptr<Impl> impl_;

		CloseResult finish(Handle &handle, bool graceful);

	public:
		explicit TlsTransport(Transport &native);
		~TlsTransport() override;
		TlsTransport(const TlsTransport &) = delete;
		TlsTransport &operator=(const TlsTransport &) = delete;

		// Parse credentials once, before listening. The caller can release the
		// supplied bytes after configure. A nonzero native_error is a TLS error.
		OperationResult configure(const TlsServerOptions &options);
		// Validate before publishing to new sockets. Existing sessions keep their
		// identity. WouldBlock means the preceding identity is still in use; at
		// most two parsed identities live at once. Input is borrowed for the call.
		OperationResult replaceCredentials(TlsCertificateBytes certificate, TlsCertificateBytes private_key);
		ListenerResult openListener(const char *address, std::uint16_t port, int backlog) override;
		AcceptResult accept(Handle listener) override;
		int listenerError(Handle listener) override;
		PeerAddress peerAddress(Handle handle) override;
		IoResult readSome(Handle handle, std::uint8_t *destination, std::size_t capacity) override;
		IoResult writeSome(Handle handle, const std::uint8_t *bytes, std::size_t size) override;
		WaitResult wait(const Interest *interests, Ready *ready, std::size_t count,
		    std::uint32_t timeout_ms) override;
		OperationResult shutdownWrite(Handle handle) override;
		CloseResult close(Handle &handle) override;
		CloseResult abort(Handle &handle) override;
		bool supportsQueuedTransmission() const override { return false; }
	};

} // namespace NaWServer::tcp
#endif
