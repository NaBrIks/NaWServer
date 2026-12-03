// SPDX-License-Identifier: MIT
#include "video_terrain.hpp"
#include "video_clock.hpp"
#include "video_frame_meter.hpp"
#include "showcase_api.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <iterator>
#include <limits>

namespace rp_demo::terrain
{
	namespace
	{
		constexpr int columns = 33, x_spacing = 100, z_spacing = 144, world_rows = 48, eye = 232;
		constexpr int fog_start = 950, fog_end = 2440;
		constexpr int detail_start = 790, detail_end = 1330;
		constexpr int max_rows = fog_end / z_spacing + 3, water_level = 41;
		constexpr int ridge_profile[]{15,27,18,24,13,6,14,12,29,18,34,21,12};
		constexpr unsigned bayer[4][4]{{0,8,2,10},{12,4,14,6},{3,11,1,9},{15,7,13,5}};
		struct Vertex { int x; std::int16_t y, height, world_x, z; };
		Vertex mesh[max_rows][columns], silhouette[std::size(ridge_profile)];
		int depth[max_rows], row_count, world_row, focal, middle;
		lv_obj_t *view, *label, *cpu_label;
		lv_area_t bounds;
		int horizon;
		unsigned started, updated;
		video::FrameMeter meter;
		bool redraw, touched;
		std::atomic<std::uint32_t> count{0};
		std::atomic<unsigned> rate{0}, min_clearance{0};

		struct Peak { int x, z, height, width, length; };
		constexpr Peak peaks[]{
			{-510,  820, 605, 476, 720}, { 785, 1030, 511, 520, 690},
			{ 430, 1860, 767, 420, 830}, {-925, 1930, 800, 540, 895},
			{-430, 2810, 676, 420, 770}, { 870, 3130, 610, 610, 710},
			{ 574, 4040, 726, 560, 950}, {-750, 4180, 513, 520, 680},
			{-444, 5270, 778, 430, 965}, { 721, 5790, 610, 520, 780},
			{-835, 6340, 568, 490, 605}, { 425, 6680, 573, 420, 610}
		};
		struct Basin { int x, z, width, length; };
		constexpr Basin basins[]{{26, 580, 300, 500}, {-40, 2630, 260, 515}, {46, 4700, 330, 560}, {-76, 6330, 270, 360}};

		constexpr int magnitude(int n) { return n < 0 ? -n : n; }

		constexpr int wrapped_delta(int z, int center)
		{
			constexpr int period = world_rows * z_spacing;
			int dz = z - center;
			if(dz < -period / 2) dz += period;
			if(dz > period / 2) dz -= period;
			return dz;
		}

		constexpr int world_x(int row, int col)
		{
			const int aligned = (col - columns / 2) * x_spacing;
			return aligned + ((col & 1) ? (row * 37 + col * 23 + row * col * 3) % 73 - 36 : 0);
		}

		constexpr int elliptical_falloff(int x, int z)
		{
			return std::max(x,z) + std::min(x,z) / 3;
		}

		// Static world positions and heights keep peaks and lake banks in place.
		constexpr auto make_world()
		{
			std::array<std::array<std::uint16_t, columns>, world_rows> world{};
			for(int row = 0; row < world_rows; ++row)
				for(int col = 0; col < columns; ++col)
				{
					const int z = row * z_spacing, x = world_x(row,col);
					int height = 58 + std::clamp((magnitude(x) - 144) / 10, 0, 65);
					for(const auto &peak : peaks)
					{
						const int dz = wrapped_delta(z, peak.z);
						const int along = magnitude(dz) * 256 / peak.length;
						const int across = magnitude(x - peak.x + dz / 8) * 256 / peak.width;
						height = std::max(height, peak.height * (256 - elliptical_falloff(across,along)) / 256);
					}
					if(height > 88) height += (row * 31 + col * 43 + row * col * 7) % 49 - 24;
					for(const auto &basin : basins)
					{
						const int dz = wrapped_delta(z, basin.z);
						const int along = magnitude(dz) * 256 / basin.length;
						const int across = magnitude(x - basin.x + dz / 7) * 256 / basin.width;
						const int radius = elliptical_falloff(across,along);
						if(radius >= 320) continue;
						const int bank = std::max(0, radius - 198);
						height = std::min(height, 9 + radius * 40 / 256 + bank * bank / 19);
					}
					world[row][col] = std::uint16_t(height);
				}
			return world;
		}
		constexpr auto world = make_world();
		constexpr bool safe_route()
		{
			for(const auto &row : world)
				if(eye - row[columns / 2] < 112) return false;
			return true;
		}
		static_assert(safe_route(), "The flight route must retain vertical clearance");

