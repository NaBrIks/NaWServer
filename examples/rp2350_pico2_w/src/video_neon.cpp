// SPDX-License-Identifier: MIT
#include "video_neon.hpp"
#include "video_clock.hpp"
#include "video_neon_fire.hpp"

#include "pico/time.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <limits>

namespace rp_demo::neon
{
	namespace
	{
		constexpr std::uint32_t rgb_mask = 0x00ffffff;
		constexpr unsigned clock_sample_ms = 110, flame_step_ms = 33;
		std::atomic<std::uint32_t> settings{0xff701c};
		std::atomic<std::uint32_t> completed{0};
		lv_obj_t *view, *source_label;
		lv_area_t bounds, clock_area;
		Style appearance{};
		unsigned shown_seconds, last_sample, phase_at, phase, next_flame_at, flame_work_us;
		int tube_x, tube_y, tube_w, tube_h, tube_gap, pair_gap, plume_pad, pixel_block, texture_step_x, texture_step_y, fade_height;
		bool compact, synchronized, dirty, touched, flame_pending;

		fire::Field heat[6]{};
		constexpr auto dither_patterns = [] {
			constexpr unsigned bayer[4][4]{{0,8,2,10},{12,4,14,6},{3,11,1,9},{15,7,13,5}};
			std::array<std::array<unsigned, 17>, 4> patterns{};
			for(unsigned y = 0; y < 4; ++y)
				for(unsigned level = 0; level < 17; ++level)
					for(unsigned x = 0; x < 4; ++x)
						if(level > bayer[y][x]) patterns[y][level] |= 0x88u >> x;
			return patterns;
		}();

		unsigned blend(unsigned a, unsigned b, unsigned weight)
		{
			const auto rb = ((a & 0xff00ffu) * (256 - weight) + (b & 0xff00ffu) * weight) >> 8;
			const auto green = ((a & 0x00ff00u) * (256 - weight) + (b & 0x00ff00u) * weight) >> 8;
			return (rb & 0xff00ffu) | (green & 0x00ff00u);
		}

		struct Ink { unsigned rgb : 24, gray : 8; };
		struct LampRow
		{
			int y;
			// Lamp body at up to art::width samples plus up to 1/8 width on each side.
			Ink ink[art::width + art::width / 4];
		};
		LampRow lamp_rows[6];
		unsigned cathode_core;

		struct Target
		{
			std::uint8_t *data;
			lv_area_t clip;
			unsigned stride, format;
			int x0, y0;

			// paint() cleared the clipped viewport. Lamp runs are disjoint, so only set lit bits.
			void mono_run(std::uint8_t *row, unsigned first, unsigned last, unsigned pattern) const
			{
				const unsigned head = first >> 3, tail = last >> 3;
				const unsigned head_mask = 255u >> (first & 7);
				const unsigned tail_mask = 255u << (7 - (last & 7));
				if(head == tail) row[head] |= pattern & head_mask & tail_mask;
				else
				{
					row[head] |= pattern & head_mask;
					for(unsigned i = head + 1; i < tail; ++i) row[i] = pattern;
					row[tail] |= pattern & tail_mask;
				}
			}

			void span(int left, int right, int y, Ink ink) const
			{
				left = std::max<int>(left, clip.x1);
				right = std::min<int>(right, clip.x2);
				if(left > right || y < clip.y1 || y > clip.y2) return;
				auto *row = data + (y - y0) * stride;
				const unsigned first = left - x0, last = right - x0, count = last - first + 1;
				if(format == video::mono)
				{
					const unsigned level = (ink.gray + 1) >> 4;
					const unsigned shift = x0 & 3;
					const unsigned mask = dither_patterns[y & 3][level];
					const unsigned pattern = (mask << shift | mask >> (8 - shift)) & 255;
					const auto head = first / 8, tail = last / 8;
					const unsigned head_mask = 0xffu >> (first & 7);
					const unsigned tail_mask = (0xff00u >> (1 + (last & 7))) & 255;
					const auto put = [=](unsigned byte, unsigned mask) {
						row[byte] = (row[byte] & ~mask) | (pattern & mask);
					};
					if(head == tail) put(head, head_mask & tail_mask);
					else
					{
						put(head, head_mask);
						std::memset(row + head + 1, pattern, tail - head - 1);
						put(tail, tail_mask);
					}
				}
				else if(format == video::gray8) std::memset(row + first, ink.gray, count);
				else if(format == video::xrgb8888)
					std::fill_n(reinterpret_cast<std::uint32_t *>(row) + first, count, 0xff000000u | ink.rgb);
				else
				{
					const auto rgb = format == video::gray2 ? ink.gray * 0x010101u : ink.rgb;
					const auto color = std::uint16_t(((rgb >> 8) & 0xf800) | ((rgb >> 5) & 0x7e0) | ((rgb >> 3) & 31));
					std::fill_n(reinterpret_cast<std::uint16_t *>(row) + first, count, color);
				}
			}
		};

