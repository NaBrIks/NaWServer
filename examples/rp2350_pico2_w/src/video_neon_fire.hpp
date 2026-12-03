// SPDX-License-Identifier: MIT
#pragma once

#include "video_neon_art.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>

namespace rp_demo::neon::fire
{
	inline constexpr int side_pad = 2, top_pad = 20;
	inline constexpr int width = art::width / 2 + 2 * side_pad;
	inline constexpr int height = art::height / 2 + top_pad;
	using Field = std::uint8_t[height][width];

	inline constexpr auto palette = [] {
		constexpr unsigned colors[]{0x000000, 0x380803, 0x8b1b06, 0xd4460b, 0xf97b17,
			0xffa62a, 0xffcc54, 0xffe595, 0xffffd3};
		std::array<unsigned, 256> result{};
		for(unsigned i = 0; i < result.size(); ++i)
		{
			const auto low = colors[i / 32], high = colors[i / 32 + 1], weight = i % 32;
			for(unsigned shift : {0u, 8u, 16u})
				result[i] |= (((low >> shift & 255) * (32 - weight) +
					(high >> shift & 255) * weight) >> 5) << shift;
		}
		return result;
	}();

	inline unsigned electrode(unsigned digit, unsigned x, unsigned y)
	{
		return std::max({art::cathode(digit, x, y), art::cathode(digit, x + 1, y),
			art::cathode(digit, x, y + 1), art::cathode(digit, x + 1, y + 1)});
	}

	inline int wind_at(int rise, unsigned frame, unsigned tube)
	{
		const int drift = lv_trigo_sin((frame * 11 + tube * 57 + rise * 10) % 360);
		const int eddy = lv_trigo_sin((frame * 19 + tube * 103 + rise * 23) % 360);
		return drift / 4096 + eddy / 8192;
	}

	inline void advance(Field &field, unsigned digit, unsigned power, unsigned frame, unsigned tube)
	{
		const unsigned fuel = (power * (350 + power)) / 100;
		const unsigned cooling = 2 + (100 - power) / 8;
		// Upward transport uses the untouched previous values one and two rows below.
		// The lit cathode supplies heat along the entire wire on every step.
		for(int y = 0; y < height - 1; ++y)
		{
			const auto *below = field[y + 1];
			const auto *deep = field[std::min(y + 2, height - 1)];
			const int row_wind = wind_at(height - y, frame, tube);
			const unsigned eddy_phase = frame * 3 + y * 5 + tube * 13;
			std::uint32_t noise = 0x9e3779b9u + frame * 83492791u + tube * 2654435761u + y * 73856093u;
			for(int x = 1; x < width - 1; ++x)
			{
				noise ^= noise << 13;
				noise ^= noise >> 17;
				noise ^= noise << 5;
				const unsigned eddy = (eddy_phase + x * 5) & 31u;
				const int curl = int(16u - (eddy < 16 ? 16u - eddy : eddy - 16u)) - 8;
				const int wind = row_wind + curl / 2;
				const int direction = wind < 0 ? -1 : 1;
				const unsigned drift = wind < 0 ? -wind : wind;
				const unsigned center = below[x];
				const unsigned shifted = (center * (16 - drift) + below[x + direction] * drift) >> 4;
				const unsigned blur = (below[x - 1] + center * 2 + below[x + 1]) >> 2;
				const unsigned warm = (shifted * 11 + blur * 3 + deep[x] * 2) >> 4;
				const unsigned loss = cooling + (noise & 3u) + (warm >> 6);
				unsigned heat = warm - std::min(warm, loss);
				if(y >= top_pad && x >= side_pad && x < width - side_pad)
				{
					const unsigned wire = electrode(digit, 2 * (x - side_pad), 2 * (y - top_pad));
					const unsigned emitter = wire - std::min(wire, 48u);
					const unsigned pulse = 144 + ((noise >> 7) & 63u);
					heat = std::max(heat, std::min(255u, (emitter * fuel * pulse) >> 16));
				}
				field[y][x] = heat;
			}
		}
	}
}
