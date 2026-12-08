// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Oleg Kozhevnikov

#include "application.hpp"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "../../common/wifi_station.hpp"
#include "nvs_flash.h"
#if __has_include("wifi_secret.hpp")
#include "wifi_secret.hpp"
#else
#define NAWSERVER_DEMO_LCD7_WIFI_SSID ""
#define NAWSERVER_DEMO_LCD7_WIFI_PASSWORD ""
#endif
namespace touch_lcd7
{
	static void network_event(void *, esp_event_base_t, int32_t, void *data)
	{
		const auto *event = static_cast<const ip_event_got_ip_t *>(data);
		ESP_LOGI("lcd7", "IP: " IPSTR, IP2STR(&event->ip_info.ip));
	}

	void start_network()
	{
		ESP_ERROR_CHECK(nvs_flash_init()); // Preserve the shared NVS partition on failure.
		ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, network_event, nullptr));
		static nawserver_demo::WifiStation station;
		(void)station.start(NAWSERVER_DEMO_LCD7_WIFI_SSID, NAWSERVER_DEMO_LCD7_WIFI_PASSWORD);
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
