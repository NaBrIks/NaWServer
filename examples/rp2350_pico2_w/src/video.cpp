// SPDX-License-Identifier: MIT
#include "video.hpp"
#include "video_scenes.hpp"
#include "video_cube.hpp"
#include "video_terrain.hpp"
#include "video_terrain_gneon.hpp"
#include "video_neon.hpp"
#include "lvgl.h"
#include "pico/stdlib.h"
#include "pico/mutex.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/resets.h"
#include <FreeRTOS.h>
#include <task.h>
#include "hardware/structs/bus_ctrl.h"
#include "hardware/structs/hstx_ctrl.h"
#include "hardware/structs/hstx_fifo.h"
#include <algorithm>
#include <atomic>
#include <cstring>

namespace rp_demo::video
{
	namespace
	{
		constexpr std::uint32_t repeat_raw = 0x1000, tmds = 0x2000, repeat_tmds = 0x3000, nop = 0xf000;
		constexpr unsigned handoff_start_lines = 8;
		constexpr unsigned max_vblank = timings[1].v_blank();
		constexpr unsigned max_output_height = timings[2].height;
		constexpr unsigned porch_words = 8;
		constexpr std::uint32_t symbol(bool h, bool v)
		{
			constexpr std::uint32_t code[]{0x354, 0x0ab, 0x154, 0x2ab};
			return code[(v ? 2 : 0) | (h ? 1 : 0)] | (code[0] << 10) | (code[0] << 20);
		}

		struct Transfer { std::uint32_t control, destination, count, source; };
		static_assert(sizeof(Transfer) == 16);
		alignas(4) std::uint8_t arena[arena_bytes];
		Transfer list[2 * max_output_height + max_vblank + 1];
		std::uint32_t blank[7], sync[7], black_line[porch_words + 2], prefix[porch_words + 3], following_prefix[porch_words + 5], suffix[2];
		std::uintptr_t first;
		int pixels_channel = -1, list_channel = -1, rewind_channel = -1;
		std::atomic<std::uint32_t> frame_count{0}, swap_count{0};
		std::atomic<std::uint8_t *> next_pixels{nullptr};
		unsigned image_entry, image_height, image_stride, image_offset;
		const Timing *scan_timing = &timings[0];
		struct Frame
		{
			unsigned width, left, right, top, height, stride, offset, words;
			std::uint32_t encoding, shifts, pixel_control;
			const std::uint8_t *data;
		};
		Frame pending_frame{};
		std::atomic<bool> frame_pending{false};
		std::atomic<std::uint32_t> handoff_max_us{0}, late_handoffs{0};
		std::uint32_t send_control, tail_control;
		std::atomic<const std::uint8_t *> scanout_pixels{nullptr};
		std::atomic<std::uint32_t> blank_frames{0};
		bool running = false, preparing_frame = false;
		auto_init_mutex(config_mutex);
		bool has_requested = false, has_actual = false;
		Config requested_config{}, actual_config{};
		std::atomic<const char *> failure{nullptr};
		lv_display_t *display = nullptr;
		std::uint8_t *pixels = nullptr;
		Config rendering{};

		void frame_complete();

		void wait_for_scanout(lv_display_t *)
		{
			while(next_pixels.load(std::memory_order_acquire)) vTaskDelay(1);
		}

