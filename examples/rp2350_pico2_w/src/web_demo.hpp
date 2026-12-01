#pragma once
#include <cstdint>
#include "../../common/demo_key_config.hpp"
#include <NaWServer/backends/tcp_transmission.h>
namespace rp_demo
{
	inline constexpr std::uint16_t http_port = 80;
	inline constexpr std::uint16_t websocket_client_limit = NAWSERVER_DEMO_SHARED_CLIENTS;
	// One live WebSocket plus transient browser asset and API requests.
	inline constexpr std::uint16_t http_connection_limit = 10;
	bool startWebServer();
	void pollWebDemo();
	NaWServer::tcp::TransmissionStats transmissionSnapshot();
}