		unsigned add_light(unsigned surface, unsigned light, unsigned intensity)
		{
			const auto channel = [=](unsigned shift) {
				return std::min(255u, (surface >> shift & 255) +
					(((light >> shift & 255) * intensity) >> 8)) << shift;
			};
			return channel(16) | channel(8) | channel(0);
		}

		unsigned luma(unsigned rgb)
		{
			return ((rgb >> 16) * 77 + (rgb >> 8 & 255) * 150 + (rgb & 255) * 29) >> 8;
		}

		struct Sample
		{
			unsigned low, high, weight;

			Sample(int position, unsigned extent)
			{
				position = std::clamp(position, 0, int(extent - 1) << 8);
				low = unsigned(position) >> 8;
				high = std::min(low + 1, extent - 1);
				weight = unsigned(position) & 255;
			}
		};

		unsigned interpolate(unsigned a, unsigned b, unsigned weight)
		{
			return (a * (256 - weight) + b * weight) >> 8;
		}

		template <typename Read>
		unsigned sample(Sample x, Sample y, Read read)
		{
			return interpolate(interpolate(read(x.low, y.low), read(x.high, y.low), x.weight),
				interpolate(read(x.low, y.high), read(x.high, y.high), x.weight), y.weight);
		}

		unsigned sample_glass(Sample x, Sample y)
		{
			return blend(blend(art::glass(x.low, y.low), art::glass(x.high, y.low), x.weight),
				blend(art::glass(x.low, y.high), art::glass(x.high, y.high), x.weight), y.weight);
		}

		std::array<unsigned, 6> digits()
		{
			const auto hours = shown_seconds / 3600, minutes = shown_seconds / 60 % 60, seconds = shown_seconds % 60;
			return {hours / 10, hours % 10, minutes / 10, minutes % 10, seconds / 10, seconds % 10};
		}

		constexpr unsigned background = 0x080b10;

		Ink shade(int x, int y, int left, unsigned digit, unsigned tube, bool monochrome)
		{
			const int u = (x - left) * texture_step_x + texture_step_x / 2 - 128;
			const int v = (y - tube_y) * texture_step_y + texture_step_y / 2 - 128;
			unsigned body = background, wire = 0, mesh = 0;
			if(y >= tube_y && x >= left && x < left + tube_w)
			{
				const Sample glass_x(u, art::width), glass_y(v, art::height);
				const unsigned pixel = sample_glass(glass_x, glass_y);
				if(pixel) body = pixel;
				wire = sample(glass_x, glass_y, [=](unsigned cx, unsigned cy) {
					return art::cathode(digit, cx, cy);
				});
				if(wire >= 20)
					mesh = art::mesh(glass_x.weight < 128 ? glass_x.low : glass_x.high,
						glass_y.weight < 128 ? glass_y.low : glass_y.high);
			}
			unsigned rgb = body;
			if(appearance.flame)
			{
				const Sample heat_x(u / 2 + (fire::side_pad << 8) - 64, fire::width);
				const Sample heat_y(v / 2 + (fire::top_pad << 8) - 64, fire::height);
				const unsigned heat_value = sample(heat_x, heat_y, [=](unsigned cx, unsigned cy) {
					return heat[tube][cy][cx];
				});
				const unsigned fade = std::min<int>(256, (y - int(clock_area.y1)) * 256 / fade_height);
				const unsigned visible_heat = heat_value * fade >> 8;
				if(visible_heat) rgb = add_light(rgb, fire::palette[visible_heat], std::min(208u, visible_heat * 3 / 2));
			}
			if(wire)
			{
				const unsigned brightness = wire * wire >> 8;
				rgb = blend(rgb, appearance.color, wire * 3 / 4);
				rgb = blend(rgb, cathode_core, brightness);
				rgb = blend(rgb, body, mesh * wire >> 10);
			}
			return {rgb, monochrome ? std::max(luma(rgb), wire > 160 ? 255u : wire) : 0};
		}

