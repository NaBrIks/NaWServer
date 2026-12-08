// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Oleg Kozhevnikov

#include "application.hpp"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "../../common/wifi_station.hpp"
#include "nvs_flash.h"
#include <atomic>
#if __has_include("wifi_secret.hpp")
#include "wifi_secret.hpp"
#else
#define NAWSERVER_DEMO_LCD7_WIFI_SSID ""
#define NAWSERVER_DEMO_LCD7_WIFI_PASSWORD ""
#endif
namespace touch_lcd7
{
	namespace
	{
		constexpr uint64_t wifi_deadline_microseconds = 20'000'000;
		esp_timer_handle_t wifi_deadline_timer = nullptr;
		std::atomic<bool> wifi_started{false};
		std::atomic<bool> wifi_has_ip{false};

		void restart_without_ip(void *)
		{
			if(wifi_has_ip.load()) return;

			ESP_LOGW("lcd7", "No IP for 20 seconds; restarting");
			esp_restart();
		}

		void arm_wifi_deadline()
		{
			if(!wifi_started.load() || wifi_has_ip.load()) return;

			// Repeated disconnects leave the active deadline in place.
			const auto result = esp_timer_start_once(wifi_deadline_timer, wifi_deadline_microseconds);
			if(result != ESP_OK && result != ESP_ERR_INVALID_STATE)
				ESP_LOGW("lcd7", "Could not start Wi-Fi deadline: %s", esp_err_to_name(result));
		}

		void network_event(void *, esp_event_base_t base, int32_t id, void *data)
		{
			if(base == IP_EVENT && id == IP_EVENT_STA_GOT_IP)
			{
				wifi_has_ip.store(true);
				(void)esp_timer_stop(wifi_deadline_timer);
				const auto *event = static_cast<const ip_event_got_ip_t *>(data);
				ESP_LOGI("lcd7", "IP: " IPSTR, IP2STR(&event->ip_info.ip));
			}
			else
			{
				wifi_has_ip.store(false);
				arm_wifi_deadline();
			}
		}

	} // namespace

	void start_network()
	{
		ESP_ERROR_CHECK(nvs_flash_init()); // Preserve the shared NVS partition on failure.
		esp_timer_create_args_t timer_arguments{};
		timer_arguments.callback = restart_without_ip;
		timer_arguments.name = "lcd7_wifi_deadline";
		ESP_ERROR_CHECK(esp_timer_create(&timer_arguments, &wifi_deadline_timer));
		ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, network_event, nullptr));
		ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, network_event, nullptr));

		static nawserver_demo::WifiStation station;
		if(station.start(NAWSERVER_DEMO_LCD7_WIFI_SSID, NAWSERVER_DEMO_LCD7_WIFI_PASSWORD))
		{
			wifi_started.store(true);
			arm_wifi_deadline();
		}
	}

} // namespace touch_lcd7
extern "C" void app_main()
{
	ESP_ERROR_CHECK(esp_netif_init());
	ESP_ERROR_CHECK(esp_event_loop_create_default());
	if(!touch_lcd7::start_application())
	{
		ESP_LOGE("lcd7", "Application task allocation failed");
		return;
	}

	touch_lcd7::start_web();
	touch_lcd7::start_network();
}
