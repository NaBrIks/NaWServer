// SPDX-License-Identifier: MIT
#include "video_clock.hpp"

#include "lwip/apps/sntp.h"
#include "pico/cyw43_arch.h"
#include "pico/time.h"
#include <atomic>

namespace
{
	std::atomic<std::uint32_t> epoch_offset{0};
	static_assert(decltype(epoch_offset)::is_always_lock_free);

	std::uint32_t uptime_seconds() { return time_us_64() / 1000000; }
}

extern "C" void rp_demo_ntp_set_time(std::uint32_t seconds)
{
	epoch_offset.store(seconds - uptime_seconds(), std::memory_order_relaxed);
}

namespace rp_demo::video_clock
{
	void configure()
	{
		cyw43_arch_lwip_begin();
		sntp_setoperatingmode(SNTP_OPMODE_POLL);
		sntp_setservername(0, "time.google.com");
		sntp_setservername(1, "pool.ntp.org");
		sntp_servermode_dhcp(1);
		cyw43_arch_lwip_end();
	}

	void start()
	{
		cyw43_arch_lwip_begin();
		sntp_init();
		cyw43_arch_lwip_end();
	}

	std::uint32_t utc_seconds()
	{
		const auto offset = epoch_offset.load(std::memory_order_relaxed);
		return offset ? offset + uptime_seconds() : 0;
	}
}
