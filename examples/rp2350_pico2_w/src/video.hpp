// SPDX-License-Identifier: MIT
#pragma once
#include <cstddef>
#include <cstdint>
#include <limits>

namespace rp_demo::video
{
	enum Format : unsigned { mono, gray2, rgb121, rgb332, gray8, rgb565, xrgb8888, format_count };
	enum Mode : unsigned { partial, direct, full, direct_single, mode_count };
	enum Scene : unsigned { flight, system, colors, animation, color_range, cube_scene, mountains, neon_clock, mountains_gneon, scene_count };

	struct Config
	{
		unsigned width, height, format, mode, scene, refresh_hz;
		bool cube_wire = false, allow_crop = false;
	};

	struct Timing
	{
		unsigned width, height, h_front, h_sync, h_back, v_front, v_sync, v_back;
		bool h_positive;
		constexpr unsigned h_total() const { return width + h_front + h_sync + h_back; }
		constexpr unsigned v_blank() const { return v_front + v_sync + v_back; }
		constexpr unsigned v_total() const { return height + v_blank(); }
	};

	inline constexpr unsigned pixel_hz = SYS_CLK_KHZ * 1000u / 5, min_refresh_hz = 20, default_refresh_hz = 60;
	inline constexpr Timing timings[]{
		{640, 480, 16, 96, 48, 10, 2, 33, false},
		{720, 576, 12, 64, 68, 5, 5, 39, false},
		{1280, 720, 8, 32, 40, 1, 8, 6, true}
	};
	inline constexpr unsigned min_width = 128, min_height = 64, width_step = 32;
	inline constexpr unsigned scene_width_limit = 63 * width_step, scene_height_limit = 1023;

	inline constexpr unsigned max_refresh(const Timing &t)
	{
		const auto pixels = t.h_total() * t.v_total();
		return (pixel_hz + (t.width == timings[0].width ? pixels / 2 : 0)) / pixels;
	}

	inline const Timing *timing_for(unsigned refresh_hz)
	{
		if(refresh_hz < min_refresh_hz || refresh_hz > max_refresh(timings[0])) return nullptr;
		for(unsigned i = sizeof(timings) / sizeof(timings[0]); i > 0; --i)
			if(refresh_hz <= max_refresh(timings[i - 1])) return &timings[i - 1];
		return nullptr;
	}

	inline unsigned horizontal_total(const Timing &t, unsigned refresh_hz)
	{
		const auto rate = t.v_total() * refresh_hz;
		const auto rounded = (pixel_hz + rate / 2) / rate;
		return rounded < t.h_total() ? t.h_total() : rounded;
	}
	inline constexpr unsigned arena_bytes = 116 * 1024, draw_rows = 8;
	inline constexpr unsigned bits[]{1, 2, 4, 8, 8, 16, 32};

	inline bool native(unsigned f) { return f == mono || f == gray8 || f == rgb565 || f == xrgb8888; }

	inline constexpr unsigned monochrome_palette = 8;
	inline unsigned partial_bytes(Config c)
	{
		return c.width * draw_rows * (native(c.format) ? bits[c.format] : 16) / 8 +
			(c.format == mono ? monochrome_palette : 0);
	}

	inline unsigned required(Config c)
	{
		const auto *t = timing_for(c.refresh_hz);
		if(!t || c.format >= format_count || c.mode >= mode_count || c.scene >= scene_count ||
			c.width < min_width || c.width > scene_width_limit || c.width % width_step ||
			c.height < min_height || c.height > scene_height_limit ||
			(!c.allow_crop && (c.width > t->width || c.height > t->height)) ||
			(c.mode != partial && !native(c.format))) return std::numeric_limits<unsigned>::max();

		const unsigned frame = c.width * c.height * bits[c.format] / 8;
		if(c.mode == partial) return frame + partial_bytes(c);
		const unsigned buffer_bytes = frame + (c.format == mono ? monochrome_palette : 0);
		return c.mode == direct_single ? buffer_bytes : 2 * buffer_bytes;
	}

	bool request(Config config);
	Config active();
	bool pending();
	bool ready();
	const char *error();
	std::uint32_t frames();
	unsigned dma_bytes();
	std::uint32_t swaps();
	std::uint32_t max_handoff_us();
	std::uint32_t missed_handoffs();
	std::uint32_t transition_blank_frames();
	struct HeapMemory { unsigned capacity, used, free, uncommitted; };
	HeapMemory heap_memory();
	void poll();
}
