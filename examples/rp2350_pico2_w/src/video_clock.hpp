// SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>

namespace rp_demo::video_clock
{
	inline constexpr int utc_offset_minutes = 5 * 60;
	inline constexpr unsigned day_seconds = 24 * 60 * 60;

	void configure();
	void start();
	std::uint32_t utc_seconds();

	inline unsigned local_seconds(std::uint32_t utc)
	{
		return (utc % day_seconds + utc_offset_minutes * 60) % day_seconds;
	}
}
