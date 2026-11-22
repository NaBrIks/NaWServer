// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Oleg Kozhevnikov

#include <NaWServer/backends/esp_idf_tcp.h>
#include <NaWServer/json.h>
#include <NaWServer/ws_client.h>
#include "../../../common/wifi_station.hpp"
#include <esp_event.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_netif.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <nvs_flash.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <array>
#include <atomic>
#include <charconv>
#include <cstdio>
#include <string_view>

#if __has_include("wifi_secret.hpp")
#include "wifi_secret.hpp"
#endif
#if __has_include("obs_secret.hpp")
#include "obs_secret.hpp"
#endif
#ifndef NAWSERVER_DEMO_WIFI_SSID
#define NAWSERVER_DEMO_WIFI_SSID ""
#endif
#ifndef NAWSERVER_DEMO_WIFI_PASSWORD
#define NAWSERVER_DEMO_WIFI_PASSWORD ""
#endif
#ifndef NAWSERVER_DEMO_OBS_ADDRESS
#define NAWSERVER_DEMO_OBS_ADDRESS ""
#endif
#ifndef NAWSERVER_DEMO_OBS_PORT
#define NAWSERVER_DEMO_OBS_PORT 4455
#endif

namespace
{
	using namespace NaWServer;
	constexpr const char *tag = "ws_client_obs";
	constexpr std::uint32_t reply_timeout_ms = 5000;
	std::atomic<bool> ip_ready{false};

	std::uint64_t milliseconds()
	{
		return static_cast<std::uint64_t>(esp_timer_get_time() / 1000);
	}

	bool fail(const char *stage)
	{
		ESP_LOGE(tag, "WSCLIENT_OBS_FAIL stage=%s", stage);
		return false;
	}