		void lamp(const Target &target, int left, unsigned digit, unsigned tube)
		{
			const int pad = appearance.flame ? plume_pad : 0;
			const int origin_x = left - pad;
			const int origin_y = appearance.flame ? int(clock_area.y1) : tube_y;
			const int right = left + tube_w - 1 + pad, bottom = tube_y + tube_h - 1;
			const int x1 = std::max<int>(target.clip.x1, origin_x);
			const int x2 = std::min<int>(target.clip.x2, right);
			const int y1 = std::max<int>(target.clip.y1, origin_y);
			const int y2 = std::min<int>(target.clip.y2, bottom);
			if(x1 > x2 || y1 > y2) return;

			auto &cache = lamp_rows[tube];
			const int first = (x1 - origin_x) / pixel_block;
			const int last = (x2 - origin_x) / pixel_block;
			const int count = (right - origin_x) / pixel_block + 1;
			const int center = (pixel_block - 1) / 2;
			const bool monochrome = target.format == video::mono || target.format == video::gray8 ||
				target.format == video::gray2;
			for(int y = y1; y <= y2; ++y)
			{
				const int sample_y = (y - origin_y) / pixel_block * pixel_block + origin_y;
				// The grid belongs to the lamp, so a new flush band can reuse its last shaded row.
				if(cache.y != sample_y)
				{
					const int cy = std::min(sample_y + center, bottom);
					int cx = origin_x + center;
					for(int i = 0; i < count; ++i, cx += pixel_block)
						cache.ink[i] = shade(std::min(cx, right), cy, left, digit, tube, monochrome);
					cache.y = sample_y;
				}

				if(target.format == video::mono)
				{
					auto *row = target.data + (y - target.y0) * target.stride;
					const auto &patterns = dither_patterns[y & 3];
					const unsigned shift = target.x0 & 3;
					int sample_x = origin_x + first * pixel_block;
					for(int i = first; i <= last; ++i, sample_x += pixel_block)
					{
						const unsigned mask = patterns[(cache.ink[i].gray + 1) >> 4];
						if(!mask) continue;
						const unsigned pattern = (mask << shift | mask >> (8 - shift)) & 255;
						target.mono_run(row, std::max(sample_x, x1) - target.x0,
							std::min(sample_x + pixel_block - 1, x2) - target.x0, pattern);
					}
				}
				else if(pixel_block == 1 && target.format == video::xrgb8888)
				{
					auto *row = reinterpret_cast<std::uint32_t *>(target.data + (y - target.y0) * target.stride);
					for(int i = first; i <= last; ++i) row[origin_x + i - target.x0] = 0xff000000u | cache.ink[i].rgb;
				}
				else
				{
					int sample_x = origin_x + first * pixel_block;
					for(int i = first; i <= last; ++i, sample_x += pixel_block)
						target.span(sample_x, std::min(sample_x + pixel_block - 1, right), y, cache.ink[i]);
				}

			}
		}

		void colon(const Target &target, int x)
		{
			const unsigned color = blend(appearance.color, 0xfff0d0, 105);
			const int radius = tube_w / 25;
			for(int position : {3, 5})
			{
				const int y = tube_y + tube_h * position / 9;
				for(int dy = -radius; dy <= radius; ++dy)
					target.span(x - radius, x + radius, y + dy, {color, 230});
			}
		}

		void paint(const Target &target)
		{
			for(int y = target.clip.y1; y <= target.clip.y2; ++y)
				target.span(target.clip.x1, target.clip.x2, y, {background, 0});
			const auto displayed = digits();
			int x = tube_x;
			for(unsigned i = 0; i < displayed.size(); ++i)
			{
				if(i && i % 2 == 0)
				{
					colon(target, x + pair_gap / 2);
					x += pair_gap;
				}
				else if(i) x += tube_gap;
				lamp(target, x, displayed[i], i);
				x += tube_w;
			}
		}
		bool read_time()
		{
			const auto epoch = video_clock::utc_seconds();
			const bool synced = epoch != 0;
			const unsigned now = synced ? video_clock::local_seconds(epoch) :
				unsigned(time_us_64() / 1000000 % video_clock::day_seconds);
			if(source_label && (shown_seconds == std::numeric_limits<unsigned>::max() || synchronized != synced))
				lv_label_set_text(source_label, synced ? (compact ? "NTP" : "UTC+05") : (compact ? "UP" : "Uptime"));
			synchronized = synced;
			if(shown_seconds == now) return false;
			shown_seconds = now;
			return true;
		}
	}

	Style style()
	{
		const auto value = settings.load(std::memory_order_relaxed);
		return {value & rgb_mask, value >> 24};
	}

	void set_style(Style value)
	{
		settings.store((value.color & rgb_mask) | (std::min(value.flame, 100u) << 24), std::memory_order_relaxed);
	}

