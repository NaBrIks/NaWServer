// SPDX-License-Identifier: MIT
#include "video_scenes.hpp"
#include "video_cube.hpp"
#include "video_terrain.hpp"
#include "video_terrain_gneon.hpp"
#include "video_neon.hpp"
#include "pico/cyw43_arch.h"
#include "lwip/ip4_addr.h"
#include "showcase_api.hpp"
#include <FreeRTOS.h>
#include <task.h>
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
		lv_obj_t *radar, *plots, *meters, *core_labels[2], *memory_labels[3];
		constexpr unsigned history_length = 30;
		std::uint8_t history[2][history_length];
		unsigned history_next, history_size, meter_count;
		struct Usage { unsigned used, capacity; };
		Usage usages[3];
		bool compact_metrics;
		bool mono;
		unsigned card_format;
		unsigned sweep, radar_at, metrics_at, ip_at;
		lv_obj_t *ip_label;

		void update_ip(unsigned now)
		{
			if(!ip_label || now - ip_at < 700) return;
			ip_at = now;
			char text[20];
			cyw43_arch_lwip_begin();
			const auto ip = *netif_ip4_addr(&cyw43_state.netif[CYW43_ITF_STA]);
			cyw43_arch_lwip_end();
			if(ip4_addr_isany_val(ip)) std::strcpy(text, "IP --");
			else ip4addr_ntoa_r(&ip, text, sizeof(text));
			if(std::strcmp(lv_label_get_text(ip_label), text)) lv_label_set_text(ip_label, text);
		}

		void show_ip(video::Config config)
		{
			if(!ip_label)
			{
				ip_label = lv_label_create(lv_layer_top());
				lv_obj_set_style_text_font(ip_label, &lv_font_montserrat_12, LV_PART_MAIN);
				lv_obj_set_style_text_color(ip_label, lv_color_white(), LV_PART_MAIN);
				lv_obj_set_style_bg_color(ip_label, lv_color_black(), LV_PART_MAIN);
				lv_obj_set_style_bg_opa(ip_label, LV_OPA_COVER, LV_PART_MAIN);
				lv_obj_set_style_pad_left(ip_label, 3, LV_PART_MAIN);
				lv_obj_set_style_pad_right(ip_label, 3, LV_PART_MAIN);
				lv_obj_align(ip_label, LV_ALIGN_TOP_RIGHT, -2, 1);
				ip_at = lv_tick_get() - 700;
				update_ip(lv_tick_get());
			}
			if(config.width < 320)
			{
				if(auto *fps = runtime.find("fps"))
					lv_obj_align(fps, LV_ALIGN_TOP_LEFT, 4, config.width < 224 ? 14 : 2);
				if(config.scene != video::system)
					if(auto *title = runtime.find("title"))
						{
						if(config.width < 224) lv_obj_set_hidden(title, true);
						else lv_obj_align(title, LV_ALIGN_TOP_LEFT, 4, 2);
					}
			}
		}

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

		lv_area_t coordinates(lv_event_t *event)
		{
			lv_area_t area;
			lv_obj_get_coords(lv_event_get_target_obj(event), &area);
			return area;
		}

		void draw_plots(lv_event_t *event)
		{
			auto *layer = lv_event_get_layer(event);
			const auto area = coordinates(event);
			const int cell = lv_area_get_width(&area) / 2;
			const auto baseline = lv_color_hex(mono ? 0xffffff : 0x7694a8);
			const auto grid = lv_color_hex(0x36576e);
			for(unsigned core = 0; core < 2; ++core)
			{
				const int x1 = area.x1 + core * cell, x2 = x1 + cell - 7;
				const int y1 = area.y1 + 1, y2 = area.y2 - 2;
				line(layer, {x1, y2}, {x2, y2}, baseline);
				line(layer, {x1, y1}, {x1, y2}, baseline);
				if(!mono)
				{
					line(layer, {x1 + 1, y1}, {x2, y1}, grid);
					line(layer, {x1 + 1, (y1 + y2) / 2}, {x2, (y1 + y2) / 2}, grid);
				}
				const auto color = lv_color_hex(mono ? 0xffffff : core == 0 ? 0x91e4fa : 0x9affc2);
				lv_point_t previous{};
				for(unsigned i = 0; i < history_size; ++i)
				{
					const unsigned slot = (history_next + history_length - history_size + i) % history_length;
					const int column = history_length - history_size + i;
					const lv_point_t p{x1 + 1 + column * (x2 - x1 - 1) / int(history_length - 1),
						y2 - 1 - int(history[core][slot]) * (y2 - y1 - 1) / 100};
					if(i) line(layer, previous, p, color, 2);
					else circle(layer, p.x, p.y, 1, color);
					previous = p;
				}
			}
		}

		void draw_meters(lv_event_t *event)
		{
			auto *layer = lv_event_get_layer(event);
			const auto area = coordinates(event);
			const int cell = lv_area_get_width(&area) / int(meter_count);
			for(unsigned i = 0; i < meter_count; ++i)
			{
				const int left = area.x1 + i * cell, width = cell - 7;
				const auto border = lv_color_hex(mono ? 0xffffff : 0x7694a8);
				const auto color = lv_color_hex(mono ? 0xffffff : i == 0 ? 0x91e4fa : i == 1 ? 0x9affc2 : 0xffcb5a);
				fill(layer, {left, area.y1, left + width - 1, area.y1}, border);
				fill(layer, {left, area.y2, left + width - 1, area.y2}, border);
				if(!usages[i].capacity) continue;
				const int used = (width - 2) * std::min(usages[i].used, usages[i].capacity) / usages[i].capacity;
				if(used) fill(layer, {left + 1, area.y1 + 1, left + used, area.y2 - 1}, color);
			}
		}

		void setup_metrics(video::Config config)
		{
			plots = runtime.find("plots");
			meters = runtime.find("meters");
			if(!plots) return;
			core_labels[0] = runtime.find("core0");
			core_labels[1] = runtime.find("core1");
			memory_labels[0] = runtime.find("rtos");
			memory_labels[1] = runtime.find("video_ram");
			memory_labels[2] = runtime.find("libc");
			history_next = history_size = 0;
			metrics_at = lv_tick_get() - 1000;
			compact_metrics = config.width < 360;
			meter_count = config.width >= 300 ? 3 : 2;
			const bool short_screen = config.height < 90;
			const int width = int(config.width) - 12, height = config.height;
			const int labels_y = short_screen ? 14 : 18;
			const int chart_y = labels_y + 16, ram_y = height - (short_screen ? 23 : 43);
			if(config.width < 180) lv_label_set_text(runtime.find("title"), "RP2350 / 520K");
			lv_obj_align(runtime.find("title"), LV_ALIGN_TOP_LEFT, 6, 2);
			if(short_screen)
			{
				lv_obj_set_hidden(runtime.find("title"), true);
				lv_obj_set_hidden(runtime.find("video_mode"), true);
			}
			lv_obj_set_style_text_font(runtime.find("title"), &lv_font_montserrat_12, LV_PART_MAIN);
			lv_obj_set_pos(plots, 6, chart_y);
			lv_obj_set_size(plots, width, ram_y - chart_y - 1);
			lv_obj_set_pos(meters, 6, ram_y + 14);
			lv_obj_set_size(meters, width, short_screen ? 4 : 8);
			for(unsigned i = 0; i < 2; ++i)
			{
				lv_obj_set_pos(core_labels[i], 6 + i * (width / 2), labels_y);
				lv_obj_set_style_text_font(core_labels[i], &lv_font_montserrat_12, LV_PART_MAIN);
			}
			for(unsigned i = 0; i < 3; ++i)
			{
				if(i >= meter_count) lv_obj_set_hidden(memory_labels[i], true);
				lv_obj_set_pos(memory_labels[i], 6 + i * (width / int(meter_count)), ram_y);
				lv_obj_set_style_text_font(memory_labels[i], &lv_font_montserrat_12, LV_PART_MAIN);
			}
			lv_obj_add_event_cb(plots, draw_plots, LV_EVENT_DRAW_MAIN, nullptr);
			lv_obj_add_event_cb(meters, draw_meters, LV_EVENT_DRAW_MAIN, nullptr);
		}

		void sample_metrics(unsigned now)
		{
			if(!plots || now - metrics_at < 1000) return;
			metrics_at = now;
			const auto cpu = showcase::corePercent();
			for(unsigned i = 0; i < 2; ++i)
			{
				history[i][history_next] = std::clamp(int(cpu[i] + 0.5), 0, 100);
				lv_label_set_text_fmt(core_labels[i], "CPU%u %3u%%", i, unsigned(history[i][history_next]));
			}
			history_next = (history_next + 1) % history_length;
			history_size = std::min(history_size + 1, history_length);
			usages[0] = {configTOTAL_HEAP_SIZE - unsigned(xPortGetFreeHeapSize()), configTOTAL_HEAP_SIZE};
			usages[1] = {video::required(video::active()), video::arena_bytes};
			if(!video::ready()) usages[1].used = 0;
			const auto heap = video::heap_memory();
			usages[2] = {heap.used, heap.capacity};
			constexpr const char *names[]{"RTOS", "Video", "newlib"}, *short_names[]{"RT", "V", "C"};
			for(unsigned i = 0; i < meter_count; ++i)
			{
				const auto &u = usages[i];
				if(compact_metrics)
					lv_label_set_text_fmt(memory_labels[i], "%s %uK", short_names[i], u.used / 1024);
				else
					lv_label_set_text_fmt(memory_labels[i], "%s %u/%u KiB", names[i], u.used / 1024, u.capacity / 1024);
			}
			lv_obj_invalidate(plots);
			lv_obj_invalidate(meters);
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
		const std::uint8_t *data[]{packets::flight, packets::system, packets::colors, packets::animation, packets::color_range, packets::cube, packets::mountains, packets::neon, packets::mountains_gneon};
		const std::size_t sizes[]{sizeof packets::flight, sizeof packets::system, sizeof packets::colors,
			sizeof packets::animation, sizeof packets::color_range, sizeof packets::cube, sizeof packets::mountains, sizeof packets::neon, sizeof packets::mountains_gneon};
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
		setup_metrics(config);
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
		cube::bind(runtime.find("cube"), runtime.find("fps"), config);
		terrain::bind(runtime.find("terrain"), runtime.find("fps"), runtime.find("cpu"), config);
		terrain_gneon::bind(runtime.find("terrain_gneon"), runtime.find("fps"), runtime.find("cpu"), config);
		neon::bind(runtime.find("neon"), runtime.find("neon_status"), config);
		show_ip(config);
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
			if(config.width <= 160 && (config.format == video::xrgb8888 || config.mode == video::direct_single))
				lv_obj_set_style_text_letter_space(label, -1, LV_PART_MAIN);
			else lv_obj_remove_local_style_prop(label, LV_STYLE_TEXT_LETTER_SPACE, LV_PART_MAIN);
			lv_label_set_text_fmt(label, "%s %s %ux%u", formats[config.format], modes[config.mode], config.width, config.height);
		}
	}

	void unload()
	{
		radar = plots = meters = nullptr;
		cube::bind(nullptr, nullptr, {});
		terrain::bind(nullptr, nullptr, nullptr, {});
		terrain_gneon::bind(nullptr, nullptr, nullptr, {});
		neon::bind(nullptr, nullptr, {});
		if(ip_label) lv_obj_delete(ip_label);
		ip_label = nullptr;
		runtime.unload();
	}

	void tick()
	{
		cube::tick();
		terrain::tick();
		terrain_gneon::tick();
		neon::tick();
		update_ip(lv_tick_get());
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
		sample_metrics(now);
	}
}