		Vertex screen_vertex(int x, int z, int height)
		{
			return {middle + x * focal / z, std::int16_t(horizon + (eye - std::max(water_level, height)) * focal / z),
				std::int16_t(height), std::int16_t(x), std::int16_t(z)};
		}

		void project(unsigned elapsed)
		{
			const int width = lv_area_get_width(&bounds), height = lv_area_get_height(&bounds);
			focal = width * 4 / 5;
			const int near_plane = std::max(16, (focal + 25) / 26);
			middle = bounds.x1 + width / 2;
			const int travel = (elapsed / 6) % (world_rows * z_spacing);
			horizon = bounds.y1 + height * 43 / 100;


			const auto ground_between_rows = [](int z, int col) {
				const int row = z / z_spacing, blend = z % z_spacing;
				const int a = world[row % world_rows][col], b = world[(row + 1) % world_rows][col];
				return a + (b - a) * blend / z_spacing;
			};
			const unsigned clearance = eye - std::max(water_level, ground_between_rows(travel, columns / 2));
			min_clearance.store(std::min(min_clearance.load(std::memory_order_relaxed), clearance),
				std::memory_order_relaxed);

			const int first = (travel + near_plane) / z_spacing + 1;
			const int last = (travel + fog_end) / z_spacing + 1;
			world_row = first - 1;
			row_count = last - first + 2;
			for(int row = 0; row < row_count; ++row)
			{
				const int index = (world_row + row) % world_rows;
				const int z = row ? (world_row + row) * z_spacing - travel : near_plane;
				depth[row] = z;
				const auto height_at = [&](int col) -> int {
					return row ? world[index][col] : ground_between_rows(travel + near_plane, col);
				};
				for(int col = 0; col < columns; col += z >= detail_end ? 2 : 1)
				{
					int h = height_at(col), x = world_x(index,col);
					if(!row)
						x += (world_x((index + 1) % world_rows,col) - x) * ((travel + near_plane) % z_spacing) / z_spacing;
					if((col & 1) && z > detail_start)
					{
						const int left = height_at(col - 1);
						const int edge_height = left + (height_at(col + 1) - left) *
							(x - world_x(index,col - 1)) / (2 * x_spacing);
						h += (edge_height - h) * (z - detail_start) / (detail_end - detail_start);
					}
					mesh[row][col] = screen_vertex(x,z,h);
				}
			}
			for(unsigned i = 0; i < std::size(silhouette); ++i)
				silhouette[i] = {bounds.x1 + int(i) * (width - 1) / int(std::size(silhouette) - 1),
					std::int16_t(horizon - ridge_profile[i] * height / 300),0,0,0};
		}
		unsigned mix(unsigned a, unsigned b, unsigned weight)
		{
			const auto channel = [=](unsigned shift) {
				return (((a >> shift) & 255) * (256 - weight) + ((b >> shift) & 255) * weight) >> 8;
			};
			return (channel(16) << 16) | (channel(8) << 8) | channel(0);
		}

		struct SkyLight
		{
			unsigned high, low, haze, water, shadow;
			unsigned strength, high_luma, low_luma, haze_luma;
		};

