// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Oleg Kozhevnikov

#include "mbedtls_session.h"

#include <climits>

#if !defined(MBEDTLS_SSL_PROTO_TLS1_2) && !defined(MBEDTLS_SSL_PROTO_TLS1_3)
#error "NaWServer server TLS requires Mbed TLS with TLS 1.2 or TLS 1.3"
#endif

#if MBEDTLS_VERSION_MAJOR >= 4 || defined(MBEDTLS_USE_PSA_CRYPTO)
#include <psa/crypto.h>
#endif

namespace NaWServer::tcp::detail
{

	MbedTlsServerContext::MbedTlsServerContext()
	{
		initialize();
	}

	MbedTlsServerContext::~MbedTlsServerContext()
	{
		clear();
	}

	void MbedTlsServerContext::initialize()
	{
		mbedtls_ssl_config_init(&config_);
		mbedtls_x509_crt_init(&certificate_);
		mbedtls_pk_init(&key_);
#if MBEDTLS_VERSION_MAJOR < 4
		mbedtls_entropy_init(&entropy_);
		mbedtls_ctr_drbg_init(&random_);
#endif
	}

	void MbedTlsServerContext::clear()
	{
		mbedtls_ssl_config_free(&config_);
		mbedtls_pk_free(&key_);
		mbedtls_x509_crt_free(&certificate_);
#if MBEDTLS_VERSION_MAJOR < 4
		mbedtls_ctr_drbg_free(&random_);
		mbedtls_entropy_free(&entropy_);
#endif
	}

