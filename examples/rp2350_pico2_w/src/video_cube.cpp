// SPDX-License-Identifier: MIT
#include "video_cube.hpp"
#include "video_frame_meter.hpp"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>

namespace rp_demo::cube
{
	namespace
	{
		struct Vec { int x, y, z; };
		struct Face
		{
			unsigned corners[4];
			Vec normal;
			unsigned color, low_color;
		};
		constexpr Face faces[]{
			{{0,2,6,4}, {-1024,0,0}, 0x52b8fa, 0x00ffff},
			{{1,5,7,3}, { 1024,0,0}, 0xf59757, 0xffaa00},
			{{0,4,5,1}, {0,-1024,0}, 0xe76aac, 0xff00ff},
			{{2,3,7,6}, {0, 1024,0}, 0x8aea65, 0x00ff00},
			{{0,1,3,2}, {0,0,-1024}, 0x758cff, 0x0055ff},
			{{4,6,7,5}, {0,0, 1024}, 0xffc755, 0xffff00},
		};
		constexpr unsigned bayer[4][4]{{0,8,2,10},{12,4,14,6},{3,11,1,9},{15,7,13,5}};
		lv_obj_t *view, *label;
		lv_point_t points[8];
		Vec normals[6];
		lv_area_t bounds, footprint;
		int radius;
		unsigned started, updated;
		video::FrameMeter meter;
		bool redraw;
		std::atomic<std::uint32_t> rendered{0};
		std::atomic<unsigned> rate{0};

		void project(unsigned elapsed)
		{
			// Q10 transforms, with perspective and a fixed camera at z = -5120.
			const auto yaw = (elapsed % 6000) * 360 / 6000, pitch = (elapsed % 9000) * 360 / 9000 + 20;
			const int sy = lv_trigo_sin(yaw), cy = lv_trigo_sin(yaw + 90);
			const int sx = lv_trigo_sin(pitch), cx = lv_trigo_sin(pitch + 90);
			const auto rotate = [=](Vec v) {
				const int x = (v.x * cy + v.z * sy) / 32767, z = (v.z * cy - v.x * sy) / 32767;
				return Vec{x, (v.y * cx - z * sx) / 32767, (v.y * sx + z * cx) / 32767};
			};
			const int mid_x = (bounds.x1 + bounds.x2) / 2, mid_y = (bounds.y1 + bounds.y2) / 2;
			for(unsigned i = 0; i < 8; ++i)
			{
				const auto v = rotate({i & 1 ? 1024 : -1024, i & 2 ? 1024 : -1024, i & 4 ? 1024 : -1024});
				points[i] = {mid_x + radius * v.x / (5120 + v.z), mid_y - radius * v.y / (5120 + v.z)};
			}
			footprint = {mid_x, mid_y, mid_x, mid_y};
			for(const auto &p : points)
			{
				footprint.x1 = std::min(footprint.x1, p.x);
				footprint.y1 = std::min(footprint.y1, p.y);
				footprint.x2 = std::max(footprint.x2, p.x);
				footprint.y2 = std::max(footprint.y2, p.y);
			}
			for(unsigned i = 0; i < 6; ++i) normals[i] = rotate(faces[i].normal);
		}

		struct Target
		{
			std::uint8_t *data;
			lv_area_t clip;
			unsigned stride, format;
			int x0, y0;

			void span(int x1, int x2, int y, unsigned rgb, unsigned light) const
			{
				x1 = std::max<int>(x1, clip.x1);
				x2 = std::min<int>(x2, clip.x2);
				if(x1 > x2) return;
				auto *row = data + (y - y0) * stride;
				if(format == video::mono)
				{
					const unsigned level = (light + 1) / 16;
					unsigned pattern = 0;
					for(unsigned bit = 0; bit < 4; ++bit)
						if(level > bayer[y & 3][(x0 + bit) & 3]) pattern |= 0x88u >> bit;
					const unsigned first = x1 - x0, last = x2 - x0;
					const unsigned head = first / 8, tail = last / 8;
					const unsigned head_mask = 0xffu >> (first & 7);
					const unsigned tail_mask = (0xff00u >> (1 + (last & 7))) & 255;
					const auto write = [=](unsigned byte, unsigned mask) {
						row[byte] = (row[byte] & ~mask) | (pattern & mask);
					};
					if(head == tail) write(head, head_mask & tail_mask);
					else
					{
						write(head, head_mask);
						std::memset(row + head + 1, pattern, tail - head - 1);
						write(tail, tail_mask);
					}
					return;
				}
				const unsigned count = x2 - x1 + 1;
				if(format == video::gray8)
					std::fill_n(row + x1 - x0, count, std::uint8_t(light));
				else if(format == video::xrgb8888)
					std::fill_n(reinterpret_cast<std::uint32_t *>(row) + x1 - x0, count, 0xff000000u | rgb);
				else
				{
					auto *pixels = reinterpret_cast<std::uint16_t *>(row);
					if(format == video::gray2)
					{
						for(int x = x1; x <= x2; ++x)
						{
							const unsigned dither = std::min(3u, (light * 3u + bayer[y & 3][x & 3] * 16u) / 255u);
							const unsigned gray = dither * 85;
							pixels[x - x0] = (gray >> 3) << 11 | (gray >> 2) << 5 | (gray >> 3);
						}
					}
					else
					{
						const auto value = std::uint16_t(((rgb >> 8) & 0xf800) | ((rgb >> 5) & 0x7e0) | ((rgb >> 3) & 31));
						std::fill_n(pixels + x1 - x0, count, value);
					}
				}
			}
		};