		SkyLight sky;
		bool moon;
		int body_x, body_y, body_radius;

		constexpr unsigned hour = 3600, sunrise = 6 * hour, daylight = 8 * hour;
		constexpr unsigned dusk = 18 * hour, sunset = 20 * hour;

		SkyLight light_between(const SkyLight &a, const SkyLight &b, unsigned elapsed)
		{
			const unsigned weight = elapsed * 256 / hour;
			const auto blend = [weight](unsigned l, unsigned r) { return (l * (256 - weight) + r * weight) / 256; };
			return {mix(a.high,b.high,weight), mix(a.low,b.low,weight), mix(a.haze,b.haze,weight),
				mix(a.water,b.water,weight), mix(a.shadow,b.shadow,weight),
				blend(a.strength,b.strength), blend(a.high_luma,b.high_luma),
				blend(a.low_luma,b.low_luma), blend(a.haze_luma,b.haze_luma)};
		}

		void update_sky()
		{
			static constexpr SkyLight night{0x0b1629,0x253750,0x253244,0x173c50,0x121c2c,84,12,39,44};
			static constexpr SkyLight dawn{0x334978,0xffb887,0x9a8784,0x386b83,0x25273d,175,47,135,77};
			static constexpr SkyLight day{0x3484b6,0xc8e4ee,0x83a2b0,0x348b9f,0x283334,256,120,245,111};
			static constexpr SkyLight evening{0x303d72,0xf69267,0x777386,0x285e75,0x262838,141,44,128,69};
			const auto utc = video_clock::utc_seconds();
			const unsigned local = utc ? video_clock::local_seconds(utc) : 12 * hour;
			moon = local < sunrise || local >= sunset;
			if(moon) sky = night;
			else if(local < sunrise + hour) sky = light_between(night,dawn,local - sunrise);
			else if(local < daylight) sky = light_between(dawn,day,local - sunrise - hour);
			else if(local < dusk) sky = day;
			else if(local < dusk + hour) sky = light_between(day,evening,local - dusk);
			else sky = light_between(evening,night,local - dusk - hour);

			const int width = lv_area_get_width(&bounds), height = lv_area_get_height(&bounds);
			body_radius = std::max(4, std::min(width,height) / (moon ? 19 : 13));
			const unsigned pass = moon ? video_clock::day_seconds - sunset + sunrise : sunset - sunrise;
			const unsigned elapsed = moon ? (local + video_clock::day_seconds - sunset) % video_clock::day_seconds : local - sunrise;
			body_x = bounds.x1 + body_radius + int(elapsed) * (width - 1 - 2 * body_radius) / int(pass);
			const int rise = lv_trigo_sin(elapsed * 180 / pass);
			body_y = horizon + body_radius - rise * (horizon - bounds.y1) / 32767;
		}
		struct Target
		{
			std::uint8_t *data;
			lv_area_t clip;
			unsigned stride, format;
			int x0, y0;

			bool grayscale() const { return format == video::mono || format == video::gray2 || format == video::gray8; }

			void span(int left, int right, int y, unsigned rgb, unsigned luma) const
			{
				left = std::max<int>(left, clip.x1);
				right = std::min<int>(right, clip.x2);
				if(left > right) return;
				auto *row = data + (y - y0) * stride;
				const unsigned first = left - x0, last = right - x0;
				if(format == video::mono)
				{
					unsigned pattern = 0;
					const unsigned level = (luma + 1) / 16;
					for(unsigned bit = 0; bit < 4; ++bit)
						if(level > bayer[y & 3][(x0 + bit) & 3]) pattern |= 0x88u >> bit;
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
				}
				else if(format == video::gray8)
					std::fill_n(row + first, last - first + 1, std::uint8_t(luma));
				else if(format == video::xrgb8888)
					std::fill_n(reinterpret_cast<std::uint32_t *>(row) + first, last - first + 1, 0xff000000u | rgb);
				else
				{
					auto *pixels = reinterpret_cast<std::uint16_t *>(row);
					if(format == video::gray2)
					{
						for(unsigned x = first; x <= last; ++x)
						{
							const unsigned v = std::min(3u, (3 * luma + bayer[y & 3][(x0 + x) & 3] * 16u) / 255u) * 85;
							pixels[x] = ((v >> 3) << 11) | ((v >> 2) << 5) | (v >> 3);
						}
					}
					else
					{
						const auto color = std::uint16_t(((rgb >> 8) & 0xf800) | ((rgb >> 5) & 0x7e0) | ((rgb >> 3) & 31));
						std::fill_n(pixels + first, last - first + 1, color);
					}
				}
			}
		};

