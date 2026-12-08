// SPDX-License-Identifier: MIT
#include "video.hpp"
#include "video_cube.hpp"
#include "video_clock.hpp"
#include "video_terrain.hpp"
#include "video_terrain_gneon.hpp"
#include "video_neon.hpp"
#include "demo_cbor.hpp"
#include "pico/time.h"
#include <NaWServer/request.h>
#include <FreeRTOS.h>
#include <task.h>
#include <malloc.h>
#include <unistd.h>

extern "C" char __HeapLimit, __end__;

namespace rp_demo::video
{
	using namespace NaWServer;

	HeapMemory heap_memory()
	{
		const auto heap = mallinfo();
		const auto heap_end = reinterpret_cast<std::uintptr_t>(&__HeapLimit);
		const auto heap_break = reinterpret_cast<std::uintptr_t>(sbrk(0));
		const auto uncommitted = heap_break <= heap_end ? heap_end - heap_break : 0;
		return {unsigned(heap_end - reinterpret_cast<std::uintptr_t>(&__end__)), unsigned(heap.uordblks),
			unsigned(heap.fordblks + uncommitted), unsigned(uncommitted)};
	}

	void writeStatus(CborWriter &writer)
	{
		const auto c = active();
		const auto heap = heap_memory();
		const auto clock_style = neon::style();
		writer.map(48);
		writer.put("neon_updates", neon::updates());
		writer.put("neon_color", clock_style.color);
		writer.put("neon_flame", clock_style.flame);
		writer.put("ntp_epoch", video_clock::utc_seconds());
		writer.put("ntp_utc_offset_min", video_clock::utc_offset_minutes);
		writer.put("allow_crop", c.allow_crop);
		writer.put("scene_width_limit", scene_width_limit);
		writer.put("scene_height_limit", scene_height_limit);
		writer.put("terrain_gneon_min_clearance", terrain_gneon::minimum_clearance());
		writer.put("terrain_gneon_frames", terrain_gneon::frames());
		writer.put("terrain_gneon_fps_x10", terrain_gneon::fps_tenths());
		writer.put("terrain_min_clearance", terrain::minimum_clearance());
		writer.put("terrain_frames", terrain::frames());
		writer.put("terrain_fps_x10", terrain::fps_tenths());
		writer.put("cube_wire", c.cube_wire); writer.put("cube_frames", cube::frames());
		writer.put("cube_fps_x10", cube::fps_tenths());
		writer.put("width", c.width); writer.put("height", c.height);
		writer.put("format", c.format); writer.put("mode", c.mode); writer.put("scene", c.scene);
		writer.put("refresh_hz", c.refresh_hz); writer.put("min_refresh_hz", min_refresh_hz);
		const auto *timing = timing_for(c.refresh_hz);
		writer.put("scanout_millihz", timing ? 1000ull * pixel_hz /
			(horizontal_total(*timing, c.refresh_hz) * timing->v_total()) : 0);
		writer.put("scanout_width", timing ? timing->width : 0);
		writer.put("scanout_height", timing ? timing->height : 0);
		writer.value("timings"); writer.array(sizeof(timings) / sizeof(timings[0]));
		for(const auto &t : timings)
		{
			writer.array(3); writer.value(t.width); writer.value(t.height); writer.value(max_refresh(t));
		}
		writer.put("ready", ready()); writer.put("pending", pending()); writer.put("error", error() ? error() : "");
		writer.put("frames", frames()); writer.put("sample_us", time_us_64());
		writer.put("video_bytes", ready() ? required(c) : 0);
		writer.put("arena_bytes", arena_bytes); writer.put("rtos_free", xPortGetFreeHeapSize());
		writer.put("rtos_min", xPortGetMinimumEverFreeHeapSize());
		writer.put("libc_capacity", heap.capacity);
		writer.put("libc_used", heap.used); writer.put("libc_free", heap.free);
		writer.put("libc_uncommitted", heap.uncommitted);
		writer.put("sram_bytes", 520u * 1024); writer.put("rtos_capacity", configTOTAL_HEAP_SIZE);
		writer.put("dma_bytes", dma_bytes()); writer.put("swaps", swaps());
		writer.put("max_handoff_us", max_handoff_us()); writer.put("missed_handoffs", missed_handoffs());
		writer.put("transition_blank_frames", transition_blank_frames());
	}

	SendResult status(Response &response)
	{
		std::uint8_t bytes[896];
		CborWriter writer(bytes, sizeof bytes);
		writeStatus(writer);
		return response.send(200, "application/cbor", writer.view());
	}

	SendResult configure_neon(Request &req, Response &response)
	{
		CborFields fields;
		if(!fields.parse(req.body())) return response.text(400, "Invalid CBOR");
		const auto color = fields.integer("color", -1);
		const auto flame = fields.integer("flame", -1);
		if(color < 0 || color > 0xffffff || flame < 0 || flame > 100)
			return response.text(422, "Clock color or flame intensity is out of range");
		const neon::Style requested_style{std::uint32_t(color), unsigned(flame)};
		neon::set_style(requested_style);
		std::uint8_t bytes[32];
		CborWriter writer(bytes, sizeof bytes);
		writer.map(2);
		writer.put("color", requested_style.color);
		writer.put("flame", requested_style.flame);
		return response.send(200, "application/cbor", writer.view());
	}

	SendResult configure(Request &req, Response &response)
	{
		CborFields fields;
		if(!fields.parse(req.body())) return response.text(400, "Invalid CBOR");
		Config c{unsigned(fields.integer("width", 0)), unsigned(fields.integer("height", 0)),
			unsigned(fields.integer("format", -1)), unsigned(fields.integer("mode", -1)),
			unsigned(fields.integer("scene", -1)), unsigned(fields.integer("refresh_hz", 0)),
			fields.boolean("cube_wire", active().cube_wire), fields.boolean("allow_crop", false)};
		if(required(c) > arena_bytes) return response.text(422, "Refresh, size or buffer mode exceeds the scanout or memory limits");
		if(!request(c)) return response.text(409, "A display change is pending");
		return response.text(202, "Queued");
	}
}