	int MbedTlsServerContext::configure(const std::uint8_t *certificate, std::size_t certificate_size,
	    const std::uint8_t *key, std::size_t key_size)
	{
		if(configured_ || !certificate || !certificate_size || !key || !key_size)
			return MBEDTLS_ERR_SSL_BAD_INPUT_DATA;

#if MBEDTLS_VERSION_MAJOR >= 4 || defined(MBEDTLS_USE_PSA_CRYPTO)
		if(psa_crypto_init() != PSA_SUCCESS) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
#endif
		int result = mbedtls_ssl_config_defaults(&config_, MBEDTLS_SSL_IS_SERVER,
		    MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
#if MBEDTLS_VERSION_MAJOR < 4
		if(!result)
		{
			const unsigned char label[] = "NaWServer TLS";
			result = mbedtls_ctr_drbg_seed(&random_, mbedtls_entropy_func, &entropy_, label, sizeof(label) - 1);
			if(!result) mbedtls_ssl_conf_rng(&config_, mbedtls_ctr_drbg_random, &random_);
		}
#endif
		if(!result)
			result = mbedtls_x509_crt_parse(&certificate_, certificate, certificate_size);

		if(!result)
		{
#if MBEDTLS_VERSION_MAJOR >= 4
			result = mbedtls_pk_parse_key(&key_, key, key_size, nullptr, 0);
			if(!result) result = mbedtls_pk_check_pair(&certificate_.pk, &key_);
#elif MBEDTLS_VERSION_MAJOR == 3
			result = mbedtls_pk_parse_key(&key_, key, key_size, nullptr, 0, mbedtls_ctr_drbg_random, &random_);
			if(!result)
				result = mbedtls_pk_check_pair(&certificate_.pk, &key_, mbedtls_ctr_drbg_random, &random_);
#else
			result = mbedtls_pk_parse_key(&key_, key, key_size, nullptr, 0);
			if(!result) result = mbedtls_pk_check_pair(&certificate_.pk, &key_);
#endif
		}

		if(!result)
			result = mbedtls_ssl_conf_own_cert(&config_, &certificate_, &key_);

		if(result)
		{
			clear();
			initialize();
			// x509_crt_parse can return a positive number of rejected certificates.
			return result > 0 ? MBEDTLS_ERR_SSL_BAD_INPUT_DATA : result;
		}

#if defined(MBEDTLS_SSL_PROTO_TLS1_2) && MBEDTLS_VERSION_NUMBER >= 0x03020000
		mbedtls_ssl_conf_min_tls_version(&config_, MBEDTLS_SSL_VERSION_TLS1_2);
#elif defined(MBEDTLS_SSL_PROTO_TLS1_2)
		mbedtls_ssl_conf_min_version(&config_, MBEDTLS_SSL_MAJOR_VERSION_3, MBEDTLS_SSL_MINOR_VERSION_3);
#endif
		// This endpoint authenticates the server; HTTP middleware owns client auth.
		mbedtls_ssl_conf_authmode(&config_, MBEDTLS_SSL_VERIFY_NONE);
#if defined(MBEDTLS_SSL_EARLY_DATA)
		mbedtls_ssl_conf_early_data(&config_, MBEDTLS_SSL_EARLY_DATA_DISABLED);
#endif
#if defined(MBEDTLS_SSL_RENEGOTIATION)
		mbedtls_ssl_conf_renegotiation(&config_, MBEDTLS_SSL_RENEGOTIATION_DISABLED);
#endif
		configured_ = true;
		return 0;
	}

	MbedTlsSession::MbedTlsSession()
	{
		mbedtls_ssl_init(&ssl_);
	}

	MbedTlsSession::~MbedTlsSession()
	{
		mbedtls_ssl_free(&ssl_);
	}

	int MbedTlsSession::begin(MbedTlsServerContext &server, Transport &transport, Handle handle)
	{
		if(server_ || !server.configured_ || !handle.valid) return MBEDTLS_ERR_SSL_BAD_INPUT_DATA;

		const int result = mbedtls_ssl_setup(&ssl_, &server.config_);
		if(result)
		{
			reset();
			return result;
		}

		server_ = &server;
		transport_ = &transport;
		handle_ = handle;
		mbedtls_ssl_set_bio(&ssl_, this, send, receive, nullptr);
		return 0;
	}

	int MbedTlsSession::handshake()
	{
		return mbedtls_ssl_handshake(&ssl_);
	}

	int MbedTlsSession::read(std::uint8_t *destination, std::size_t size)
	{
		return mbedtls_ssl_read(&ssl_, destination, size);
	}

	int MbedTlsSession::write(const std::uint8_t *bytes, std::size_t size)
	{
		return mbedtls_ssl_write(&ssl_, bytes, size);
	}

	int MbedTlsSession::closeNotify()
	{
		return mbedtls_ssl_close_notify(&ssl_);
	}

	bool MbedTlsSession::hasPendingInput() const
	{
		return server_ && mbedtls_ssl_check_pending(&ssl_) != 0;
	}

	void MbedTlsSession::reset()
	{
		mbedtls_ssl_free(&ssl_);
		mbedtls_ssl_init(&ssl_);
		server_ = nullptr;
		transport_ = nullptr;
		handle_ = {};
	}

	int MbedTlsSession::send(void *opaque, const unsigned char *bytes, std::size_t size)
	{
		auto &session = *static_cast<MbedTlsSession *>(opaque);
		return bioResult(session.transport_->writeSome(session.handle_, bytes, size), size, true);
	}

	int MbedTlsSession::receive(void *opaque, unsigned char *destination, std::size_t size)
	{
		auto &session = *static_cast<MbedTlsSession *>(opaque);
		return bioResult(session.transport_->readSome(session.handle_, destination, size), size, false);
	}

	int MbedTlsSession::bioResult(IoResult result, std::size_t requested, bool write)
	{
		if(result.status == IoStatus::Progress && result.size && result.size <= requested && result.size <= INT_MAX)
			return static_cast<int>(result.size);

		if(result.status == IoStatus::WouldBlock || result.status == IoStatus::Interrupted)
			return write ? MBEDTLS_ERR_SSL_WANT_WRITE : MBEDTLS_ERR_SSL_WANT_READ;

		// A TCP FIN without close_notify must not look like authenticated EOF.
		if(result.status == IoStatus::PeerClosed) return MBEDTLS_ERR_SSL_CONN_EOF;

		return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
	}

} // namespace NaWServer::tcp::detail
