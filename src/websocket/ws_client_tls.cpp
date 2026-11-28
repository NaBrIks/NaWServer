// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Oleg Kozhevnikov

#include "ws_client_tls.h"

namespace NaWServer::detail
{

	namespace
	{

		tcp::IoResult tlsIoResult(int result, int unexpected_zero, bool &wait_write)
		{
			if(result > 0) return {tcp::IoStatus::Progress, static_cast<std::size_t>(result)};
			if(WSClientTlsStream::pollDirection(result, wait_write)) return {tcp::IoStatus::WouldBlock};
			if(result == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) return {tcp::IoStatus::PeerClosed};
			return {tcp::IoStatus::Fatal, 0, result ? result : unexpected_zero};
		}

	}

	bool WSClientTlsStream::validOptions(const WSClientTlsOptions &options)
	{
		if(!options.server_name || !options.ca.data || !options.ca.size) return false;

		const std::string_view name(options.server_name);
		if(name.empty() || name.size() > 253) return false;

		for(const unsigned char ch : name)
			if(!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
			    (ch >= '0' && ch <= '9') || ch == '.' || ch == '-')) return false;

		const bool supplied = options.client_certificate.data || options.client_certificate.size ||
		    options.private_key.data || options.private_key.size;
		return !supplied || (options.client_certificate.data && options.client_certificate.size &&
		    options.private_key.data && options.private_key.size);
	}

	bool WSClientTlsStream::pollDirection(int result, bool &write)
	{
		if(result == MBEDTLS_ERR_SSL_WANT_READ)
		{
			write = false;
			return true;
		}
		if(result == MBEDTLS_ERR_SSL_WANT_WRITE)
		{
			write = true;
			return true;
		}
		return false;
	}

	int WSClientTlsStream::begin(const WSClientTlsOptions &options, tcp::Transport &transport, tcp::Handle handle)
	{
		const int result = context_.configure(options.ca.data, options.ca.size, options.client_certificate.data,
		        options.client_certificate.size, options.private_key.data, options.private_key.size,
		        options.tls12_only);
		return result ? result : session_.begin(context_, transport, handle, options.server_name);
	}

	int WSClientTlsStream::handshake()
	{
		return session_.handshake();
	}

	int WSClientTlsStream::closeNotify()
	{
		return session_.closeNotify();
	}

	tcp::IoResult WSClientTlsStream::read(std::uint8_t *destination, std::size_t size, bool &wait_write)
	{
		return tlsIoResult(session_.read(destination, size), MBEDTLS_ERR_SSL_CONN_EOF, wait_write);
	}

	tcp::IoResult WSClientTlsStream::write(const std::uint8_t *bytes, std::size_t size, bool &wait_write)
	{
		return tlsIoResult(session_.write(bytes, size), MBEDTLS_ERR_SSL_INTERNAL_ERROR, wait_write);
	}

} // namespace NaWServer::detail