		void edge(const Target &t, lv_point_t from, lv_point_t to)
		{
			if(std::max(from.y, to.y) < t.clip.y1 || std::min(from.y, to.y) > t.clip.y2) return;
			const int dx = std::abs(to.x - from.x), dy = -std::abs(to.y - from.y);
			const int sx = from.x < to.x ? 1 : -1, sy = from.y < to.y ? 1 : -1;
			int err = dx + dy;
			for(;;)
			{
				if(from.y >= t.clip.y1 && from.y <= t.clip.y2) t.span(from.x, from.x, from.y, 0xffffff, 255);
				if(from.x == to.x && from.y == to.y) break;
				const int twice = err * 2;
				if(twice >= dy) { err += dy; from.x += sx; }
				if(twice <= dx) { err += dx; from.y += sy; }
			}
		}

		void polygon(const Target &t, const Face &face, Vec n)
		{
			// For a convex cube, front faces meet at edges without a depth buffer.
			if(n.z >= -(1024 * 1024) / 5120) return;
			const unsigned light = std::clamp(116 - (n.x + n.y + 2 * n.z) * 53 / 1024, 70, 255);
			auto shade = [&](unsigned shift) { return ((face.color >> shift) & 255u) * light / 255; };
			const unsigned rgb = t.format == video::rgb121 ? face.low_color : (shade(16) << 16) | (shade(8) << 8) | shade(0);
			int lo = t.clip.y2 + 1, hi = t.clip.y1 - 1;
			for(const auto index : face.corners)
			{
				lo = std::min<int>(lo, points[index].y);
				hi = std::max<int>(hi, points[index].y);
			}
			for(int y = std::max<int>(lo, t.clip.y1); y <= std::min<int>(hi, t.clip.y2); ++y)
			{
				int left = t.clip.x2 + 1, right = t.clip.x1 - 1;
				for(unsigned i = 0; i < 4; ++i)
				{
					auto a = points[face.corners[i]], b = points[face.corners[(i + 1) & 3]];
					if(a.y > b.y) std::swap(a, b);
					if(y < a.y || y >= b.y) continue;
					const int x = a.x + (y - a.y) * (b.x - a.x) / (b.y - a.y);
					left = std::min(left, x);
					right = std::max(right, x);
				}
				t.span(left, right, y, rgb, light);
			}
		}
	}

	void bind(lv_obj_t *viewport, lv_obj_t *fps, video::Config config)
	{
		view = viewport;
		label = fps;
		rendered.store(0, std::memory_order_relaxed);
		rate.store(0, std::memory_order_relaxed);
		if(!view) return;
		const unsigned side = std::min(config.width - 6, config.height - 36);
		lv_obj_set_size(view, side, side);
		lv_obj_set_style_text_font(label, &lv_font_montserrat_12, LV_PART_MAIN);
		lv_obj_set_width(label, 92);
		lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
		lv_label_set_text(label, "3D    0.0 FPS");
		lv_obj_update_layout(view);
		lv_obj_get_coords(view, &bounds);
		radius = side * 3 / 4;
		started = updated = lv_tick_get();
		meter.reset(started);
		project(0);
		redraw = true;
	}

	void tick()
	{
		if(!view) return;
		const unsigned now = lv_tick_get();
		unsigned tenths;
		if(meter.sample(now, frames(), tenths))
		{
			rate.store(tenths, std::memory_order_relaxed);
			lv_label_set_text_fmt(label, "3D    %u.%u FPS", tenths / 10, tenths % 10);
		}
		if(!redraw && now - updated >= 16)
		{
			updated = now;
			const auto previous = footprint;
			project(now - started);
			const lv_area_t dirty{std::min(previous.x1, footprint.x1), std::min(previous.y1, footprint.y1),
				std::max(previous.x2, footprint.x2), std::max(previous.y2, footprint.y2)};
			redraw = true;
			lv_obj_invalidate_area(view, &dirty);
		}
	}

	void overlay(lv_display_t *display, const lv_area_t &area, std::uint8_t *data, video::Config c)
	{
		if(!view || c.scene != video::cube_scene) return;
		const lv_area_t clip{std::max(area.x1, bounds.x1), std::max(area.y1, bounds.y1),
			std::min(area.x2, bounds.x2), std::min(area.y2, bounds.y2)};
		const bool partial = c.mode == video::partial;
		const unsigned width = partial ? lv_area_get_width(&area) : c.width;
		if(clip.x1 <= clip.x2 && clip.y1 <= clip.y2)
		{
			const Target target{data + (c.format == video::mono ? video::monochrome_palette : 0),
				clip, lv_draw_buf_width_to_stride(width, lv_display_get_color_format(display)),
				c.format, partial ? area.x1 : 0, partial ? area.y1 : 0};
			if(c.cube_wire)
			{
				for(unsigned i = 0; i < 8; ++i)
					for(unsigned axis = 1; axis <= 4; axis <<= 1)
						if(!(i & axis)) edge(target, points[i], points[i | axis]);
			}
			else
				for(unsigned i = 0; i < 6; ++i) polygon(target, faces[i], normals[i]);
		}
		if(redraw && lv_display_flush_is_last(display))
		{
			rendered.fetch_add(1, std::memory_order_relaxed);
			redraw = false;
		}
	}

	std::uint32_t frames() { return rendered.load(std::memory_order_relaxed); }
	unsigned fps_tenths() { return rate.load(std::memory_order_relaxed); }
}
