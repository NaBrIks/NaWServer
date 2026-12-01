// SPDX-License-Identifier: MIT
#include "video_scenes.hpp"
#include "lvgl.h"
#include "video_packets.hpp"
#include "lvgl_cbor/screen_runtime.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <iterator>

namespace rp_demo::scenes
{
	namespace
	{
				// Adapted from NaCBORUI's lab_widgets::drawing and polar contact tracker.
		lv_point_t polar(int x, int y, int r, int angle)
		{
			return {x + r * lv_trigo_sin(angle + 90) / 32767, y + r * lv_trigo_sin(angle) / 32767};
		}

		void line(lv_layer_t *layer, lv_point_t from, lv_point_t to, lv_color_t color, int width = 1, int opacity = 255)
		{
			lv_draw_line_dsc_t d;
			lv_draw_line_dsc_init(&d);
			d.p1 = {lv_value_precise_t(from.x), lv_value_precise_t(from.y)};
			d.p2 = {lv_value_precise_t(to.x), lv_value_precise_t(to.y)};
			d.color = color;
			d.width = width;
			d.opa = opacity;
			lv_draw_line(layer, &d);
		}

		void arc(lv_layer_t *layer, int x, int y, int r, int start, int end, lv_color_t color, int width)
		{
			lv_draw_arc_dsc_t d;
			lv_draw_arc_dsc_init(&d);
			d.center = {x, y};
			d.radius = r;
			d.start_angle = start;
			d.end_angle = end;
			d.color = color;
			d.width = width;
			lv_draw_arc(layer, &d);
		}

		void circle(lv_layer_t *layer, int x, int y, int r, lv_color_t color)
		{
			lv_draw_rect_dsc_t d;
			lv_draw_rect_dsc_init(&d);
			d.radius = LV_RADIUS_CIRCLE;
			d.bg_color = color;
			d.bg_opa = LV_OPA_COVER;
			const lv_area_t bounds{x - r, y - r, x + r, y + r};
			lv_draw_rect(layer, &d, &bounds);
		}
		lvgl_cbor::ScreenRuntime runtime(nullptr, 0, {}, nullptr, lvgl_cbor::ScreenStyleRetention::Release,
			nullptr, nullptr, nullptr, {}, lvgl_cbor::ScreenViewport::Display);
		lv_obj_t *radar, *cpu_label, *ram_label;
		bool mono;
		unsigned card_format;
		unsigned sweep, radar_at, metrics_at;

		constexpr unsigned animation_width = 48, animation_height = 28;
		constexpr unsigned animation_stride = animation_width * 2;
		constexpr unsigned animation_frame_bytes = animation_stride * animation_height;
		constexpr unsigned animation_count = sizeof(packets::spiral) / animation_frame_bytes;
		static_assert(animation_count == 10 && sizeof(packets::spiral) % animation_frame_bytes == 0);

		constexpr auto animation_frames = []
		{
			std::array<lv_image_dsc_t, animation_count> frames{};
			for(unsigned i = 0; i < frames.size(); ++i)
			{
				auto &frame = frames[i];
				frame.header.magic = LV_IMAGE_HEADER_MAGIC;
				frame.header.cf = LV_COLOR_FORMAT_RGB565;
				frame.header.w = animation_width;
				frame.header.h = animation_height;
				frame.header.stride = animation_stride;
				frame.data_size = animation_frame_bytes;
				frame.data = packets::spiral + i * animation_frame_bytes;
			}
			return frames;
		}();

		void show_color_range(video::Config config)
		{
			constexpr unsigned size = packets::wheel_size;
			static_assert(sizeof packets::wheel == size * size * 3);
			static constexpr auto wheel = []
			{
				lv_image_dsc_t image{};
				image.header.magic = LV_IMAGE_HEADER_MAGIC;
				image.header.cf = LV_COLOR_FORMAT_RGB888;
				image.header.w = size;
				image.header.h = size;
				image.header.stride = size * 3;
				image.data_size = sizeof packets::wheel;
				image.data = packets::wheel;
				return image;
			}();

			const unsigned height = config.height - 45;
			auto *box = runtime.find("wheel_box");
			lv_obj_set_height(box, height);
			lv_obj_set_height(runtime.find("ramps"), height);
			for(const char *id : {"ramp_min", "ramp_max"})
				lv_obj_set_style_text_font(runtime.find(id), &lv_font_montserrat_12, LV_PART_MAIN);

			auto *image = lv_image_create(box);
			lv_image_set_src(image, &wheel);
			lv_image_set_pivot(image, size / 2, size / 2);
			const unsigned side = std::min({height, config.width * 46 / 100, 3 * size});
			lv_image_set_scale(image, side * LV_SCALE_NONE / size);
			lv_obj_center(image);
		}

