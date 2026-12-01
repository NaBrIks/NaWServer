// SPDX-License-Identifier: MIT
#include "video.hpp"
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

	void writeStatus(CborWriter &writer)
	{
		const auto c = active();
		const auto heap = mallinfo();
		const auto heap_end = reinterpret_cast<std::uintptr_t>(&__HeapLimit);
		const auto heap_break = reinterpret_cast<std::uintptr_t>(sbrk(0));
		const auto uncommitted = heap_break <= heap_end ? heap_end - heap_break : 0;
		writer.map(31);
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
		writer.put("libc_capacity", heap_end - reinterpret_cast<std::uintptr_t>(&__end__));
		writer.put("libc_used", heap.uordblks); writer.put("libc_free", heap.fordblks + uncommitted);
		writer.put("libc_uncommitted", uncommitted);
		writer.put("sram_bytes", 520u * 1024); writer.put("rtos_capacity", configTOTAL_HEAP_SIZE);
		writer.put("dma_bytes", dma_bytes()); writer.put("swaps", swaps());
		writer.put("max_handoff_us", max_handoff_us()); writer.put("missed_handoffs", missed_handoffs());
		writer.put("transition_blank_frames", transition_blank_frames());
	}

	SendResult status(Response &response)
	{
		std::uint8_t bytes[640];
		CborWriter writer(bytes, sizeof bytes);
		writeStatus(writer);
		return response.send(200, "application/cbor", writer.view());
	}

	SendResult configure(Request &req, Response &response)
	{
		CborFields fields;
		if(!fields.parse(req.body())) return response.text(400, "Invalid CBOR");
		Config c{unsigned(fields.integer("width", 0)), unsigned(fields.integer("height", 0)),
			unsigned(fields.integer("format", -1)), unsigned(fields.integer("mode", -1)),
			unsigned(fields.integer("scene", -1)), unsigned(fields.integer("refresh_hz", 0))};
		if(required(c) > arena_bytes) return response.text(422, "Refresh, size or buffer mode exceeds the scanout or memory limits");
		if(!request(c)) return response.text(409, "A display change is pending");
		return response.text(202, "Queued");
	}
}
