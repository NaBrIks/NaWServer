// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Oleg Kozhevnikov

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace NaWServer::http::wire
{
	class RequestParser;
}

namespace NaWServer::websocket::wire
{

	bool validWebSocketKey(std::string_view key);
	// Encodes the caller's 16 random bytes. Capacity includes 24 characters and NUL.
	bool makeWebSocketKey(const std::array<std::uint8_t, 16> &nonce, char *destination, std::size_t capacity);
	bool hasHeaderToken(std::string_view values, std::string_view token);
	// Protocol handshake only, not a password/signature primitive. Capacity must
	// include 28 Base64 characters and NUL. Failure leaves destination untouched.
	bool makeWebSocketAccept(std::string_view key, char *destination, std::size_t capacity);
	// Call only after RequestParser Complete. Zero means a valid upgrade.
	// Every unsupported/malformed handshake returns
	// 400, preserving the existing Windows subset. No reservation or I/O occurs.
	int validateHandshake(const http::wire::RequestParser &request);

} // namespace NaWServer::websocket::wire
