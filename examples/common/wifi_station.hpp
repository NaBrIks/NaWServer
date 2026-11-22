// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Oleg Kozhevnikov

#pragma once

#include <NaWFstore/EspIdfWifiDriver.hpp>
#include <NaWFstore/NvsProfileStore.hpp>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <string>

namespace nawserver_demo
{
	static_assert(NAWFSTORE_MAX_PROFILES == 5);
	static_assert(NAWFSTORE_WITH_NVS && NAWFSTORE_WITH_BOOTSTRAP);

	// The caller initializes NVS and the default ESP event loop. Once started,
	// only this task calls the manager. The driver owns the ESP event handlers.
	class WifiStation
	{
		NaWFstore::NvsProfileStore store_;
		NaWFstore::EspIdfWifiDriver driver_;
		NaWFstore::EspClock clock_;
		NaWFstore::Manager manager_{store_, driver_, clock_, NaWFstore::StartupPolicy::application};

		static void run(void *context)
		{
			auto &station = *static_cast<WifiStation *>(context);
			for(;;)
			{
				station.manager_.poll();
				vTaskDelay(pdMS_TO_TICKS(100));
			}
		}

	public:
		bool start(const char *ssid, const char *password)
		{
			NaWFstore::Config bootstrap;
			bootstrap.startup_window_seconds = 0;
			if(*ssid)
				bootstrap.profiles.push_back({1, ssid, password, 0, true});

			std::string error;
			if(!driver_.initialize(error))
			{
				ESP_LOGE("demo_wifi", "Station initialization failed");
				return false;
			}

			if(!manager_.initialize(bootstrap, error))
			{
				ESP_LOGE("demo_wifi", "Profile manager initialization failed");
				return false;
			}

			if(manager_.config().profiles.empty())
			{
				(void)manager_.disable(error);
				ESP_LOGI("demo_wifi", "No Wi-Fi profiles. Use the shared profile store or first-use configuration");
				return false;
			}

			if(xTaskCreate(run, "demo_wifi", 4096, this, 4, nullptr) != pdPASS)
			{
				(void)manager_.disable(error);
				ESP_LOGE("demo_wifi", "Could not start profile manager task");
				return false;
			}

			return true;
		}

	};
}