		int intersect(Vertex a, Vertex b, int y)
		{
			return a.x + (b.x - a.x) * (y - a.y) / (b.y - a.y);
		}

		void edge(const Target &target, Vertex a, Vertex b, unsigned luma)
		{
			if(a.y > b.y) std::swap(a, b);
			const int top = std::max<int>(target.clip.y1, a.y), bottom = std::min<int>(target.clip.y2, b.y);
			if(top > bottom) return;
			if(a.y == b.y)
			{
				target.span(std::min(a.x,b.x), std::max(a.x,b.x), a.y, 0xffffff, luma);
				return;
			}
			for(int y = top; y <= bottom; ++y)
			{
				const int x = intersect(a, b, y);
				const int nx = y < b.y ? intersect(a, b, y + 1) : x;
				target.span(std::min(x,nx), std::max(x,nx), y, 0xffffff, luma);
			}
		}

		void triangle(const Target &target, Vertex a, Vertex b, Vertex c, unsigned rgb, unsigned luma)
		{
			if(a.y > b.y) std::swap(a,b);
			if(b.y > c.y) std::swap(b,c);
			if(a.y > b.y) std::swap(a,b);
			const int first = std::max<int>(a.y, target.clip.y1), last = std::min<int>(c.y - 1, target.clip.y2);
			for(int y = first; y <= last; ++y)
			{
				const int x1 = intersect(a, c, y);
				const int x2 = y < b.y ? intersect(a, b, y) : intersect(b, c, y);
				target.span(std::min(x1,x2), std::max(x1,x2), y, rgb, luma);
			}
		}


		unsigned surface_color(int height)
		{
			const auto green = mix(0x30783e, 0x1c552e, unsigned(std::clamp((height - 60) * 256 / 135, 0, 256)));
			const auto stone = mix(green, 0x92958e, unsigned(std::clamp((height - 190) * 256 / 125, 0, 256)));
			return mix(stone, 0xf5faf8, unsigned(std::clamp((height - 365) * 256 / 155, 0, 256)));
		}

		Vertex shore(Vertex low, Vertex high)
		{
			const int rise = water_level - low.height, span = high.height - low.height;
			return screen_vertex(low.world_x + (high.world_x - low.world_x) * rise / span,
				low.z + (high.z - low.z) * rise / span, water_level);
		}

		bool facing(Vertex a, Vertex b, Vertex c)
		{
			return (b.x - a.x) * (c.y - a.y) < (b.y - a.y) * (c.x - a.x);
		}

