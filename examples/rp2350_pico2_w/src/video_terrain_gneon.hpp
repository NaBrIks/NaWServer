// SPDX-License-Identifier: MIT
#pragma once

#include "video.hpp"
#include "lvgl.h"

namespace rp_demo::terrain_gneon
{

	void bind(lv_obj_t *viewport, lv_obj_t *fps, lv_obj_t *cpu, video::Config config);
	void tick();
	void overlay(lv_display_t *display, const lv_area_t &area, std::uint8_t *data, video::Config config);
	std::uint32_t frames();
	unsigned fps_tenths();
	unsigned minimum_clearance();

} // namespace rp_demo::terrain_gneon