	void bind(lv_obj_t *viewport, lv_obj_t *status, video::Config config)
	{
		view = viewport;
		source_label = status;
		completed.store(0, std::memory_order_relaxed);
		dirty = touched = flame_pending = false;
		if(!view) return;
		compact = config.width < 192;
		if(source_label)
		{
			lv_obj_set_style_text_font(source_label, &lv_font_montserrat_12, LV_PART_MAIN);
			lv_obj_align(source_label, LV_ALIGN_TOP_LEFT, 3, 2);
		}
		lv_obj_set_pos(view, 0, 16);
		lv_obj_set_size(view, config.width, config.height - 32);
		lv_obj_update_layout(view);
		lv_obj_get_coords(view, &bounds);
		const int width = lv_area_get_width(&bounds), height = lv_area_get_height(&bounds);
		const int max_width = (width - 8) / 8;
		tube_h = std::min(height * 4 / 5, max_width * 2);
		tube_w = std::min(max_width, tube_h * 5 / 9);
		tube_gap = std::max(2, tube_w / 4);
		pair_gap = std::max(5, tube_w * 2 / 5);
		plume_pad = tube_gap / 2;
		// Bound optical shading to the source texture resolution at any output size.
		pixel_block = std::max((tube_w + int(art::width) - 1) / int(art::width),
			(tube_h + int(art::height) - 1) / int(art::height));
		texture_step_x = int(art::width << 8) / tube_w;
		texture_step_y = int(art::height << 8) / tube_h;
		fade_height = std::max(1, tube_h / 9);
		const int span = 6 * tube_w + 3 * tube_gap + 2 * pair_gap;
		tube_x = bounds.x1 + (width - span) / 2;
		tube_y = bounds.y1 + (height - tube_h) * 4 / 5;
		const int plume_height = tube_h * 2 * fire::top_pad / int(art::height);
		clock_area = {tube_x - plume_pad, std::max<int>(bounds.y1, tube_y - plume_height),
			tube_x + span - 1 + plume_pad, tube_y + tube_h - 1};
		shown_seconds = std::numeric_limits<unsigned>::max();
		(void)read_time();
		appearance = style();
		cathode_core = blend(appearance.color, 0xfff6da, 171);
		for(auto &row : lamp_rows) row.y = -1;
		phase = 0;
		std::memset(heat, 0, sizeof heat);
		phase_at = next_flame_at = last_sample = lv_tick_get();
		dirty = true;
	}

	void tick()
	{
		if(!view) return;
		const unsigned now = lv_tick_get();
		const auto current = style();
		const bool advance_flame = current.flame && !flame_pending &&
			(!appearance.flame || std::int32_t(now - next_flame_at) >= 0);
		bool changed = false;
		if((!current.flame || advance_flame) && now - last_sample >= clock_sample_ms)
		{
			last_sample = now;
			changed = read_time();
		}
		const bool extinguished = appearance.flame && !current.flame;
		if((!current.flame || advance_flame) &&
			(current.color != appearance.color || current.flame != appearance.flame))
		{
			appearance = current;
			cathode_core = blend(appearance.color, 0xfff6da, 171);
			changed = true;
		}
		if(extinguished) std::memset(heat, 0, sizeof heat);
		if(advance_flame)
		{
			++phase;
			phase_at = now;
			flame_pending = true;
			flame_work_us = 0;
			const auto displayed = digits();
			for(unsigned i = 0; i < displayed.size(); ++i)
				fire::advance(heat[i], displayed[i], appearance.flame, phase, i);
			changed = true;
		}
		if(changed)
		{
			dirty = true;
			for(auto &row : lamp_rows) row.y = -1;
			auto area = clock_area;
			if(!appearance.flame && !extinguished) area.y1 = tube_y;
			lv_obj_invalidate_area(view, &area);
		}
	}

	void after_poll(unsigned work_us)
	{
		if(!flame_pending) return;
		flame_work_us += work_us;
		if(dirty) return;
		flame_pending = false;
		// Rest after a finished frame for at least as long as the application spent on it.
		// This leaves half of the application lane available for HTTP and other work.
		const unsigned rest_ms = (flame_work_us + 999) / 1000;
		const unsigned now = lv_tick_get();
		next_flame_at = now + std::max(rest_ms, flame_step_ms - std::min(flame_step_ms, now - phase_at));
	}

	void overlay(lv_display_t *display, const lv_area_t &area, std::uint8_t *data, video::Config config)
	{
		if(!view) return;
		const lv_area_t clip{
			std::max(area.x1,bounds.x1),std::max(area.y1,bounds.y1),
			std::min(area.x2,bounds.x2),std::min(area.y2,bounds.y2)
		};
		if(clip.x1 <= clip.x2 && clip.y1 <= clip.y2)
		{
			const bool partial = config.mode == video::partial;
			const unsigned width = partial ? lv_area_get_width(&area) : config.width;
			const Target target{data + (config.format == video::mono ? video::monochrome_palette : 0), clip,
				lv_draw_buf_width_to_stride(width, lv_display_get_color_format(display)), config.format,
				partial ? area.x1 : 0, partial ? area.y1 : 0};
			paint(target);
			touched = true;
		}
		if(lv_display_flush_is_last(display))
		{
			if(touched && dirty)
			{
				completed.fetch_add(1, std::memory_order_relaxed);
				dirty = false;
			}
			touched = false;
		}
	}

	std::uint32_t updates() { return completed.load(std::memory_order_relaxed); }
}