		bool surface(const Target &target, Vertex a, Vertex b, Vertex c, int mixed_height, int light, int fog)
		{
			const unsigned water_luma = ((36 + sky.strength * 52 / 256) * (256 - fog) + sky.haze_luma * fog) / 256;
			const auto draw_water = [&](Vertex p, Vertex q, Vertex r) {
				if(facing(p,q,r)) triangle(target,p,q,r,target.grayscale() ? 0 : mix(sky.water, sky.haze, fog),water_luma);
			};
			const bool wet_a = a.height < water_level, wet_b = b.height < water_level, wet_c = c.height < water_level;
			const int wet = wet_a + wet_b + wet_c;
			if(wet == 3)
			{
				draw_water(a,b,c);
				return false;
			}

			const unsigned rgb = target.grayscale() ? 0 :
				mix(mix(sky.shadow, surface_color(mixed_height),
					unsigned(std::clamp(light, 104, 256)) * sky.strength / 256), sky.haze, fog);
			const unsigned ground_luma = unsigned(std::clamp(45 + mixed_height / 7 + (light - 160) / 4, 30, 230)) *
				(128 + sky.strength / 2) / 256;
			const unsigned luma = (ground_luma * (256 - fog) + sky.haze_luma * fog) / 256;
			const auto draw_land = [&](Vertex p, Vertex q, Vertex r) {
				if(!facing(p,q,r)) return false;
				triangle(target,p,q,r,rgb,luma);
				return true;
			};
			if(!wet) return draw_land(a,b,c);

			// Walk the triangle in its original order. Both surfaces share the
			// same shoreline vertices, projected from world space.
			Vertex land[4], lake[4];
			int lands = 0, waters = 0;
			const Vertex vertices[]{a,b,c};
			for(int i = 0; i < 3; ++i)
			{
				const Vertex p = vertices[i], q = vertices[(i + 1) % 3];
				const bool below = p.height < water_level, next_below = q.height < water_level;
				if(below) lake[waters++] = p;
				else land[lands++] = p;
				if(below != next_below)
				{
					const auto bank = below ? shore(p,q) : shore(q,p);
					land[lands++] = bank;
					lake[waters++] = bank;
				}
			}
			for(int i = 1; i + 1 < lands; ++i) draw_land(land[0],land[i],land[i + 1]);
			for(int i = 1; i + 1 < waters; ++i) draw_water(lake[0],lake[i],lake[i + 1]);
			return false; // Omit lines through water at the shore.
		}

