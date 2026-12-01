// SPDX-License-Identifier: MIT
#pragma once
#include "video.hpp"
namespace rp_demo::scenes
{
	bool load(video::Config config);
	void show_mode(video::Config config);
	void unload();
	void tick(double cpu, unsigned rtos_free);
}