		void play_spiral(lv_obj_t *parent, video::Config config)
		{
			static auto sources = []
			{
				std::array<const void *, animation_count> src{};
				for(unsigned i = 0; i < src.size(); ++i) src[i] = &animation_frames[i];
				return src;
			}();
			auto *image = lv_animimg_create(parent);
			lv_animimg_set_src(image, sources.data(), sources.size());
			lv_animimg_set_duration(image, 1000);
			lv_animimg_set_repeat_count(image, LV_ANIM_REPEAT_INFINITE);
			lv_image_set_pivot(image, animation_width / 2, animation_height / 2);
			const unsigned scale = std::min((config.height - 46) * LV_SCALE_NONE / animation_height,
				3u * LV_SCALE_NONE);
			lv_image_set_scale(image, scale);
			lv_obj_center(image);
			lv_animimg_start(image);
		}

		void draw_radar(lv_event_t *event)
		{
			auto *layer = lv_event_get_layer(event);
			lv_area_t area;
			lv_obj_get_coords(lv_event_get_target_obj(event), &area);
			const int width = lv_area_get_width(&area), height = lv_area_get_height(&area);
			const int r = std::min(width, height) / 2 - 5;
			if(r < 6) return;

			const int cx = area.x1 + width / 2, cy = area.y1 + height / 2;
			const auto grid = lv_color_hex(mono ? 0xffffff : 0x437a63);
			const auto beam = lv_color_hex(mono ? 0xffffff : 0x68f8a1);
			const auto target = lv_color_hex(mono ? 0xffffff : 0xffcb5a);
			for(int i = 1; i <= 4; ++i)
				arc(layer, cx, cy, r * i / 4, 0, 360, grid, 1);

			for(int i = 0; i < 360; i += 90)
				line(layer, {cx, cy}, polar(cx, cy, r, i), grid);

			if(!mono)
			{
				for(int i = 16; i > 0; i -= 2)
					line(layer, {cx, cy}, polar(cx, cy, r, int(sweep) - i), beam, 2, 54);
			}

			line(layer, {cx, cy}, polar(cx, cy, r, int(sweep)), beam, 2);
			for(const int angle : {42, 158, 267})
			{
				const auto p = polar(cx, cy, r * (50 + angle % 35) / 100, angle);
				circle(layer, p.x, p.y, 3, target);
			}
		}

		void fill(lv_layer_t *layer, const lv_area_t &area, lv_color_t color)
		{
			lv_draw_rect_dsc_t d;
			lv_draw_rect_dsc_init(&d);
			d.bg_color = color;
			d.bg_opa = LV_OPA_COVER;
			lv_draw_rect(layer, &d, &area);
		}

		void draw_test_card(lv_event_t *event)
		{
			auto *layer = lv_event_get_layer(event);
			lv_area_t a;
			lv_obj_get_coords(lv_event_get_target_obj(event), &a);
			lv_area_increase(&a, -1, -1);
			const int w = lv_area_get_width(&a), h = lv_area_get_height(&a);
			const int tones = card_format == video::mono ? 2 : card_format == video::gray2 ? 4 : 16;
			const int scale_end = a.y1 + h / 6;
			for(int i = 0; i < tones; ++i)
			{
				const unsigned value = 255 * i / (tones - 1);
				fill(layer, {a.x1 + i * w / tones, a.y1, a.x1 + (i + 1) * w / tones - 1, scale_end - 1},
					lv_color_make(value, value, value));
			}

			int grid_top = scale_end + 1;
			if(!mono)
			{
				constexpr std::uint32_t bars[]{0xffffff, 0xffff00, 0x00ffff, 0x00ff00,
					0xff00ff, 0xff0000, 0x0000ff, 0x000000};
				grid_top += h / 7;
				for(int i = 0; i < 8; ++i)
					fill(layer, {a.x1 + i * w / 8, scale_end + 1, a.x1 + (i + 1) * w / 8 - 1, grid_top - 2},
						lv_color_hex(bars[i]));
			}

			const auto white = lv_color_white();
			const auto grid = lv_color_hex(card_format == video::mono ? 0xffffff : 0xaaaaaa);
			const int detail_top = a.y2 - h / 4 + 1, grid_bottom = detail_top - 2;
			const int cx = a.x1 + w / 2, cy = (grid_top + grid_bottom) / 2;
			for(int i = 1; i < 8; ++i)
			{
				const int x = a.x1 + i * w / 8;
				line(layer, {x, grid_top}, {x, grid_bottom}, i == 4 ? white : grid);
			}
			for(int i = 0; i <= 4; ++i)
			{
				const int y = grid_top + (grid_bottom - grid_top) * i / 4;
				line(layer, {a.x1, y}, {a.x2, y}, i == 2 ? white : grid);
			}
			arc(layer, cx, cy, (grid_bottom - grid_top) / 2 - 2, 0, 360, white, 2);

			// Three groups of vertical strokes and three of horizontal strokes, at 1, 2 and 4 pixels.
			for(int group = 0; group < 6; ++group)
			{
				const int step = 1 << (group % 3);
				const int left = a.x1 + w * group / 6 + 3;
				const int right = a.x1 + w * (group + 1) / 6 - 4;
				for(int stroke = 0; stroke < 4; ++stroke)
				{
					const int offset = stroke * 2 * step;
					if(group < 3 && left + offset <= right)
						fill(layer, {left + offset, detail_top, std::min(right, left + offset + step - 1), a.y2}, white);
					else if(group >= 3 && detail_top + offset <= a.y2)
						fill(layer, {left, detail_top + offset, right, std::min<int>(a.y2, detail_top + offset + step - 1)}, white);
				}
			}
		}
	}