	void memory(const char *stage)
	{
		ESP_LOGI(tag, "HEAP stage=%s internal_free=%u internal_min=%u", stage,
		    static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
		    static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)));
	}

	void network_event(void *, esp_event_base_t base, std::int32_t id, void *)
	{
		if(base == IP_EVENT && id == IP_EVENT_STA_GOT_IP)
			ip_ready.store(true);
		else if((base == IP_EVENT && id == IP_EVENT_STA_LOST_IP) ||
		    (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED))
			ip_ready.store(false);
	}

	class ObsSession
	{
		WSClient &client_;
		alignas(std::max_align_t) inline static std::array<std::uint8_t, 8192> json_storage_{};
		json::Document document_{json_storage_.data(), json_storage_.size(),
			                     json::Limits{32768, 4096, 256, 8, 1024}};
		inline static std::array<char, 1024> outgoing_{};
		std::uint64_t request_id_ = 0;

		json::Value data() const
		{
			return document_.member(document_.root(), "d");
		}

		bool receive(std::uint64_t expected_opcode)
		{
			const auto deadline = milliseconds() + reply_timeout_ms;
			while(milliseconds() < deadline)
			{
				const auto time = milliseconds();
				if(time >= deadline) break;

				const auto event = client_.receive(static_cast<std::uint32_t>(deadline - time));
				if(event.type == WSClientEventType::Idle || event.type == WSClientEventType::Pong)
					continue;

				if(event.type != WSClientEventType::Text)
					return fail("receive_text");

				const std::string_view text(reinterpret_cast<const char *>(event.payload.data()), event.payload.size());
				if(document_.parse(text) != json::Error::None)
					return fail("json_parse");

				std::uint64_t opcode = 0;
				if(!document_.unsignedInteger(document_.member(document_.root(), "op"), opcode))
					return fail("opcode");

				if(opcode == 5) continue;

				return opcode == expected_opcode || fail("unexpected_opcode");
			}
			return fail("reply_timeout");
		}

		bool send(json::Writer &writer)
		{
			if(!writer.finish(json_storage_.data(), json_storage_.size(), json::Limits{1024, 512, 32, 8, 64}))
				return fail("request_json");

			const auto sent = client_.sendText(writer.view());
			if(!sent)
			{
				ESP_LOGE(tag, "SEND error=%u native=%d", static_cast<unsigned>(sent.error), sent.native_error);
				return fail("send");
			}

			return true;
		}

		bool request(std::string_view type, const char *request_data = nullptr)
		{
			++request_id_;
			std::array<char, 32> identifier{};
			const auto converted = std::to_chars(identifier.data(), identifier.data() + identifier.size(), request_id_);
			if(converted.ec != std::errc{})
				return fail("request_identifier");

			const std::string_view id(identifier.data(), static_cast<std::size_t>(converted.ptr - identifier.data()));
			json::Writer writer(outgoing_.data(), outgoing_.size());
			writer.append("{\"op\":6,\"d\":{\"requestType\":");
			writer.string(type);
			writer.append(",\"requestId\":");
			writer.string(id);
			if(request_data)
			{
				writer.append(",\"requestData\":");
				writer.append(request_data);
			}

			writer.append("}}");
			if(!send(writer) || !receive(7))
				return false;

			const auto response = data();
			if(!document_.equals(document_.member(response, "requestId"), id) ||
			    !document_.equals(document_.member(response, "requestType"), type))
				return fail("request_correlation");

			const auto status = document_.member(response, "requestStatus");
			bool success = false;
			std::uint64_t code = 0;
			if(!document_.boolean(document_.member(status, "result"), success) ||
			    !document_.unsignedInteger(document_.member(status, "code"), code) || !success || code != 100)
			{
				ESP_LOGE(tag, "OBS request rejected, code=%u", static_cast<unsigned>(code));
				return fail("request_status");
			}

			ESP_LOGI(tag, "OBS_REQUEST_PASS id=%u type=%.*s code=100",
			    static_cast<unsigned>(request_id_), static_cast<int>(type.size()), type.data());
			return true;
		}

		bool number(json::Value value, double &result)
		{
			if(document_.real(value, result))
				return true;

			std::int64_t integer = 0;
			if(!document_.signedInteger(value, integer))
				return false;

			result = static_cast<double>(integer);
			return true;
		}

		bool readStudioMode(bool &enabled)
		{
			if(!request("GetStudioModeEnabled"))
				return false;

			if(!document_.boolean(document_.member(document_.member(data(), "responseData"), "studioModeEnabled"),
			    enabled))
				return fail("studio_mode_data");

			return true;
		}

	public:
		explicit ObsSession(WSClient &client)
		  : client_(client)
		{
		}

		bool identify()
		{
			if(!receive(0))
				return false;

			std::uint64_t version = 0;
			if(!document_.unsignedInteger(document_.member(data(), "rpcVersion"), version) || version < 1)
				return fail("rpc_version");

			// The hardware fixture expects the already configured trusted-LAN OBS
			// server. Authentication-required mode fails before sending commands.
			if(document_.member(data(), "authentication"))
				return fail("authentication_required");

			json::Writer writer(outgoing_.data(), outgoing_.size());
			writer.append("{\"op\":1,\"d\":{\"rpcVersion\":1,\"eventSubscriptions\":0}}");
			if(!send(writer) || !receive(2))
				return false;

			if(!document_.unsignedInteger(document_.member(data(), "negotiatedRpcVersion"), version) || version != 1)
				return fail("negotiated_rpc_version");

			ESP_LOGI(tag, "WSCLIENT_OBS_IDENTIFY_PASS rpc=1");
			return true;
		}

		bool inspect()
		{
			if(!request("GetVersion"))
				return false;

			const auto version = document_.member(data(), "responseData");
			std::array<char, 64> obs_version{}, websocket_version{};
			std::size_t obs_size = 0, websocket_size = 0;
			if(!document_.decode(document_.member(version, "obsVersion"), obs_version.data(), obs_version.size(),
			    obs_size) ||
			    !document_.decode(document_.member(version, "obsWebSocketVersion"), websocket_version.data(),
			    websocket_version.size(), websocket_size))
				return fail("version_data");

			ESP_LOGI(tag, "OBS_VERSION obs=%.*s websocket=%.*s",
			    static_cast<int>(obs_size), obs_version.data(), static_cast<int>(websocket_size),
			    websocket_version.data());
			if(!request("GetStats"))
				return false;

			const auto stats = document_.member(data(), "responseData");
			double fps = 0, cpu = 0;
			if(!number(document_.member(stats, "activeFps"), fps) ||
			    !number(document_.member(stats, "cpuUsage"), cpu))
				return fail("stats_data");

			ESP_LOGI(tag, "OBS_STATS fps=%.2f cpu=%.2f", fps, cpu);
			return true;
		}

		bool verifyControl()
		{
			bool before = false, after = false;
			if(!readStudioMode(before))
				return false;

			const auto *settings = before ? "{\"studioModeEnabled\":true}" : "{\"studioModeEnabled\":false}";
			if(!request("SetStudioModeEnabled", settings) || !readStudioMode(after))
				return false;

			if(before != after)
				return fail("studio_mode_readback");

			ESP_LOGI(tag, "WSCLIENT_OBS_CONTROL_PASS before=%u after=%u", before ? 1U : 0U, after ? 1U : 0U);
			return true;
		}

	};

	bool runObs(tcp::IdfTransport &transport)
	{
		static std::array<std::uint8_t, 32768> message{};
		static std::array<char, 2048> handshake{};
		static std::array<std::uint8_t, 1024> transmit{};
		WSClientOptions options;
		options.message_limit = message.size();
		WSClient client(transport,
		    {message.data(), message.size(), handshake.data(), handshake.size(), transmit.data(), transmit.size()},
		    options);
		memory("before_connect");
		const auto opened = client.connect({NAWSERVER_DEMO_OBS_ADDRESS, NAWSERVER_DEMO_OBS_PORT,
		                                    nullptr, "/", "obswebsocket.json"});
		if(!opened)
		{
			ESP_LOGE(tag, "CONNECT error=%u native=%d http=%d",
			    static_cast<unsigned>(opened.error), opened.native_error, opened.http_status);
			return fail("connect");
		}

		ESP_LOGI(tag, "WSCLIENT_OBS_CONNECT_PASS");
		memory("connected");
		// The fixture's static protocol buffers avoid a large temporary task stack.
		ObsSession session(client);
		const bool success = session.identify() && session.inspect() && session.verifyControl();
		const auto closed = client.close();
		if(!closed)
		{
			ESP_LOGE(tag, "CLOSE error=%u native=%d", static_cast<unsigned>(closed.error), closed.native_error);
			(void)client.abort();
			return fail("close");
		}

		ESP_LOGI(tag, "WSCLIENT_OBS_CLOSE_PASS");
		memory("closed");
		return success;
	}

}