		void ground(const Target &target)
		{
			const bool grid = target.grayscale();
			for(int row = row_count - 2; row >= 0; --row)
			{
				const bool fine_near = depth[row] < detail_end, fine_far = depth[row + 1] < detail_end;
				const int fog = std::clamp((depth[row] - fog_start) * 256 / (fog_end - fog_start), 0, 256);
				if(fog == 256) continue;
				const auto detail = [](int z) {
					return std::clamp((detail_end - z) * 256 / (detail_end - detail_start), 0, 256);
				};
				const int near_detail = detail(depth[row]), far_detail = detail(depth[row + 1]);
				for(int col = 0; col < columns - 1; col += 2)
				{
					const bool alternate = (world_row + row + col / 2) & 1;
					const auto a = mesh[row][col], b = mesh[row][col + 2];
					const auto c = mesh[row + 1][col], d = mesh[row + 1][col + 2];
					const auto m = fine_near ? mesh[row][col + 1] : a;
					const auto n = fine_far ? mesh[row + 1][col + 1] : c;
					if(std::max({a.y,b.y,c.y,d.y,m.y,n.y}) < target.clip.y1 ||
						std::min({a.y,b.y,c.y,d.y,m.y,n.y}) > target.clip.y2 ||
						std::max({a.x,b.x,c.x,d.x}) < target.clip.x1 ||
						std::min({a.x,b.x,c.x,d.x}) > target.clip.x2) continue;

					const auto upper_tip = alternate ? d : c, lower_tip = alternate ? a : b;
					const auto band = [&](Vertex p, Vertex q, Vertex tip, Vertex mid, bool near, bool fine, int blend) {
						const int height = (p.height + q.height + tip.height) / 3;
						const int light = 205 + (p.height - q.height) / 2 + (near ? p.height - tip.height : tip.height - q.height) / 3;
						const auto draw = [&](Vertex l, Vertex r, int detail_light, int material) {
							if(near) return surface(target,l,r,tip,material,detail_light,fog);
							return surface(target,tip,r,l,material,detail_light,fog);
						};
						if(!fine) return draw(p,q,light,height);
						const int lean = int(mid.height) - p.height -
							(int(q.height) - p.height) * (mid.world_x - p.world_x) / (q.world_x - p.world_x);
						const int left_height = (p.height + mid.height + tip.height) / 3;
						const int right_height = (mid.height + q.height + tip.height) / 3;
						const bool left = draw(p,mid,light - lean / 2,height + (left_height - height) * blend / 256);
						const bool right = draw(mid,q,light + lean / 2,height + (right_height - height) * blend / 256);
						if(grid && near && row)
						{
							const unsigned line = sky.haze_luma + (230 - sky.haze_luma) * (256 - fog) * (128 + sky.strength / 2) / 65536;
							if(left)
							{
								edge(target,p,mid,line);
								edge(target,mid,tip,line);
							}
							if(right) edge(target,mid,q,line);
						}
						return left || right;
					};
					const bool land = band(a,b,upper_tip,m,true,fine_near,near_detail);
					band(c,d,lower_tip,n,false,fine_far,far_detail);
					if(grid && row && land)
					{
						const unsigned line = sky.haze_luma + (230 - sky.haze_luma) * (256 - fog) * (128 + sky.strength / 2) / 65536;
						if(a.height >= water_level && c.height >= water_level) edge(target,a,c,line);
						if(!fine_near && a.height >= water_level && b.height >= water_level) edge(target,a,b,line);
					}
				}
			}
		}
		void distant_ridge(const Target &target, int ridge_base)
		{
			for(unsigned i = 1; i < std::size(silhouette); ++i)
			{
				auto a = silhouette[i - 1], b = silhouette[i];
				const int left = a.x, right = b.x;
				if(a.y > b.y) std::swap(a,b);
				for(int y = std::max<int>(target.clip.y1, a.y); y <= std::min<int>(target.clip.y2, ridge_base - 1); ++y)
				{
					if(y >= b.y) target.span(left,right,y,sky.haze,sky.haze_luma);
					else
					{
						const int x = intersect(a,b,y);
						if(a.x == left) target.span(left,x,y,sky.haze,sky.haze_luma);
						else target.span(x,right,y,sky.haze,sky.haze_luma);
					}
				}
			}
		}

		int circle_half_width(int radius, int dy)
		{
			if(std::abs(dy) > radius) return -1;
			int half = radius;
			while(half * half + dy * dy > radius * radius) --half;
			return half;
		}

		void paint_body(const Target &target, int y)
		{
			const int dy = y - body_y;
			const int outer = circle_half_width(body_radius, dy);
			if(outer < 0 || y >= horizon) return;
			const int left = body_x - outer, right = body_x + outer;
			const unsigned color = moon ? 0xe6effa : mix(0xfffcef,0xffdb92,unsigned((dy + body_radius) * 127 / body_radius));
			const int notch = moon ? circle_half_width(body_radius, dy + body_radius / 5) : -1;
			if(notch < 0)
				target.span(left,right,y,color,235);
			else
			{
				const int shadow_x = body_x + (body_radius + 1) / 2;
				target.span(left,std::min(right,shadow_x - notch - 1),y,color,235);
				target.span(std::max(left,shadow_x + notch + 1),right,y,color,235);
			}
		}
		void paint(const Target &target)
		{
			const int sky_height = std::max<int>(1, horizon - bounds.y1);
			const int ridge_base = std::max_element(std::begin(silhouette), std::end(silhouette),
				[](Vertex a, Vertex b) { return a.y < b.y; })->y;
			for(int y = target.clip.y1; y <= target.clip.y2; ++y)
			{
				if(y >= ridge_base)
				{
					target.span(target.clip.x1,target.clip.x2,y,sky.haze,sky.haze_luma);
					continue;
				}
				const unsigned fraction = std::clamp<int>((y - bounds.y1) * 256 / sky_height, 0, 256);
				const unsigned sky_luma = (sky.high_luma * (256 - fraction) + sky.low_luma * fraction) / 256;
				target.span(target.clip.x1,target.clip.x2,y,mix(sky.high,sky.low,fraction),sky_luma);
				paint_body(target,y);
			}
			distant_ridge(target, ridge_base);
			ground(target);
		}
	}

