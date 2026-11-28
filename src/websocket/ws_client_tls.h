// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Oleg Kozhevnikov

#pragma once

#include <NaWServer/ws_client.h>
#include "../backends/tls/mbedtls_session.h"

namespace NaWServer::detail
{

	// Owned by one WSClient. TCP socket ownership and all wait deadlines
	// remain with the WebSocket client.
	class WSClientTlsStream
	{
		tcp::detail::MbedTlsClientContext context_;
		tcp::detail::MbedTlsSession session_;

	public:
		static bool validOptions(const WSClientTlsOptions &options);
		static bool pollDirection(int result, bool &write);

		int begin(const WSClientTlsOptions &options, tcp::Transport &transport, tcp::Handle handle);
		int handshake();
		int closeNotify();
		tcp::IoResult read(std::uint8_t *destination, std::size_t size, bool &wait_write);
		tcp::IoResult write(const std::uint8_t *bytes, std::size_t size, bool &wait_write);
	};

} // namespace NaWServer::detail