extern "C" void app_main()
{
	if(!*NAWSERVER_DEMO_OBS_ADDRESS)
	{
		(void)fail("missing_obs_address");
		return;
	}

	ESP_ERROR_CHECK(nvs_flash_init()); // Preserve existing NVS on every failure path.
	ESP_ERROR_CHECK(esp_netif_init());
	ESP_ERROR_CHECK(esp_event_loop_create_default());
	ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, network_event, nullptr));
	ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, network_event, nullptr));
	static nawserver_demo::WifiStation station;
	if(!station.start(NAWSERVER_DEMO_WIFI_SSID, NAWSERVER_DEMO_WIFI_PASSWORD))
	{
		(void)fail("wifi_profiles");
		return;
	}

	const auto deadline = milliseconds() + 60000;
	while(!ip_ready.load() && milliseconds() < deadline)
		vTaskDelay(pdMS_TO_TICKS(100));

	if(!ip_ready.load())
	{
		(void)fail("wifi_ip_timeout");
		return;
	}

	ESP_LOGI(tag, "WSCLIENT_OBS_NETWORK_READY");
	tcp::IdfTransport transport;
	if(transport.start().status != tcp::Status::Ok)
	{
		(void)fail("transport_start");
		return;
	}

	const bool success = runObs(transport);
	if(transport.stop().status != tcp::Status::Ok)
	{
		(void)fail("transport_stop");
		return;
	}

	ESP_LOGI(tag, "%s", success ? "WSCLIENT_OBS_PASS" : "WSCLIENT_OBS_DONE_FAILED");
}