	bool load(video::Config config)
	{
		const std::uint8_t *data[]{packets::flight, packets::system, packets::colors, packets::animation, packets::color_range};
		const std::size_t sizes[]{sizeof packets::flight, sizeof packets::system, sizeof packets::colors,
			sizeof packets::animation, sizeof packets::color_range};
		static_assert(std::size(data) == video::scene_count && std::size(sizes) == video::scene_count);
		lvgl_cbor::ScreenReply reply;
		if(!runtime.load(data[config.scene], sizes[config.scene], reply))
		{
			std::printf("VIDEO_CBOR_ERROR %s\n", reply.error);
			return false;
		}

		card_format = config.format;
		mono = config.format == video::mono || config.format == video::gray2 || config.format == video::gray8;
		radar = runtime.find("radar");
		cpu_label = runtime.find("cpu");
		ram_label = runtime.find("memory");
		if(radar)
		{
			if(mono) lv_obj_set_style_bg_color(radar, lv_color_black(), LV_PART_MAIN);
			lv_obj_add_event_cb(radar, draw_radar, LV_EVENT_DRAW_MAIN, nullptr);
		}
		if(auto *picture = runtime.find("picture"))
		{
			lv_obj_set_height(picture, int(config.height) - 43);
			lv_obj_add_event_cb(picture, draw_test_card, LV_EVENT_DRAW_MAIN, nullptr);
		}
		if(mono)
		{
			lv_obj_set_style_bg_color(runtime.root(), lv_color_black(), LV_PART_MAIN);
			for(const char *name : {"title", "pressure", "cpu", "memory", "video_mode"})
				if(auto *label = runtime.find(name)) lv_obj_set_style_text_color(label, lv_color_white(), LV_PART_MAIN);
		}

		if(config.scene == video::animation) play_spiral(runtime.root(), config);
		if(config.scene == video::color_range) show_color_range(config);
		show_mode(config);
		return true;
	}

	void show_mode(video::Config config)
	{
		if(auto *label = runtime.find("video_mode"))
		{
			constexpr const char *formats[]{"I1", "Gray2", "RGB121", "RGB332", "L8", "RGB565", "XRGB8888"};
			constexpr const char *modes[]{"PARTIAL", "DIRECT", "FULL", "DIRECTx1"};
			static_assert(std::size(formats) == video::format_count && std::size(modes) == video::mode_count);
			if(config.width < 224) lv_obj_set_style_text_font(label, &lv_font_montserrat_12, LV_PART_MAIN);
			if(config.width == 160 && (config.format == video::xrgb8888 || config.mode == video::direct_single))
				lv_obj_set_style_text_letter_space(label, -1, LV_PART_MAIN);
			else lv_obj_remove_local_style_prop(label, LV_STYLE_TEXT_LETTER_SPACE, LV_PART_MAIN);
			lv_label_set_text_fmt(label, "%s %s %ux%u", formats[config.format], modes[config.mode], config.width, config.height);
		}
	}

	void unload()
	{
		radar = cpu_label = ram_label = nullptr;
		runtime.unload();
	}

	void tick(double cpu, unsigned rtos_free)
	{
		const auto now = lv_tick_get();
		if(radar && now - radar_at >= 110)
		{
			radar_at = now;
			lv_area_t area;
			lv_obj_get_coords(radar, &area);
			const int w = lv_area_get_width(&area), h = lv_area_get_height(&area);
			const int r = std::min(w, h) / 2 - 5;
			const int cx = area.x1 + w / 2, cy = area.y1 + h / 2;
			const int start = int(sweep) - (mono ? 0 : 16);
			sweep = (sweep + 5) % 360;
			if(r >= 6)
			{
				// Restrict invalidation to the old and new beam, including the color trail.
				lv_area_t dirty{cx, cy, cx, cy};
				for(int offset = 0; offset <= (mono ? 5 : 21); ++offset)
				{
					const auto p = polar(cx, cy, r, start + offset);
					dirty.x1 = std::min(dirty.x1, p.x);
					dirty.y1 = std::min(dirty.y1, p.y);
					dirty.x2 = std::max(dirty.x2, p.x);
					dirty.y2 = std::max(dirty.y2, p.y);
				}
				lv_area_increase(&dirty, 3, 3);
				lv_obj_invalidate_area(radar, &dirty);
			}
		}
		if(cpu_label && ram_label && now - metrics_at >= 500)
		{
			metrics_at = now;
			char text[32];
			std::snprintf(text, sizeof text, "CPU %u %%", unsigned(cpu + 0.5));
			if(std::strcmp(lv_label_get_text(cpu_label), text)) lv_label_set_text(cpu_label, text);
			std::snprintf(text, sizeof text, "FreeRTOS %u KiB free", rtos_free / 1024);
			if(std::strcmp(lv_label_get_text(ram_label), text)) lv_label_set_text(ram_label, text);
		}
	}
}