	void bind(lv_obj_t *viewport, lv_obj_t *fps, lv_obj_t *cpu, video::Config config)
	{
		view = viewport;
		label = fps;
		cpu_label = cpu;
		count.store(0, std::memory_order_relaxed);
		rate.store(0, std::memory_order_relaxed);
		touched = false;
		min_clearance.store(view ? std::numeric_limits<unsigned>::max() : 0, std::memory_order_relaxed);
		if(!view) return;
		const int top = config.width < 224 ? 29 : 18;
		lv_obj_set_pos(view, 0, top);
		lv_obj_set_size(view, config.width, config.height - top - 16);
		lv_obj_set_style_text_font(label, &lv_font_montserrat_12, LV_PART_MAIN);
		lv_obj_set_width(label, 53);
		lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
		lv_label_set_text(label, "0.0 FPS");
		if(cpu_label)
		{
			lv_obj_set_style_text_font(cpu_label, &lv_font_montserrat_12, LV_PART_MAIN);
			lv_obj_align(cpu_label, LV_ALIGN_TOP_LEFT, 63, config.width < 224 ? 14 : 2);
			lv_obj_set_width(cpu_label, 62);
			lv_obj_set_style_text_align(cpu_label, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
			lv_label_set_text(cpu_label, "CPU --%");
		}
		lv_obj_update_layout(view);
		lv_obj_get_coords(view, &bounds);
		started = updated = lv_tick_get();
		meter.reset(started);
		project(0);
		update_sky();
		redraw = true;
	}

	void tick()
	{
		if(!view) return;
		const unsigned now = lv_tick_get();
		unsigned fps;
		if(meter.sample(now, frames(), fps))
		{
			rate.store(fps, std::memory_order_relaxed);
			lv_label_set_text_fmt(label, "%u.%u FPS", fps / 10, fps % 10);
			if(cpu_label)
			{
				const auto cores = showcase::corePercent();
				const auto cpu = unsigned((cores[0] + cores[1]) / 2 + 0.5);
				lv_label_set_text_fmt(cpu_label, "CPU %u%%", cpu);
			}
			update_sky();
		}
		if(!redraw && now - updated >= 40)
		{
			updated = now;
			project(now - started);
			redraw = true;
			lv_obj_invalidate(view);
		}
	}

	void overlay(lv_display_t *display, const lv_area_t &area, std::uint8_t *data, video::Config c)
	{
		if(!view || c.scene != video::mountains) return;
		const lv_area_t clip{
			std::max(area.x1,bounds.x1),std::max(area.y1,bounds.y1),
			std::min(area.x2,bounds.x2),std::min(area.y2,bounds.y2)
		};
		if(clip.x1 <= clip.x2 && clip.y1 <= clip.y2)
		{
			const bool partial = c.mode == video::partial;
			const unsigned width = partial ? lv_area_get_width(&area) : c.width;
			const Target target{data + (c.format == video::mono ? video::monochrome_palette : 0), clip,
				lv_draw_buf_width_to_stride(width, lv_display_get_color_format(display)), c.format,
				partial ? area.x1 : 0, partial ? area.y1 : 0};
			paint(target);
			touched = true;
		}
		if(lv_display_flush_is_last(display))
		{
			if(touched && redraw)
			{
				count.fetch_add(1, std::memory_order_relaxed);
				redraw = false;
			}
			touched = false;
		}
	}

	std::uint32_t frames() { return count.load(std::memory_order_relaxed); }
	unsigned fps_tenths() { return rate.load(std::memory_order_relaxed); }
	unsigned minimum_clearance() { return min_clearance.load(std::memory_order_relaxed); }
}
