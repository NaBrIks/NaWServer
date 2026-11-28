// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Oleg Kozhevnikov

#pragma once

#include <NaWServer/backends/tcp_transport.h>

#ifndef NAWSERVER_TLS_CLIENT
#define NAWSERVER_TLS_CLIENT 0
#endif

#include <mbedtls/ssl.h>
#include <mbedtls/version.h>
#include <mbedtls/x509_crt.h>

#if MBEDTLS_VERSION_MAJOR < 4
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#endif

namespace NaWServer::tcp::detail
{

	// Config and identity storage shared by the client and server implementations.
	// The owning transport serializes sessions using the same private key and RNG.
	class MbedTlsContext
	{
	public:
		MbedTlsContext();
		~MbedTlsContext();
		MbedTlsContext(const MbedTlsContext &) = delete;
		MbedTlsContext &operator=(const MbedTlsContext &) = delete;

	private:
		friend class MbedTlsClientContext;
		friend class MbedTlsServerContext;
		friend class MbedTlsSession;

		void initialize();
		void clear();
		int setup(int endpoint, bool tls12_only);
		int loadIdentity(const std::uint8_t *certificate, std::size_t certificate_size,
		    const std::uint8_t *key, std::size_t key_size);
		int resetOnError(int error);

		mbedtls_ssl_config config_;
		mbedtls_x509_crt certificate_;
		mbedtls_pk_context key_;
#if MBEDTLS_VERSION_MAJOR < 4
		mbedtls_entropy_context entropy_;
		mbedtls_ctr_drbg_context random_;
#endif
		bool configured_ = false;
	};

#if NAWSERVER_TLS_SERVER
	// Keep the parsed server identity alive until its last borrowing session ends.
	class MbedTlsServerContext
	{
	public:
		// PEM sizes include the terminator; DER sizes are exact.
		int configure(const std::uint8_t *certificate, std::size_t certificate_size,
		    const std::uint8_t *key, std::size_t key_size);

	private:
		friend class MbedTlsSession;

		MbedTlsContext context_;
	};
#endif

#if NAWSERVER_TLS_CLIENT
	class MbedTlsClientContext
	{
	public:
		// A trust anchor is mandatory. The client certificate and key are optional as a pair.
		int configure(const std::uint8_t *ca, std::size_t ca_size, const std::uint8_t *certificate,
		    std::size_t certificate_size, const std::uint8_t *key, std::size_t key_size,
		    bool tls12_only);

	private:
		friend class MbedTlsSession;

		struct Trust
		{
			mbedtls_x509_crt chain;
			Trust();
			~Trust();
			Trust(const Trust &) = delete;
			Trust &operator=(const Trust &) = delete;
		};

		// The SSL config borrows the trust chain, which outlives it.
		Trust trust_;
		MbedTlsContext context_;
	};
#endif

	class MbedTlsSession
	{
	public:
		MbedTlsSession();
		~MbedTlsSession();
		MbedTlsSession(const MbedTlsSession &) = delete;
		MbedTlsSession &operator=(const MbedTlsSession &) = delete;

#if NAWSERVER_TLS_SERVER
		int begin(MbedTlsServerContext &server, Transport &transport, Handle handle);
#endif
#if NAWSERVER_TLS_CLIENT
		int begin(MbedTlsClientContext &client, Transport &transport, Handle handle, const char *server_name);
#endif
		int handshake();
		int read(std::uint8_t *destination, std::size_t size);
		int write(const std::uint8_t *bytes, std::size_t size);
		int closeNotify();
		bool hasPendingInput() const;
		void reset();

	private:
		int begin(MbedTlsContext &context, Transport &transport, Handle handle);
		static int send(void *opaque, const unsigned char *bytes, std::size_t size);
		static int receive(void *opaque, unsigned char *destination, std::size_t size);
		static int bioResult(IoResult result, std::size_t requested, bool write);

		mbedtls_ssl_context ssl_;
		Transport *transport_ = nullptr;
		Handle handle_;
	};

} // namespace NaWServer::tcp::detail
