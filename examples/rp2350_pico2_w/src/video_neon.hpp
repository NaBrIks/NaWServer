// SPDX-License-Identifier: MIT
#pragma once

#include "video.hpp"
#include "lvgl.h"

namespace rp_demo::neon
{
	struct Style { std::uint32_t color; unsigned flame; };

	Style style();
	void set_style(Style value);
	void bind(lv_obj_t *viewport, lv_obj_t *status, video::Config config);
	void tick();
	void after_poll(unsigned work_us);
	void overlay(lv_display_t *display, const lv_area_t &area, std::uint8_t *data, video::Config config);
	std::uint32_t updates();
}