		void stop()
		{
			wait_for_scanout(display);
			running = false;
			dma_channel_set_irq1_enabled(rewind_channel, false);
			const int channels[]{pixels_channel, list_channel, rewind_channel};
			for(const int channel : channels)
				hw_clear_bits(&dma_channel_hw_addr(channel)->al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
			for(const int channel : channels) dma_channel_abort(channel);
			dma_hw->ints1 = 1u << rewind_channel;
			reset_block(RESETS_RESET_HSTX_BITS);
			unreset_block_wait(RESETS_RESET_HSTX_BITS);
		}

		bool claim()
		{
			if(pixels_channel >= 0) return true;
			int *channels[]{&pixels_channel, &list_channel, &rewind_channel};
			for(auto *channel : channels)
			{
				*channel = dma_claim_unused_channel(false);
				if(*channel < 0)
				{
					for(auto *item : channels)
					{
						if(*item >= 0) dma_channel_unclaim(*item);
						*item = -1;
					}
					return false;
				}
			}
			irq_set_exclusive_handler(DMA_IRQ_1, frame_complete);
			irq_set_enabled(DMA_IRQ_1, true);
			hw_set_bits(&bus_ctrl_hw->priority, BUSCTRL_BUS_PRIORITY_DMA_R_BITS | BUSCTRL_BUS_PRIORITY_DMA_W_BITS);
			return true;
		}

		std::uint32_t lane(unsigned bit, unsigned count)
		{
			return ((count - 1) << HSTX_CTRL_EXPAND_TMDS_L0_NBITS_LSB) | ((bit + count + 24) & 31);
		}

		Frame make_frame(Config c)
		{
			const auto format = c.format;
			std::uint32_t b, g, r;
			switch(format)
			{
			case mono: b = g = r = lane(31, 1); break;
			case gray2: b = g = r = lane(0, 2); break;
			case rgb121: b = lane(0, 1); g = lane(1, 2); r = lane(3, 1); break;
			case rgb332: b = lane(0, 2); g = lane(2, 3); r = lane(5, 3); break;
			case gray8: b = g = r = lane(0, 8); break;
			case xrgb8888: b = lane(0, 8); g = lane(8, 8); r = lane(16, 8); break;
			default: b = lane(0, 5); g = lane(5, 6); r = lane(11, 5); break;
			}
			const auto shifts = ((32 / bits[format] & 31) << HSTX_CTRL_EXPAND_SHIFT_ENC_N_SHIFTS_LSB) |
				(((format == mono ? 31 : bits[format]) & 31) << HSTX_CTRL_EXPAND_SHIFT_ENC_SHIFT_LSB) |
				(1u << HSTX_CTRL_EXPAND_SHIFT_RAW_N_SHIFTS_LSB);
			const auto &t = *scan_timing;
			const auto width = std::min(c.width, t.width / width_step * width_step);
			const auto height = std::min(c.height, t.height);
			const auto left = (t.width - width) / 2;
			const auto stride = c.width * bits[format] / 8;
			// Keep the window centered on the logical scene and its source word-aligned.
			const auto offset_x = (((c.width - width) * bits[format] / 16) + 2u) & ~3u;
			const auto offset = (c.height - height) / 2 * stride + offset_x;
			return {width, left, t.width - width - left, (t.height - height) / 2, height,
				stride, offset, width * bits[format] / 32, b | (g << 8) | (r << 16), shifts,
				send_control | (format == mono ? DMA_CH0_CTRL_TRIG_BSWAP_BITS : 0), pixels};
		}

		void __not_in_flash_func(write_active_lines)(const Frame &frame)
		{
			// Sync keeps running on the initial descriptors while the active list is rewritten.
			auto *out = list + scan_timing->v_blank();
			constexpr auto fifo = HSTX_FIFO_BASE + HSTX_FIFO_FIFO_OFFSET;
			const auto blank_pixels = Transfer{send_control, fifo, count_of(black_line), reinterpret_cast<std::uintptr_t>(black_line)};
			if(frame.height)
			{
				hstx_ctrl_hw->expand_tmds = frame.encoding;
				hstx_ctrl_hw->expand_shift = frame.shifts;
				prefix[porch_words] = frame.left ? (repeat_tmds | frame.left) : (tmds | frame.width);
				prefix[porch_words + 2] = tmds | frame.width;
				suffix[0] = repeat_tmds | frame.right;
			}

			for(unsigned y = 0; y < frame.top; ++y) *out++ = blank_pixels;
			image_entry = out - list + 1;
			image_height = frame.height;
			image_stride = frame.stride;
			image_offset = frame.offset;
			const auto left = Transfer{send_control, fifo, frame.left ? count_of(prefix) : porch_words + 1,
				reinterpret_cast<std::uintptr_t>(prefix)};
			auto following = left;
			if(frame.right)
			{
				// Finish the previous scanline at the start of the next command transfer.
				following_prefix[0] = suffix[0];
				for(unsigned i = 0; i < left.count; ++i) following_prefix[i + 2] = prefix[i];
				following.count += 2;
				following.source = reinterpret_cast<std::uintptr_t>(following_prefix);
			}
			auto row = Transfer{frame.pixel_control, fifo, frame.words,
				reinterpret_cast<std::uintptr_t>(frame.data) + frame.offset};
			for(unsigned y = 0; y < frame.height; ++y, row.source += frame.stride)
			{
				*out++ = y == 0 ? left : following;
				*out++ = row;
			}
			if(frame.right) *out++ = {send_control, fifo, count_of(suffix), reinterpret_cast<std::uintptr_t>(suffix)};
			for(unsigned y = frame.top + frame.height; y < scan_timing->height; ++y) *out++ = blank_pixels;
			auto &last = out[-1];
			last.control = tail_control | (last.control & DMA_CH0_CTRL_TRIG_BSWAP_BITS);
			__dmb();
			scanout_pixels.store(frame.data, std::memory_order_relaxed);
		}

		void __not_in_flash_func(frame_complete)()
		{
			dma_hw->ints1 = 1u << rewind_channel;
			frame_count.store(frame_count.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
			if(!scanout_pixels.load(std::memory_order_relaxed))
				blank_frames.store(blank_frames.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
			const auto address = dma_channel_hw_addr(list_channel)->read_addr;
			const auto blank_end = scan_timing->v_blank();
			const auto safe_start = std::min(handoff_start_lines, blank_end / 2);
			if(address < first || address >= reinterpret_cast<std::uintptr_t>(&list[safe_start])) return;
			if(frame_pending.load(std::memory_order_acquire))
			{
				const auto began = time_us_32();
				if(pending_frame.height && scanout_pixels.load(std::memory_order_relaxed) &&
					(hstx_ctrl_hw->expand_tmds != pending_frame.encoding || hstx_ctrl_hw->expand_shift != pending_frame.shifts))
				{
					// Wait until two complete sync lines have passed the FIFO before changing the encoder.
					const auto sync_entered = reinterpret_cast<std::uintptr_t>(&list[3]);
					while(dma_channel_hw_addr(list_channel)->read_addr < sync_entered)
						if(time_us_32() - began > 120) return;
					if(dma_channel_hw_addr(list_channel)->read_addr >= reinterpret_cast<std::uintptr_t>(&list[safe_start])) return;
				}
				write_active_lines(pending_frame);
				const auto elapsed = time_us_32() - began;
				if(elapsed > handoff_max_us.load(std::memory_order_relaxed))
					handoff_max_us.store(elapsed, std::memory_order_relaxed);
				if(dma_channel_hw_addr(list_channel)->read_addr >= reinterpret_cast<std::uintptr_t>(&list[blank_end]))
					late_handoffs.store(late_handoffs.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
				frame_pending.store(false, std::memory_order_release);
				return;
			}

			auto *next = next_pixels.load(std::memory_order_acquire);
			if(!next) return;
			scanout_pixels.store(next, std::memory_order_relaxed);
			unsigned entry = image_entry;
			next += image_offset;
			for(unsigned y = 0; y < image_height; ++y, entry += 2, next += image_stride)
				list[entry].source = reinterpret_cast<std::uintptr_t>(next);
			__dmb();
			swap_count.store(swap_count.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
			next_pixels.store(nullptr, std::memory_order_release);
		}

		void present(const Frame &frame)
		{
			pending_frame = frame;
			frame_pending.store(true, std::memory_order_release);
			while(frame_pending.load(std::memory_order_acquire)) vTaskDelay(1);
		}

		void start(Config c)
		{
			scan_timing = timing_for(c.refresh_hz);
			const auto &t = *scan_timing;
			const unsigned back = horizontal_total(t, c.refresh_hz) - t.width - t.h_front - t.h_sync;
			const bool idle = !t.h_positive;
			const std::uint32_t off[]{repeat_raw | t.h_front, symbol(idle, true),
				repeat_raw | t.h_sync, symbol(!idle, true), repeat_raw | (back + t.width), symbol(idle, true), nop};
			const std::uint32_t on[]{repeat_raw | t.h_front, symbol(idle, false),
				repeat_raw | t.h_sync, symbol(!idle, false), repeat_raw | (back + t.width), symbol(idle, false), nop};
			const std::uint32_t porch[]{repeat_raw | t.h_front, symbol(idle, true), nop, repeat_raw | t.h_sync,
				symbol(!idle, true), nop, repeat_raw | back, symbol(idle, true)};
			static_assert(count_of(porch) == porch_words);
			std::memcpy(blank, off, sizeof blank);
			std::memcpy(sync, on, sizeof sync);
			std::memcpy(prefix, porch, sizeof porch);
			std::memcpy(black_line, porch, sizeof porch);
			black_line[porch_words] = repeat_tmds | t.width;
			auto send = dma_channel_get_default_config(pixels_channel);
			channel_config_set_dreq(&send, DREQ_HSTX);
			channel_config_set_irq_quiet(&send, true);
			channel_config_set_high_priority(&send, true);
			channel_config_set_chain_to(&send, list_channel);
			auto tail = send;
			channel_config_set_chain_to(&tail, rewind_channel);
			send_control = send.ctrl;
			tail_control = tail.ctrl;
			for(unsigned y = 0; y < t.v_blank(); ++y)
				list[y] = {send_control, HSTX_FIFO_BASE + HSTX_FIFO_FIFO_OFFSET, 7,
					reinterpret_cast<std::uintptr_t>(y >= t.v_front && y < t.v_front + t.v_sync ? sync : blank)};
			write_active_lines(make_frame(c));
			hstx_ctrl_hw->bit[2] = HSTX_CTRL_BIT0_CLK_BITS;
			hstx_ctrl_hw->bit[3] = HSTX_CTRL_BIT0_CLK_BITS | HSTX_CTRL_BIT0_INV_BITS;
			const unsigned outputs[]{0, 6, 4};
			for(unsigned i = 0; i < 3; ++i)
			{
				const auto value = ((i * 10) << HSTX_CTRL_BIT0_SEL_P_LSB) |
					((i * 10 + 1) << HSTX_CTRL_BIT0_SEL_N_LSB);
				hstx_ctrl_hw->bit[outputs[i]] = value;
				hstx_ctrl_hw->bit[outputs[i] + 1] = value | HSTX_CTRL_BIT0_INV_BITS;
			}
			for(unsigned gpio = 12; gpio <= 19; ++gpio) gpio_set_function(gpio, GPIO_FUNC_HSTX);
			hstx_ctrl_hw->csr = HSTX_CTRL_CSR_EXPAND_EN_BITS |
				(5u << HSTX_CTRL_CSR_CLKDIV_LSB) | (5u << HSTX_CTRL_CSR_N_SHIFTS_LSB) |
				(2u << HSTX_CTRL_CSR_SHIFT_LSB) | HSTX_CTRL_CSR_EN_BITS;
			auto control = dma_channel_get_default_config(list_channel);
			channel_config_set_write_increment(&control, true);
			channel_config_set_ring(&control, true, 4);
			channel_config_set_irq_quiet(&control, true);
			channel_config_set_high_priority(&control, true);
			dma_channel_configure(list_channel, &control, &dma_channel_hw_addr(pixels_channel)->al3_ctrl, list, 4, false);
			first = reinterpret_cast<std::uintptr_t>(list);
			auto rewind = dma_channel_get_default_config(rewind_channel);
			channel_config_set_read_increment(&rewind, false);
			channel_config_set_high_priority(&rewind, true);
			dma_channel_configure(rewind_channel, &rewind, &dma_channel_hw_addr(list_channel)->al3_read_addr_trig,
				&first, 1, false);
			dma_channel_set_irq1_enabled(rewind_channel, true);
			dma_channel_start(list_channel);
			running = true;
		}

		void partial_flush(lv_display_t *disp, const lv_area_t *area, std::uint8_t *data)
		{
			const auto c = rendering;
			cube::overlay(disp, *area, data, c);
			terrain::overlay(disp, *area, data, c);
			terrain_gneon::overlay(disp, *area, data, c);
			neon::overlay(disp, *area, data, c);
			const unsigned depth = bits[c.format], stride = c.width * depth / 8;
			const unsigned width = lv_area_get_width(area);
			if(native(c.format))
			{
				const unsigned row_bytes = width * depth / 8;
				const unsigned draw_stride = lv_draw_buf_width_to_stride(width, lv_display_get_color_format(disp));
				if(c.format == mono) data += monochrome_palette;
				auto *dest = pixels + area->y1 * stride + area->x1 * depth / 8;
				for(int y = area->y1; y <= area->y2; ++y, dest += stride, data += draw_stride)
					std::memcpy(dest, data, row_bytes);
				lv_display_flush_ready(disp);
				return;
			}

			const unsigned draw_stride = lv_draw_buf_width_to_stride(width, LV_COLOR_FORMAT_RGB565);
			for(int y = area->y1; y <= area->y2; ++y)
			{
				const auto *row = reinterpret_cast<const std::uint16_t *>(data);
				for(int x = area->x1; x <= area->x2; ++x)
				{
					const unsigned rgb = *row++, r = rgb >> 11, g = (rgb >> 5) & 63, b = rgb & 31;
					const unsigned gray = (r * 76 + g * 75 + b * 30) >> 5;
					unsigned value;
					switch(c.format)
					{
					case mono: value = gray >> 7; break;
					case gray2: value = gray >> 6; break;
					case rgb121: value = (r >> 4) << 3 | (g >> 4) << 1 | (b >> 4); break;
					case rgb332: value = (rgb >> 8 & 0xe0) | (rgb >> 6 & 0x1c) | (rgb >> 3 & 3); break;
					case gray8: value = gray; break;
					default: value = rgb; break;
					}

					auto *dest = pixels + y * stride + x * depth / 8;
					if(depth == 16) std::memcpy(dest, &value, 2);
					else if(depth == 8) *dest = value;
					else
					{
						const unsigned shift = c.format == mono ? 7 - (x & 7) : (x * depth) & 7;
						const unsigned mask = ((1u << depth) - 1) << shift;
						*dest = (*dest & ~mask) | ((value << shift) & mask);
					}
				}
				data += draw_stride;
			}
			lv_display_flush_ready(disp);
		}

		void direct_flush(lv_display_t *disp, const lv_area_t *area, std::uint8_t *data)
		{
			cube::overlay(disp, *area, data, rendering);
			terrain::overlay(disp, *area, data, rendering);
			terrain_gneon::overlay(disp, *area, data, rendering);
			neon::overlay(disp, *area, data, rendering);
			if(rendering.mode == direct_single || !lv_display_flush_is_last(disp))
			{
				lv_display_flush_ready(disp);
				return;
			}
			auto *next = data + (rendering.format == mono ? monochrome_palette : 0);
			if(preparing_frame)
			{
				pixels = next;
				lv_display_flush_ready(disp);
				return;
			}
			next_pixels.store(next, std::memory_order_release);
		}

		std::uint32_t tick_ms() { return to_ms_since_boot(get_absolute_time()); }

		unsigned frame_bytes(Config c) { return c.width * c.height * bits[c.format] / 8; }

		bool apply(Config config)
		{
			if(!claim()) return false;
			const bool timing_changed = running && config.refresh_hz != rendering.refresh_hz;
			const bool same_geometry = display && config.width == rendering.width && config.height == rendering.height &&
				config.format == rendering.format;
			if(same_geometry && config.mode == rendering.mode)
			{
				if(config.scene != rendering.scene && !scenes::load(config)) return false;
				if(timing_changed)
				{
					stop();
					pixels = const_cast<std::uint8_t *>(scanout_pixels.load(std::memory_order_relaxed));
					start(config);
				}
				rendering = config;
				mutex_enter_blocking(&config_mutex);
				actual_config = config;
				has_actual = true;
				mutex_exit(&config_mutex);
				return true;
			}

			wait_for_scanout(display);
			if(display) lv_display_flush_ready(display);
			const bool reload_scene = !same_geometry || config.scene != rendering.scene;
			if(!same_geometry)
			{
				if(display)
				{
					scenes::unload();
					lv_display_delete(display);
				}
				display = lv_display_create(config.width, config.height);
				if(!display) return false;
				lv_display_set_default(display);
				constexpr lv_color_format_t draw_formats[]{
					LV_COLOR_FORMAT_I1, LV_COLOR_FORMAT_RGB565, LV_COLOR_FORMAT_RGB565, LV_COLOR_FORMAT_RGB565,
					LV_COLOR_FORMAT_L8, LV_COLOR_FORMAT_RGB565, LV_COLOR_FORMAT_XRGB8888
				};
				static_assert(count_of(draw_formats) == format_count);
				lv_display_set_color_format(display, draw_formats[config.format]);
			}

			const bool loaded = !reload_scene || scenes::load(config);
			if(!reload_scene) scenes::show_mode(config);
			const auto needed = required(config);
			const auto *front = scanout_pixels.load(std::memory_order_relaxed);
			auto *buffers = arena;
			if(front && needed > unsigned(front - arena))
			{
				const auto *end = arena + arena_bytes;
				if(needed <= unsigned(end - (front + frame_bytes(rendering)))) buffers = arena + arena_bytes - needed;
				else if(timing_changed) stop();
				else if(!same_geometry) present({});
			}
			if(!same_geometry) std::memset(buffers, 0, needed);
			rendering = config;
			lv_display_set_flush_wait_cb(display, nullptr);
			const auto bytes = frame_bytes(config);
			pixels = buffers;
			if(config.mode == partial)
			{
				lv_display_set_buffers(display, buffers + bytes, nullptr, partial_bytes(config),
					LV_DISPLAY_RENDER_MODE_PARTIAL);
				lv_display_set_flush_cb(display, partial_flush);
			}
			else
			{
				const unsigned palette_bytes = config.format == mono ? monochrome_palette : 0;
				const unsigned buffer_bytes = bytes + palette_bytes;
				auto *draw = buffers;
				auto *back = config.mode == direct_single ? nullptr : buffers + buffer_bytes;
				pixels = buffers + palette_bytes;
				if(back && scanout_pixels.load(std::memory_order_relaxed) == pixels) std::swap(draw, back);
				lv_display_set_buffers(display, draw, back, buffer_bytes,
					config.mode == full ? LV_DISPLAY_RENDER_MODE_FULL : LV_DISPLAY_RENDER_MODE_DIRECT);
				lv_display_set_flush_cb(display, direct_flush);
				if(back) lv_display_set_flush_wait_cb(display, wait_for_scanout);
			}

			preparing_frame = true;
			lv_obj_invalidate(lv_display_get_screen_active(display));
			lv_refr_now(display);
			preparing_frame = false;
			if(timing_changed && running) stop();
			if(!running) start(config);
			else if(!same_geometry) present(make_frame(config));
			else
			{
				next_pixels.store(pixels, std::memory_order_release);
				wait_for_scanout(display);
			}
			mutex_enter_blocking(&config_mutex);
			actual_config = config;
			has_actual = true;
			mutex_exit(&config_mutex);
			return loaded;
		}
	}

	bool request(Config c)
	{
		if(required(c) > arena_bytes) return false;
		mutex_enter_blocking(&config_mutex);
		const bool accepted = !has_requested;
		if(accepted)
		{
			requested_config = c;
			has_requested = true;
		}
		mutex_exit(&config_mutex);
		return accepted;
	}

	Config active()
	{
		mutex_enter_blocking(&config_mutex);
		const Config c = actual_config;
		mutex_exit(&config_mutex);
		return c;
	}

	bool pending()
	{
		mutex_enter_blocking(&config_mutex);
		const bool value = has_requested;
		mutex_exit(&config_mutex);
		return value;
	}

	bool ready()
	{
		mutex_enter_blocking(&config_mutex);
		const bool value = has_actual;
		mutex_exit(&config_mutex);
		return value;
	}
	const char *error() { return failure.load(); }
	std::uint32_t frames() { return frame_count.load(std::memory_order_relaxed); }
	std::uint32_t swaps() { return swap_count.load(std::memory_order_relaxed); }
	std::uint32_t max_handoff_us() { return handoff_max_us.load(std::memory_order_relaxed); }
	std::uint32_t missed_handoffs() { return late_handoffs.load(std::memory_order_relaxed); }
	std::uint32_t transition_blank_frames() { return blank_frames.load(std::memory_order_relaxed); }
	unsigned dma_bytes()
	{
		return sizeof(list) + sizeof(blank) + sizeof(sync) + sizeof(black_line) +
			sizeof(prefix) + sizeof(following_prefix) + sizeof(suffix) + sizeof(first) + sizeof(pending_frame);
	}

	void poll()
	{
		static bool initialized = false;
		if(!initialized)
		{
			lv_init();
			lv_tick_set_cb(tick_ms);
			initialized = true;
			if(!pending()) request({640, 480, mono, direct, flight, default_refresh_hz});
		}

		bool has_next = false;
		Config next{};
		mutex_enter_blocking(&config_mutex);
		if(has_requested)
		{
			has_next = true;
			next = requested_config;
		}
		mutex_exit(&config_mutex);

		if(has_next)
		{
			failure.store(apply(next) ? nullptr : "Display or CBOR scene initialization failed");
			mutex_enter_blocking(&config_mutex);
			has_requested = false;
			mutex_exit(&config_mutex);
		}

		if(display)
		{
			const bool clock_scene = rendering.scene == neon_clock;
			const auto started = clock_scene ? time_us_32() : 0;
			scenes::tick();
			lv_timer_handler();
			if(clock_scene) neon::after_poll(time_us_32() - started);
		}
	}
}
