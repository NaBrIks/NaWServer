// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Oleg Kozhevnikov

#pragma once

#include <NaWServer/backends/tcp_transport.h>

#include <mbedtls/ssl.h>
#include <mbedtls/version.h>
#include <mbedtls/x509_crt.h>

#if MBEDTLS_VERSION_MAJOR < 4
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#endif

namespace NaWServer::tcp::detail
{

	// One parsed certificate chain and private key per transport. Keep it alive
	// until the last borrowing session has been reset or destroyed. The owning
	// transport serializes calls because sessions share the private key and RNG.
	class MbedTlsServerContext
	{
	public:
		MbedTlsServerContext();
		~MbedTlsServerContext();
		MbedTlsServerContext(const MbedTlsServerContext &) = delete;
		MbedTlsServerContext &operator=(const MbedTlsServerContext &) = delete;

		// Initialize before accepting sessions. PEM sizes include the terminator;
		// DER sizes are exact.
		int configure(const std::uint8_t *certificate, std::size_t certificate_size,
		    const std::uint8_t *key, std::size_t key_size);

	private:
		friend class MbedTlsSession;

		void initialize();
		void clear();

		mbedtls_ssl_config config_;
		mbedtls_x509_crt certificate_;
		mbedtls_pk_context key_;
#if MBEDTLS_VERSION_MAJOR < 4
		mbedtls_entropy_context entropy_;
		mbedtls_ctr_drbg_context random_;
#endif
		bool configured_ = false;
	};

	class MbedTlsSession
	{
	public:
		MbedTlsSession();
		~MbedTlsSession();
		MbedTlsSession(const MbedTlsSession &) = delete;
		MbedTlsSession &operator=(const MbedTlsSession &) = delete;

		int begin(MbedTlsServerContext &server, Transport &transport, Handle handle);
		int handshake();
		int read(std::uint8_t *destination, std::size_t size);
		int write(const std::uint8_t *bytes, std::size_t size);
		int closeNotify();
		bool hasPendingInput() const;
		void reset();

	private:
		static int send(void *opaque, const unsigned char *bytes, std::size_t size);
		static int receive(void *opaque, unsigned char *destination, std::size_t size);
		static int bioResult(IoResult result, std::size_t requested, bool write);

		mbedtls_ssl_context ssl_;
		MbedTlsServerContext *server_ = nullptr;
		Transport *transport_ = nullptr;
		Handle handle_;
	};

} // namespace NaWServer::tcp::detail
