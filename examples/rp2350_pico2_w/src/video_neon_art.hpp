// SPDX-License-Identifier: MIT
#pragma once

#include <array>
#include <cstdint>

namespace rp_demo::neon::art
{
	inline constexpr unsigned width = 32, height = 56;

	namespace detail
	{
		constexpr int subpixel = 16;
		constexpr int clamp(int value, int low, int high)
		{
			return value < low ? low : value > high ? high : value;
		}
		constexpr int abs(int value) { return value < 0 ? -value : value; }
		constexpr int peak(int value, int center, int radius)
		{
			const int remaining = radius - abs(value - center);
			return remaining > 0 ? remaining : 0;
		}

		struct Point { int x, y; };
		struct Curve { Point start, c1, c2, end; };
		constexpr Curve line(Point from, Point to) { return {from, from, to, to}; }
		using Mask = std::array<std::uint8_t, width * height / 2>;

		constexpr unsigned read(const Mask &mask, unsigned x, unsigned y)
		{
			return (mask[(y * width + x) / 2] >> (4 * (x & 1))) & 15;
		}

		constexpr void stroke(Mask &mask, Point a, Point b, int radius)
		{
			const int left = clamp(((a.x < b.x ? a.x : b.x) - radius) / subpixel, 0, width - 1);
			const int right = clamp(((a.x > b.x ? a.x : b.x) + radius) / subpixel, 0, width - 1);
			const int top = clamp(((a.y < b.y ? a.y : b.y) - radius) / subpixel, 0, height - 1);
			const int bottom = clamp(((a.y > b.y ? a.y : b.y) + radius) / subpixel, 0, height - 1);
			const int dx = b.x - a.x, dy = b.y - a.y, length = dx * dx + dy * dy;
			for(int y = top; y <= bottom; ++y)
				for(int x = left; x <= right; ++x)
				{
					const int ox = x * subpixel + subpixel / 2 - a.x;
					const int oy = y * subpixel + subpixel / 2 - a.y;
					const int along = length ? clamp((ox * dx + oy * dy) * 256 / length, 0, 256) : 0;
					const int rx = ox - dx * along / 256, ry = oy - dy * along / 256;
					const int d2 = rx * rx + ry * ry;
					const int r2 = radius * radius;
					// Narrow wire with a soft shoulder and a dim, wider gas halo.
					const unsigned value = d2 >= r2 ? 0 : d2 < r2 / 13 ?
						15 - 5 * d2 / (r2 / 13) : 10 * (r2 - d2) * (r2 - d2) / (r2 * r2);
					if(value > read(mask, x, y))
					{
						auto &byte = mask[(y * width + x) / 2];
						const unsigned shift = 4 * (x & 1);
						byte = (byte & ~(15u << shift)) | (value << shift);
					}
				}
		}

		constexpr Point sample(Curve c, int t)
		{
			const int s = 8 - t;
			const auto coord = [=](int a, int b, int c, int d) {
				return (a * s * s * s + b * 3 * s * s * t + c * 3 * s * t * t + d * t * t * t + 32) / 64;
			};
			return {coord(c.start.x,c.c1.x,c.c2.x,c.end.x), coord(c.start.y,c.c1.y,c.c2.y,c.end.y)};
		}

		template <typename... Curves>
		constexpr Mask wire(Curves... curves)
		{
			Mask mask{};
			for(const Curve &curve : {curves...})
			{
				auto previous = sample(curve, 0);
				for(int t = 1; t <= 8; ++t)
				{
					const auto current = sample(curve, t);
					stroke(mask, previous, current, 37);
					previous = current;
				}
			}
			return mask;
		}

		// Cathode centre lines, in half-texel coordinates, designed for the IN-18 proportions.
		inline constexpr auto cathodes = std::array{
			wire(Curve{{32,18},{44,18},{49,32},{49,52}}, Curve{{49,52},{49,71},{44,84},{32,84}},
				Curve{{32,84},{20,84},{15,71},{15,52}}, Curve{{15,52},{15,32},{20,18},{32,18}}),
			wire(Curve{{23,31},{27,29},{31,23},{35,19}}, line({35,19},{35,84})),
			wire(Curve{{15,32},{18,21},{25,18},{33,18}}, Curve{{33,18},{53,18},{52,37},{45,46}},
				Curve{{45,46},{35,60},{20,65},{15,83}}, line({15,83},{50,83})),
			wire(line({16,21},{48,21}), line({48,21},{31,45}),
				Curve{{31,45},{45,44},{51,53},{50,66}}, Curve{{50,66},{50,84},{30,91},{15,76}}),
			wire(line({41,84},{41,18}), line({41,18},{14,63}), line({14,63},{52,63})),
			wire(line({47,21},{19,21}), line({19,21},{16,50}),
				Curve{{16,50},{29,41},{49,42},{49,64}}, Curve{{49,64},{49,84},{29,90},{15,77}}),
			wire(Curve{{46,22},{36,13},{17,24},{15,53}}, Curve{{15,53},{13,74},{20,84},{31,84}},
				Curve{{31,84},{55,84},{55,42},{33,44}}, Curve{{33,44},{24,44},{19,51},{15,57}}),
			wire(line({14,21},{50,21}), Curve{{50,21},{38,39},{32,63},{28,84}}),
			wire(Curve{{32,49},{14,40},{12,19},{32,18}}, Curve{{32,18},{52,19},{50,40},{32,49}},
				Curve{{32,49},{9,61},{10,83},{32,84}}, Curve{{32,84},{55,83},{55,61},{32,49}}),
			wire(Curve{{18,80},{29,90},{48,79},{50,50}}, Curve{{50,50},{52,29},{45,18},{34,18}},
				Curve{{34,18},{9,18},{11,59},{32,58}}, Curve{{32,58},{41,58},{47,51},{50,44}})
		};

