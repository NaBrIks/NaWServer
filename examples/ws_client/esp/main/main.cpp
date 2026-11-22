// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Oleg Kozhevnikov

#include <NaWServer/backends/esp_idf_tcp.h>
#include <NaWServer/ws_client.h>
#include <esp_log.h>
#include <sdkconfig.h>
#include <array>
#include <cstdint>

#if !CONFIG_NAWSERVER_WS_CLIENT || !CONFIG_IDF_TARGET_ESP32S3
#error "This link check requires the ESP32-S3 WSClient configuration"
#endif
#if defined(CONFIG_NAWSERVER_SERVER) || defined(CONFIG_NAWSERVER_WEBSOCKET) || defined(CONFIG_NAWSERVER_SSE) || \
	defined(CONFIG_NAWSERVER_AUTH) || defined(CONFIG_NAWSERVER_API_KEYS) || \
	defined(CONFIG_NAWSERVER_CLIENT_QUOTAS) || defined(CONFIG_NAWSERVER_TCP_MANAGED) || \
	defined(CONFIG_NAWSERVER_MCP)
#error "Optional server modules must remain disabled in the WSClient link check"
#endif

extern "C" void app_main()
{
	// Static storage demonstrates the application-owned MCU buffer contract.
	// Neither the transport nor the client starts network work in a constructor.
	static std::array<std::uint8_t, 2048> message{};
	static std::array<char, 1024> handshake{};
	static std::array<std::uint8_t, 256> transmit{};
	static NaWServer::tcp::IdfTransport transport;
	NaWServer::WSClientOptions options;
	options.message_limit = message.size();
	static NaWServer::WSClient client(transport,
	    {message.data(), message.size(), handshake.data(), handshake.size(), transmit.data(), transmit.size()},
	    options);
	client.abort();
	ESP_LOGI("ws_client_check", "WSClient and IdfTransport linked; build-only fixture");
}