		constexpr Mask build_mesh()
		{
			Mask mask{};
			constexpr Point v[]{{-45,0},{-23,-37},{23,-37},{45,0},{23,37},{-23,37}};
			for(int col = 0; col < 8; ++col)
				for(int row = 1; row < 10; ++row)
				{
					const Point center{col * 68 + 6, row * 74 + (col & 1) * 37};
					for(unsigned i = 0; i < 6; ++i)
					{
						const auto a = v[i], b = v[(i + 1) % 6];
						stroke(mask, {center.x + a.x,center.y + a.y}, {center.x + b.x,center.y + b.y}, 10);
					}
				}
			return mask;
		}

		inline constexpr auto grille = build_mesh();
		constexpr unsigned foreground_mesh(unsigned x, unsigned y)
		{
			return x >= 5 && x <= 26 && y >= 7 && y <= 43 ? read(grille,x,y) * 10 : 0;
		}

		constexpr unsigned rgb565(int red, int green, int blue)
		{
			return (unsigned(clamp(red,0,255)) >> 3) << 11 |
				(unsigned(clamp(green,0,255)) >> 2) << 5 | (unsigned(clamp(blue,0,255)) >> 3);
		}

		constexpr unsigned material(unsigned column, unsigned row)
		{
			constexpr int dome[]{11,8,6,5,4,3,2,2,1,1};
			const int x = column, y = row;
			const int edge = y < 10 ? dome[y] : y < 44 ? 1 : y < 47 ? 2 : 3;
			const int left = x - edge, right = int(width) - 1 - x - edge;
			if(y >= 50)
			{
				// Fan the outer leads slightly to follow the glass pinch seal.
				const int pin = (x + (x < 16 ? y - 50 : 50 - y) / 3) % 4;
				const int end = x < 8 || x > 23 ? 54 : 56;
				if(x < 5 || x > 26 || y >= end || pin >= 2) return 0;
				const int shine = (56 - y) * 4 + (pin == 0 ? 63 : 19);
				return rgb565(shine,shine * 9 / 10,shine * 4 / 5);
			}
			if(left < 0 || right < 0) return 0;
			if(y >= 44)
			{
				const int turn = 12 - abs(x - 15) / 2;
				const int seam = peak(y,45,2) * (turn + 7);
				const int metal = seam + (y == 48 ? 34 : 18) + peak(x,8,5) * 6;
				return rgb565(metal + (y >= 47 ? 16 : 0),metal * 9 / 10,metal * 3 / 4);
			}
			const int annealed_glass = 8 + peak(x,11,12) / 2 + peak(y,16,18) / 3;
			const int anode = foreground_mesh(x,y) / 8;
			const int back_electrode = x == 6 || x == 24 ? peak(y,26,19) / 2 : 0;
			const int cap_light = peak(y,2,3) * (3 + peak(x,15,11));
			const int edge_left = peak(left,1,3) * (5 + peak(y,18,18) / 2);
			const int edge_right = peak(right,1,2) * (7 + peak(y,32,14) / 2);
			const int diffuse = peak(left,5,4) * peak(y,13,16) / 5;
			const int reflection = cap_light + edge_left + edge_right + diffuse;
			const int shell = annealed_glass + anode + back_electrode;
			return rgb565(shell + reflection * 9 / 10, shell + reflection, shell + 5 + reflection * 11 / 10);
		}

		constexpr auto build_glass()
		{
			std::array<std::uint16_t,width * height> result{};
			for(unsigned y = 0; y < height; ++y)
				for(unsigned x = 0; x < width; ++x)
					result[y * width + x] = material(x,y);
			return result;
		}

		inline constexpr auto tube = build_glass();
	}

	// Coordinates are local to the 32 x 56 tube texture, digit is in [0, 9].
	// All three lookup tables are immutable and stay in flash.
	inline unsigned cathode(unsigned digit, unsigned x, unsigned y)
	{
		return detail::read(detail::cathodes[digit],x,y) * 17;
	}

	inline unsigned glass(unsigned x, unsigned y)
	{
		const unsigned value = detail::tube[y * width + x];
		const unsigned red = (value >> 11) & 31, green = (value >> 5) & 63, blue = value & 31;
		return ((red << 3 | red >> 2) << 16) | ((green << 2 | green >> 4) << 8) | (blue << 3 | blue >> 2);
	}

	inline unsigned mesh(unsigned x, unsigned y) { return detail::foreground_mesh(x,y); }
}
