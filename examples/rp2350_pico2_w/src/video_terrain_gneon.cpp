// SPDX-License-Identifier: MIT

#include "video_terrain_gneon.hpp"
#include "showcase_api.hpp"
#include "video_clock.hpp"
#include "video_frame_meter.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace rp_demo::terrain_gneon
{

	namespace
	{

		inline constexpr unsigned kMapW = 64;
		inline constexpr unsigned kMapZ = 128;
		inline constexpr unsigned kMapWMask = kMapW - 1;
		inline constexpr unsigned kMapZMask = kMapZ - 1;

		inline constexpr float kHeightScale = 256.0f;
		inline constexpr std::uint16_t kLakeLevelQ = 224;
		inline constexpr float kLakeLevel = static_cast<float>(kLakeLevelQ) / kHeightScale;
		inline constexpr std::uint16_t kCamYQ = 922;
		inline constexpr float kCamY = static_cast<float>(kCamYQ) / kHeightScale;
		inline constexpr std::uint16_t kMinClearanceQ = 307;
		inline constexpr float kCorridorMaxHeight = static_cast<float>(kCamYQ - kMinClearanceQ) / kHeightScale;

		inline constexpr float kCamX = 32.0f;
		inline constexpr std::uint32_t kLoopMs = 32000u;
		inline constexpr float kZNear = 0.45f;
		inline constexpr float kZMorphStart = 6.0f;
		inline constexpr float kZMorphEnd = 10.0f;
		inline constexpr float kZFogStart = 15.0f;
		inline constexpr float kZFar = 38.0f;
		inline constexpr float kProjWidthRatio = 0.72f;
		inline constexpr float kHalfTanX = 0.65f;

		inline constexpr unsigned kMaxRowCols = 32;
		inline constexpr unsigned kMaxTris = 736;
		inline constexpr unsigned kHorizonSamples = 64;
		inline constexpr unsigned kStarCount = 24;

		inline constexpr std::uint16_t kGray2Shades[4] = {0x0000u, 0x52aau, 0xad55u, 0xffffu};

		inline constexpr std::uint8_t kBayer4[4][4] = {
			{0, 8, 2, 10},
			{12, 4, 14, 6},
			{3, 11, 1, 9},
			{15, 7, 13, 5}
		};

		inline constexpr std::uint32_t kDefaultDaySeconds = 10u * 3600u + 30u * 60u;
		inline constexpr std::uint32_t kFrameIntervalMs = 34u;
		inline constexpr std::uint32_t kMinIdleGapMs = 6u;
		inline constexpr std::uint32_t kCpuIntervalMs = 500u;

		struct Rgb
		{
			std::uint8_t r;
			std::uint8_t g;
			std::uint8_t b;
		};

		struct Vec3
		{
			float x;
			float y;
			float z;
		};

		struct WorldVertex
		{
			float x;
			float y;
			float z;
			float raw_h;
		};

		struct DrawTri
		{
			std::int16_t x0;
			std::int16_t y0;
			std::int16_t x1;
			std::int16_t y1;
			std::int16_t x2;
			std::int16_t y2;
			std::uint16_t color;
			std::uint8_t luma;
			std::uint8_t edge_mask;
		};

		static_assert(sizeof(DrawTri) == 16, "DrawTri packing unexpected");

		struct Star
		{
			std::uint8_t x_frac;
			std::uint8_t y_frac;
			std::uint8_t luma;
		};

		inline constexpr Star kStars[kStarCount] = {
			{14, 18, 235}, {37, 52, 180}, {63, 25, 250}, {88, 70, 195},
			{112, 14, 220}, {135, 86, 170}, {158, 34, 245}, {179, 62, 185},
			{201, 20, 230}, {224, 92, 190}, {245, 44, 255}, {28, 118, 205},
			{54, 150, 175}, {79, 108, 240}, {104, 172, 190}, {126, 134, 225},
			{149, 188, 170}, {171, 122, 245}, {193, 160, 200}, {215, 142, 230},
			{238, 194, 180}, {46, 208, 215}, {118, 220, 240}, {186, 212, 195}
		};

		struct SkyFrame
		{
			Rgb sky_top;
			Rgb sky_hor;
			Rgb fog_col;
			Rgb sil_col;
			Rgb sun_col;
			Rgb sun_glow;
			Rgb moon_col;
			Vec3 light_dir;
			float ambient;
			float diffuse;
			float night_factor;
			float warm_factor;
			std::int32_t horizon_y;
			std::int32_t sun_x;
			std::int32_t sun_y;
			std::int32_t sun_r;
			bool sun_visible;
			std::int32_t moon_x;
			std::int32_t moon_y;
			std::int32_t moon_r;
			bool moon_visible;
		};

		struct WorldMap
		{
			std::uint16_t h[kMapZ][kMapW];
		};

		constexpr float c_abs(float v)
		{
			return v < 0.0f ? -v : v;
		}

		constexpr float c_clamp(float v, float lo, float hi)
		{
			return v < lo ? lo : (v > hi ? hi : v);
		}

		constexpr float c_lerp(float a, float b, float t)
		{
			return a + (b - a) * t;
		}

		constexpr float c_smoothstep(float e0, float e1, float v)
		{
			const float t = c_clamp((v - e0) / (e1 - e0), 0.0f, 1.0f);
			return t * t * (3.0f - 2.0f * t);
		}

		constexpr float c_sin_turns(float turns)
		{
			float f = turns - static_cast<float>(static_cast<int>(turns));
			if(f < 0.0f)
			{
				f += 1.0f;
			}

			constexpr float kPi = 3.14159265f;
			float x = (f - 0.5f) * 2.0f * kPi;
			if(x > kPi * 0.5f)
			{
				x = kPi - x;
			}
			else if(x < -kPi * 0.5f)
			{
				x = -kPi - x;
			}

			const float x2 = x * x;
			const float s = x * (1.0f - x2 * (1.0f / 6.0f - x2 * (1.0f / 120.0f - x2 * (1.0f / 5040.0f))));
			return -s;
		}

		constexpr float c_cos_turns(float turns)
		{
			return c_sin_turns(turns + 0.25f);
		}

		constexpr std::uint32_t hash2d(int ix, int iz, std::uint32_t seed)
		{
			std::uint32_t h = static_cast<std::uint32_t>(ix) * 374761393u +
				static_cast<std::uint32_t>(iz) * 668265263u + seed * 1442695041u;
			h = (h ^ (h >> 13)) * 1274126177u;
			return h ^ (h >> 16);
		}

		constexpr float hash_unit(int ix, int iz, std::uint32_t seed)
		{
			return static_cast<float>(hash2d(ix, iz, seed) & 0xffffu) * (1.0f / 65535.0f);
		}

		constexpr float periodic_noise(float x, float z, int px, int pz, std::uint32_t seed)
		{
			const int ix0 = static_cast<int>(x >= 0.0f ? x : x - 1.0f);
			const int iz0 = static_cast<int>(z >= 0.0f ? z : z - 1.0f);
			const float fx = x - static_cast<float>(ix0);
			const float fz = z - static_cast<float>(iz0);
			const float u = fx * fx * (3.0f - 2.0f * fx);
			const float v = fz * fz * (3.0f - 2.0f * fz);

			const int x0 = ((ix0 % px) + px) % px;
			const int z0 = ((iz0 % pz) + pz) % pz;
			const int x1 = (x0 + 1) % px;
			const int z1 = (z0 + 1) % pz;

			const float n00 = hash_unit(x0, z0, seed);
			const float n10 = hash_unit(x1, z0, seed);
			const float n01 = hash_unit(x0, z1, seed);
			const float n11 = hash_unit(x1, z1, seed);
			return c_lerp(c_lerp(n00, n10, u), c_lerp(n01, n11, u), v);
		}

		constexpr float periodic_ridged(float x, float z)
		{
			float sum = 0.0f;
			float amp = 0.56f;
			float weight = 1.0f;
			int px = 8;
			int pz = 16;
			float fx = x * (8.0f / static_cast<float>(kMapW));
			float fz = z * (16.0f / static_cast<float>(kMapZ));

			for(unsigned oct = 0; oct < 4; ++oct)
			{
				const float n = periodic_noise(fx, fz, px, pz, 17u + oct * 31u);
				float r = 1.0f - c_abs(n * 2.0f - 1.0f);
				r = r * r * weight;
				weight = c_clamp(r * 1.6f, 0.25f, 1.0f);
				sum += r * amp;
				amp *= 0.48f;
				fx *= 2.0f;
				fz *= 2.0f;
				px *= 2;
				pz *= 2;
			}

			return sum;
		}

		constexpr float periodic_fbm(float x, float z)
		{
			float sum = 0.0f;
			float amp = 0.52f;
			int px = 4;
			int pz = 8;
			float fx = x * (4.0f / static_cast<float>(kMapW));
			float fz = z * (8.0f / static_cast<float>(kMapZ));

			for(unsigned oct = 0; oct < 4; ++oct)
			{
				sum += periodic_noise(fx, fz, px, pz, 91u + oct * 53u) * amp;
				amp *= 0.50f;
				fx *= 2.0f;
				fz *= 2.0f;
				px *= 2;
				pz *= 2;
			}

			return sum;
		}

		constexpr float valley_center_x(float z)
		{
			const float t = z / static_cast<float>(kMapZ);
			return 32.0f + 4.4f * c_sin_turns(t) + 2.2f * c_sin_turns(2.0f * t + 0.17f);
		}

		constexpr WorldMap generate_world_map()
		{
			WorldMap m{};
			for(unsigned iz = 0; iz < kMapZ; ++iz)
			{
				const float z = static_cast<float>(iz);
				const float v_cx = valley_center_x(z);
				const float tz = z / static_cast<float>(kMapZ);
				const float basin_mod = 0.5f + 0.5f * c_sin_turns(3.0f * tz + 0.12f) * 0.72f +
					0.28f * c_cos_turns(5.0f * tz);

				for(unsigned ix = 0; ix < kMapW; ++ix)
				{
					const float x = static_cast<float>(ix);
					float dx = c_abs(x - v_cx);
					if(dx > static_cast<float>(kMapW) * 0.5f)
					{
						dx = static_cast<float>(kMapW) - dx;
					}

					const float fbm = periodic_fbm(x, z);
					const float ridged = periodic_ridged(x, z);

					const float valley_wall = c_smoothstep(2.4f, 15.5f, dx);
					const float outer_range = c_smoothstep(11.0f, 26.0f, dx);

					const float floor_h = 0.28f + 1.05f * basin_mod + 0.65f * fbm;
					const float mountain_h = 2.0f + 5.2f * ridged + 2.6f * fbm + 1.6f * outer_range;

					float h = c_lerp(floor_h, mountain_h, valley_wall);

					// Keep a safe navigable flight corridor centered around kCamX.
					const float cam_dx = c_abs(x - kCamX);
					if(cam_dx <= 3.5f)
					{
						const float cap = kCorridorMaxHeight - 0.12f;
						if(h > cap)
						{
							h = cap;
						}
					}
					else if(cam_dx <= 5.5f)
					{
						const float blend = c_smoothstep(3.5f, 5.5f, cam_dx);
						const float cap = c_lerp(kCorridorMaxHeight - 0.12f, 10.0f, blend);
						if(h > cap)
						{
							h = cap;
						}
					}

					const float hq = c_clamp(h * kHeightScale, 16.0f, 3840.0f);
					m.h[iz][ix] = static_cast<std::uint16_t>(hq + 0.5f);
				}
			}

			return m;
		}

		inline constexpr WorldMap kWorldMap = generate_world_map();

		constexpr std::uint16_t max_corridor_height_q(const WorldMap &m)
		{
			std::uint16_t peak = 0;
			for(unsigned iz = 0; iz < kMapZ; ++iz)
			{
				for(unsigned ix = 29; ix <= 35; ++ix)
				{
					if(m.h[iz][ix] > peak)
					{
						peak = m.h[iz][ix];
					}
				}
			}

			return peak;
		}

		static_assert(
			kCamYQ > max_corridor_height_q(kWorldMap) + kMinClearanceQ,
			"Camera clearance margin violated along route");

		struct State
		{
			lv_obj_t *view = nullptr;
			lv_obj_t *fps_label = nullptr;
			lv_obj_t *cpu_label = nullptr;
			lv_area_t bounds{};
			video::Config cfg{};
			video::FrameMeter meter{};
			SkyFrame sky{};

			// The video task publishes these counters to the HTTP task.
			std::atomic<std::uint32_t> frame_count{0};
			std::atomic<unsigned> last_fps_tenths{0};
			std::atomic<unsigned> min_clearance{0};

			std::uint32_t anim_start_ms = 0;
			std::uint32_t last_draw_ms = 0;
			std::uint32_t last_end_ms = 0;
			std::uint32_t last_cpu_ms = 0;

			float cam_z = 0.0f;
			float proj_scale = 200.0f;
			bool touched_viewport = false;

			char last_fps_text[28]{};
			char last_cpu_text[28]{};

			std::uint16_t tri_count = 0;
			std::int16_t min_sil_y = 0;
			std::int16_t horizon_sil_y[kHorizonSamples + 1]{};
			WorldVertex row_buf[2][kMaxRowCols]{};
			DrawTri tris[kMaxTris]{};
		};

		static State g;

		static_assert(sizeof(State) <= 14u * 1024u, "Static SRAM exceeds 14 KiB budget");

		inline float map_height(int ix, int iz)
		{
			const unsigned ux = static_cast<unsigned>(ix) & kMapWMask;
			const unsigned uz = static_cast<unsigned>(iz) & kMapZMask;
			return static_cast<float>(kWorldMap.h[uz][ux]) * (1.0f / kHeightScale);
		}

		inline std::uint16_t pack_rgb565(int r, int g, int b)
		{
			const unsigned ur = static_cast<unsigned>(r < 0 ? 0 : (r > 255 ? 255 : r));
			const unsigned ug = static_cast<unsigned>(g < 0 ? 0 : (g > 255 ? 255 : g));
			const unsigned ub = static_cast<unsigned>(b < 0 ? 0 : (b > 255 ? 255 : b));
			return static_cast<std::uint16_t>(((ur >> 3) << 11) | ((ug >> 2) << 5) | (ub >> 3));
		}

		inline std::uint8_t rgb_luma(Rgb c)
		{
			const unsigned y = (77u * c.r + 150u * c.g + 29u * c.b) >> 8;
			return static_cast<std::uint8_t>(y > 255u ? 255u : y);
		}

		inline Rgb lerp_rgb(Rgb a, Rgb b, float t)
		{
			const int it = static_cast<int>(c_clamp(t, 0.0f, 1.0f) * 256.0f + 0.5f);
			return {
				static_cast<std::uint8_t>(a.r + (((static_cast<int>(b.r) - a.r) * it) >> 8)),
				static_cast<std::uint8_t>(a.g + (((static_cast<int>(b.g) - a.g) * it) >> 8)),
				static_cast<std::uint8_t>(a.b + (((static_cast<int>(b.b) - a.b) * it) >> 8))
			};
		}

		inline float jitter_offset(int ix, int iz, std::uint32_t seed)
		{
			const int ux = static_cast<int>(static_cast<unsigned>(ix) & kMapWMask);
			const int uz = static_cast<int>(static_cast<unsigned>(iz) & kMapZMask);
			const float u = hash_unit(ux, uz, seed);
			return (u - 0.5f) * 0.62f;
		}

		inline float sample_bilinear_height(float wx, float wz)
		{
			const int ix0 = static_cast<int>(wx >= 0.0f ? wx : wx - 1.0f);
			const int iz0 = static_cast<int>(wz >= 0.0f ? wz : wz - 1.0f);
			const float fx = wx - static_cast<float>(ix0);
			const float fz = wz - static_cast<float>(iz0);
			const float h00 = map_height(ix0, iz0);
			const float h10 = map_height(ix0 + 1, iz0);
			const float h01 = map_height(ix0, iz0 + 1);
			const float h11 = map_height(ix0 + 1, iz0 + 1);
			return c_lerp(c_lerp(h00, h10, fx), c_lerp(h01, h11, fx), fz);
		}

		WorldVertex eval_fine_vertex(int ix, int iz, float cam_z)
		{
			const float z_rel = static_cast<float>(iz) - cam_z;
			const float m = c_clamp((z_rel - kZMorphStart) / (kZMorphEnd - kZMorphStart), 0.0f, 1.0f);
			const bool odd_x = (ix & 1) != 0;
			const bool odd_z = (iz & 1) != 0;

			if(!odd_x && !odd_z)
			{
				const float h = map_height(ix, iz);
				return {static_cast<float>(ix), h, static_cast<float>(iz), h};
			}

			float coarse_h = 0.0f;
			if(odd_x && !odd_z)
			{
				coarse_h = 0.5f * (map_height(ix - 1, iz) + map_height(ix + 1, iz));
			}
			else if(!odd_x && odd_z)
			{
				coarse_h = 0.5f * (map_height(ix, iz - 1) + map_height(ix, iz + 1));
			}
			else
			{
				const int diag = ((ix >> 1) + (iz >> 1)) & 1;
				if(diag == 0)
				{
					coarse_h = 0.5f * (map_height(ix - 1, iz - 1) + map_height(ix + 1, iz + 1));
				}
				else
				{
					coarse_h = 0.5f * (map_height(ix + 1, iz - 1) + map_height(ix - 1, iz + 1));
				}
			}

			const float fine_h = map_height(ix, iz);
			const float h = fine_h + (coarse_h - fine_h) * m;
			const float inv_m = 1.0f - m;
			const float wx = static_cast<float>(ix) + jitter_offset(ix, iz, 313u) * inv_m;
			const float wz = static_cast<float>(iz) + jitter_offset(ix, iz, 757u) * inv_m;
			return {wx, h, wz, h};
		}

		WorldVertex eval_coarse_vertex(int ix, int iz)
		{
			const float h = map_height(ix, iz);
			return {static_cast<float>(ix), h, static_cast<float>(iz), h};
		}

		void update_sky(std::uint32_t local_sec, std::int32_t vw, std::int32_t vh)
		{
			const float hour = static_cast<float>(local_sec) * (1.0f / 3600.0f);

			// Keyframe times in hours: midnight(0), pre-dawn(5.25), sunrise(6.5),
			// day(8.5..17.5), sunset(19.0), night(20.5).
			struct SkyKey
			{
				float hour;
				Rgb top;
				Rgb hor;
				Rgb sil;
				float ambient;
				float diffuse;
				float night;
				float warm;
			};

			static constexpr SkyKey kKeys[7] = {
				{0.0f,  {8, 14, 38},    {20, 32, 68},    {14, 22, 48},   0.18f, 0.36f, 1.0f, 0.0f},
				{5.25f, {14, 22, 54},   {52, 46, 86},    {32, 30, 58},   0.20f, 0.38f, 0.85f, 0.25f},
				{6.5f,  {58, 92, 158},  {240, 152, 108}, {132, 92, 108}, 0.30f, 0.72f, 0.12f, 0.85f},
				{8.5f,  {36, 114, 212}, {172, 216, 245}, {122, 158, 198},0.32f, 0.78f, 0.0f, 0.05f},
				{17.5f, {42, 108, 198}, {182, 208, 232}, {126, 148, 184},0.31f, 0.76f, 0.0f, 0.20f},
				{19.0f, {46, 62, 128},  {246, 134, 82},  {128, 76, 94},  0.26f, 0.66f, 0.20f, 0.90f},
				{20.5f, {10, 16, 44},   {26, 36, 74},    {18, 24, 52},   0.18f, 0.36f, 1.0f, 0.0f}
			};

			unsigned idx = 0;
			while(idx + 1 < 7 && hour >= kKeys[idx + 1].hour)
			{
				++idx;
			}

			SkyKey a = kKeys[idx];
			SkyKey b = (idx + 1 < 7) ? kKeys[idx + 1] : kKeys[0];
			float span = (idx + 1 < 7) ? (b.hour - a.hour) : (24.0f - a.hour);
			if(span < 0.01f)
			{
				span = 1.0f;
			}

			const float t = c_clamp((hour - a.hour) / span, 0.0f, 1.0f);
			const float st = t * t * (3.0f - 2.0f * t);

			g.sky.sky_top = lerp_rgb(a.top, b.top, st);
			g.sky.sky_hor = lerp_rgb(a.hor, b.hor, st);
			g.sky.sil_col = lerp_rgb(a.sil, b.sil, st);
			g.sky.fog_col = g.sky.sil_col;
			g.sky.ambient = c_lerp(a.ambient, b.ambient, st);
			g.sky.diffuse = c_lerp(a.diffuse, b.diffuse, st);
			g.sky.night_factor = c_lerp(a.night, b.night, st);
			g.sky.warm_factor = c_lerp(a.warm, b.warm, st);

			const std::int32_t sky_h = std::max<std::int32_t>(4, (vh * 36 + 50) / 100);
			g.sky.horizon_y = g.bounds.y1 + sky_h;

			// Sun travels left-to-right from 05:45 to 19:15.
			g.sky.sun_visible = (hour >= 5.75f && hour <= 19.25f);
			float light_x = -0.35f;
			if(g.sky.sun_visible)
			{
				const float u = (hour - 5.75f) * (1.0f / 13.5f);
				const float arc = c_sin_turns(u * 0.5f);
				g.sky.sun_x = g.bounds.x1 + static_cast<std::int32_t>((0.08f + 0.84f * u) * static_cast<float>(vw));
				g.sky.sun_y = g.sky.horizon_y - static_cast<std::int32_t>(arc * static_cast<float>(sky_h) * 0.82f);
				g.sky.sun_r = std::max<std::int32_t>(3, sky_h / 10);
				g.sky.sun_col = lerp_rgb({255, 250, 224}, {255, 186, 112}, g.sky.warm_factor);
				g.sky.sun_glow = lerp_rgb({224, 236, 252}, {252, 148, 92}, g.sky.warm_factor);
				light_x = (u - 0.5f) * 1.25f;
			}
			else
			{
				g.sky.sun_r = 0;
			}

			// Moon travels left-to-right from 19:00 to 06:15 across midnight.
			float night_h = -1.0f;
			if(hour >= 19.0f)
			{
				night_h = hour - 19.0f;
			}
			else if(hour <= 6.25f)
			{
				night_h = hour + 5.0f;
			}

			g.sky.moon_visible = (night_h >= 0.0f && night_h <= 11.25f);
			if(g.sky.moon_visible)
			{
				const float u = night_h * (1.0f / 11.25f);
				const float arc = c_sin_turns(u * 0.5f);
				g.sky.moon_x = g.bounds.x1 + static_cast<std::int32_t>((0.08f + 0.84f * u) * static_cast<float>(vw));
				g.sky.moon_y = g.sky.horizon_y - static_cast<std::int32_t>(arc * static_cast<float>(sky_h) * 0.76f);
				g.sky.moon_r = std::max<std::int32_t>(3, sky_h / 12);
				g.sky.moon_col = {232, 238, 252};
				if(!g.sky.sun_visible)
				{
					light_x = (u - 0.5f) * 1.15f;
				}
			}
			else
			{
				g.sky.moon_r = 0;
			}

			const float ly = 0.72f;
			const float lz = -0.38f;
			const float inv_len = 1.0f / std::sqrt(light_x * light_x + ly * ly + lz * lz);
			g.sky.light_dir = {light_x * inv_len, ly * inv_len, lz * inv_len};
		}

		void shade_triangle(
			const Vec3 &p0,
			const Vec3 &p1,
			const Vec3 &p2,
			float h_avg,
			float z_avg,
			bool is_water,
			std::uint16_t &out_color,
			std::uint8_t &out_luma,
			float &out_fog)
		{
			float fog = c_clamp((z_avg - kZFogStart) / (kZFar - kZFogStart), 0.0f, 1.0f);
			fog = fog * fog * (2.0f - fog);
			out_fog = fog;

			Rgb base{};
			if(is_water)
			{
				const Rgb water_day = {26, 98, 152};
				const Rgb water_night = {12, 28, 60};
				Rgb w = lerp_rgb(water_day, water_night, g.sky.night_factor);
				w = lerp_rgb(w, g.sky.sky_hor, 0.22f + 0.25f * g.sky.warm_factor);
				base = w;
			}
			else
			{
				const Vec3 e1 = {p1.x - p0.x, p1.y - p0.y, p1.z - p0.z};
				const Vec3 e2 = {p2.x - p0.x, p2.y - p0.y, p2.z - p0.z};
				const float nx_raw = e2.y * e1.z - e2.z * e1.y;
				const float ny_raw = e2.z * e1.x - e2.x * e1.z;
				const float nz_raw = e2.x * e1.y - e2.y * e1.x;
				const float len2 = nx_raw * nx_raw + ny_raw * ny_raw + nz_raw * nz_raw;
				float nx = 0.0f;
				float ny = 1.0f;
				float nz = 0.0f;
				if(len2 > 1e-8f)
				{
					const float inv_l = 1.0f / std::sqrt(len2);
					nx = nx_raw * inv_l;
					ny = ny_raw * inv_l;
					nz = nz_raw * inv_l;
				}

				const float ndotl = c_clamp(
					nx * g.sky.light_dir.x + ny * g.sky.light_dir.y + nz * g.sky.light_dir.z,
					0.0f,
					1.0f);
				const float lit = c_clamp(g.sky.ambient + g.sky.diffuse * ndotl, 0.0f, 1.12f);

				const Rgb shore_col = {122, 134, 88};
				const Rgb forest_low = {34, 102, 44};
				const Rgb forest_high = {66, 118, 54};
				const Rgb rock_col = {122, 126, 134};
				const Rgb snow_col = {244, 248, 255};

				Rgb mat = rock_col;
				if(h_avg < kLakeLevel + 0.28f)
				{
					const float t = c_clamp((h_avg - kLakeLevel) / 0.28f, 0.0f, 1.0f);
					mat = lerp_rgb(shore_col, forest_low, t);
				}
				else if(h_avg < 3.4f)
				{
					const float t = c_clamp((h_avg - (kLakeLevel + 0.28f)) / 2.2f, 0.0f, 1.0f);
					mat = lerp_rgb(forest_low, forest_high, t);
					if(ny < 0.72f)
					{
						const float cliff_t = c_clamp((0.72f - ny) * 4.5f, 0.0f, 1.0f);
						mat = lerp_rgb(mat, rock_col, cliff_t);
					}
				}
				else if(h_avg < 5.2f)
				{
					const float t = c_clamp((h_avg - 3.4f) / 1.8f, 0.0f, 1.0f);
					mat = lerp_rgb(forest_high, rock_col, t);
					if(ny < 0.78f)
					{
						mat = rock_col;
					}
				}
				else
				{
					const float snow_t = c_clamp((h_avg - 5.2f) / 0.85f, 0.0f, 1.0f);
					const float slope_t = c_clamp((ny - 0.56f) * 3.5f, 0.0f, 1.0f);
					mat = lerp_rgb(rock_col, snow_col, snow_t * slope_t);
				}

				// Apply directional slope lighting plus cool shadow / warm twilight tint.
				const float shadow_cool = (1.0f - ndotl) * (0.14f + 0.22f * g.sky.night_factor);
				const float warm_boost = ndotl * g.sky.warm_factor * 0.28f;
				const float r_f = static_cast<float>(mat.r) * (lit * (1.0f + warm_boost));
				const float g_f = static_cast<float>(mat.g) * (lit * (1.0f + warm_boost * 0.45f));
				const float b_f = static_cast<float>(mat.b) * (lit + shadow_cool * 0.65f);
				base = {
					static_cast<std::uint8_t>(c_clamp(r_f, 0.0f, 255.0f)),
					static_cast<std::uint8_t>(c_clamp(g_f, 0.0f, 255.0f)),
					static_cast<std::uint8_t>(c_clamp(b_f, 0.0f, 255.0f))
				};
			}

			const Rgb final_rgb = lerp_rgb(base, g.sky.fog_col, fog);
			out_color = pack_rgb565(final_rgb.r, final_rgb.g, final_rgb.b);
			out_luma = rgb_luma(final_rgb);
		}

		void push_projected_tri(
			const Vec3 &p0,
			const Vec3 &p1,
			const Vec3 &p2,
			std::uint8_t e01,
			std::uint8_t e12,
			std::uint8_t e20,
			std::uint16_t color,
			std::uint8_t luma,
			float fog,
			bool is_water)
		{
			if(g.tri_count >= kMaxTris)
			{
				return;
			}

			const float cx = static_cast<float>(g.bounds.x1 + g.bounds.x2 + 1) * 0.5f;
			const float cy = static_cast<float>(g.sky.horizon_y);

			auto project_pt = [cx, cy](const Vec3 &p, std::int16_t &sx, std::int16_t &sy)
			{
				const float inv_z = g.proj_scale / p.z;
				const float fx = cx + p.x * inv_z;
				const float fy = cy - p.y * inv_z;
				sx = static_cast<std::int16_t>(c_clamp(fx + (fx >= 0.0f ? 0.5f : -0.5f), -8192.0f, 8191.0f));
				sy = static_cast<std::int16_t>(c_clamp(fy + (fy >= 0.0f ? 0.5f : -0.5f), -4096.0f, 4095.0f));
			};

			std::int16_t x0 = 0;
			std::int16_t y0 = 0;
			std::int16_t x1 = 0;
			std::int16_t y1 = 0;
			std::int16_t x2 = 0;
			std::int16_t y2 = 0;
			project_pt(p0, x0, y0);
			project_pt(p1, x1, y1);
			project_pt(p2, x2, y2);

			const std::int32_t min_x = std::min(x0, std::min(x1, x2));
			const std::int32_t max_x = std::max(x0, std::max(x1, x2));
			const std::int32_t min_y = std::min(y0, std::min(y1, y2));
			const std::int32_t max_y = std::max(y0, std::max(y1, y2));
			if(max_x < g.bounds.x1 || min_x > g.bounds.x2 || max_y < g.bounds.y1 || min_y > g.bounds.y2)
			{
				return;
			}

			// Sort vertices by ascending screen Y while preserving exact per-edge wireframe flags.
			if(y0 > y1)
			{
				std::swap(x0, x1);
				std::swap(y0, y1);
				std::swap(e12, e20);
			}
			if(y1 > y2)
			{
				std::swap(x1, x2);
				std::swap(y1, y2);
				std::swap(e01, e20);
			}
			if(y0 > y1)
			{
				std::swap(x0, x1);
				std::swap(y0, y1);
				std::swap(e12, e20);
			}

			std::uint8_t mask = 0;
			if(fog < 0.72f)
			{
				if(!is_water)
				{
					mask = static_cast<std::uint8_t>((e01 ? 1u : 0u) | (e12 ? 2u : 0u) | (e20 ? 4u : 0u));
				}
				else
				{
					// Draw only shoreline contour edges on flat lakes so water stays glassy.
					mask = static_cast<std::uint8_t>(
						((e01 == 2u) ? 1u : 0u) | ((e12 == 2u) ? 2u : 0u) | ((e20 == 2u) ? 4u : 0u));
				}
			}

			DrawTri &dt = g.tris[g.tri_count++];
			dt.x0 = x0;
			dt.y0 = y0;
			dt.x1 = x1;
			dt.y1 = y1;
			dt.x2 = x2;
			dt.y2 = y2;
			dt.color = color;
			dt.luma = luma;
			dt.edge_mask = mask;
		}

		void emit_near_clipped_tri(
			const Vec3 &p0,
			const Vec3 &p1,
			const Vec3 &p2,
			std::uint8_t e01,
			std::uint8_t e12,
			std::uint8_t e20,
			float h_avg,
			bool is_water)
		{
			const bool in0 = p0.z >= kZNear;
			const bool in1 = p1.z >= kZNear;
			const bool in2 = p2.z >= kZNear;
			const int inside_count = (in0 ? 1 : 0) + (in1 ? 1 : 0) + (in2 ? 1 : 0);
			if(inside_count == 0)
			{
				return;
			}

			// 3D back-face cull before projection so undersides of slopes never enter the frame.
			const Vec3 v1 = {p1.x - p0.x, p1.y - p0.y, p1.z - p0.z};
			const Vec3 v2 = {p2.x - p0.x, p2.y - p0.y, p2.z - p0.z};
			const float nx = v2.y * v1.z - v2.z * v1.y;
			const float ny = v2.z * v1.x - v2.x * v1.z;
			const float nz = v2.x * v1.y - v2.y * v1.x;
			if(nx * p0.x + ny * p0.y + nz * p0.z >= 0.0f)
			{
				return;
			}

			const float z_avg = (p0.z + p1.z + p2.z) * (1.0f / 3.0f);
			std::uint16_t color = 0;
			std::uint8_t luma = 0;
			float fog = 0.0f;
			shade_triangle(p0, p1, p2, h_avg, z_avg, is_water, color, luma, fog);

			if(inside_count == 3)
			{
				push_projected_tri(p0, p1, p2, e01, e12, e20, color, luma, fog, is_water);
				return;
			}

			auto clip_edge = [](const Vec3 &a, const Vec3 &b) -> Vec3
			{
				const float t = (kZNear - a.z) / (b.z - a.z);
				return {
					a.x + (b.x - a.x) * t,
					a.y + (b.y - a.y) * t,
					kZNear
				};
			};

			// Rotate vertices so the single outlier (inside when 1, outside when 2) is at index 0.
			Vec3 a = p0;
			Vec3 b = p1;
			Vec3 c = p2;
			std::uint8_t eab = e01;
			std::uint8_t ebc = e12;
			std::uint8_t eca = e20;
			const bool want_a = (inside_count == 1);
			if(in1 == want_a && in0 != want_a)
			{
				a = p1;
				b = p2;
				c = p0;
				eab = e12;
				ebc = e20;
				eca = e01;
			}
			else if(in2 == want_a && in0 != want_a)
			{
				a = p2;
				b = p0;
				c = p1;
				eab = e20;
				ebc = e01;
				eca = e12;
			}

			const Vec3 q1 = clip_edge(a, b);
			const Vec3 q2 = clip_edge(a, c);
			if(inside_count == 1)
			{
				push_projected_tri(a, q1, q2, eab, 0u, eca, color, luma, fog, is_water);
			}
			else
			{
				push_projected_tri(q1, b, c, eab, ebc, 0u, color, luma, fog, is_water);
				push_projected_tri(q1, c, q2, 0u, eca, 0u, color, luma, fog, is_water);
			}
		}

		void emit_world_tri(
			const WorldVertex &w0,
			const WorldVertex &w1,
			const WorldVertex &w2,
			std::uint8_t e01,
			std::uint8_t e12,
			std::uint8_t e20)
		{
			auto to_cam = [](float wx, float wy, float wz) -> Vec3
			{
				return {wx - kCamX, wy - kCamY, wz - g.cam_z};
			};

			const bool dry0 = w0.raw_h >= kLakeLevel;
			const bool dry1 = w1.raw_h >= kLakeLevel;
			const bool dry2 = w2.raw_h >= kLakeLevel;
			const int dry_count = (dry0 ? 1 : 0) + (dry1 ? 1 : 0) + (dry2 ? 1 : 0);

			if(dry_count == 0)
			{
				const Vec3 c0 = to_cam(w0.x, kLakeLevel, w0.z);
				const Vec3 c1 = to_cam(w1.x, kLakeLevel, w1.z);
				const Vec3 c2 = to_cam(w2.x, kLakeLevel, w2.z);
				emit_near_clipped_tri(c0, c1, c2, e01, e12, e20, kLakeLevel, true);
				return;
			}

			if(dry_count == 3)
			{
				const Vec3 c0 = to_cam(w0.x, w0.raw_h, w0.z);
				const Vec3 c1 = to_cam(w1.x, w1.raw_h, w1.z);
				const Vec3 c2 = to_cam(w2.x, w2.raw_h, w2.z);
				const float h_avg = (w0.raw_h + w1.raw_h + w2.raw_h) * (1.0f / 3.0f);
				emit_near_clipped_tri(c0, c1, c2, e01, e12, e20, h_avg, false);
				return;
			}

			// Split shoreline-crossing triangle along h == kLakeLevel for flat lakes and clean shores.
			WorldVertex a = w0;
			WorldVertex b = w1;
			WorldVertex c = w2;
			std::uint8_t eab = e01;
			std::uint8_t ebc = e12;
			std::uint8_t eca = e20;
			const bool want_a = (dry_count == 1);
			if(dry1 == want_a && dry0 != want_a)
			{
				a = w1;
				b = w2;
				c = w0;
				eab = e12;
				ebc = e20;
				eca = e01;
			}
			else if(dry2 == want_a && dry0 != want_a)
			{
				a = w2;
				b = w0;
				c = w1;
				eab = e20;
				ebc = e01;
				eca = e12;
			}

			auto shore_pt = [](const WorldVertex &u, const WorldVertex &v) -> WorldVertex
			{
				const float dh = v.raw_h - u.raw_h;
				const float t = (c_abs(dh) > 1e-6f) ? ((kLakeLevel - u.raw_h) / dh) : 0.5f;
				return {
					u.x + (v.x - u.x) * t,
					kLakeLevel,
					u.z + (v.z - u.z) * t,
					kLakeLevel
				};
			};

			const WorldVertex q1 = shore_pt(a, b);
			const WorldVertex q2 = shore_pt(a, c);
			const Vec3 ca = to_cam(a.x, want_a ? a.raw_h : kLakeLevel, a.z);
			const Vec3 cb = to_cam(b.x, want_a ? kLakeLevel : b.raw_h, b.z);
			const Vec3 cc = to_cam(c.x, want_a ? kLakeLevel : c.raw_h, c.z);
			const Vec3 cq1 = to_cam(q1.x, kLakeLevel, q1.z);
			const Vec3 cq2 = to_cam(q2.x, kLakeLevel, q2.z);

			if(want_a)
			{
				const float h_land = (a.raw_h + kLakeLevel + kLakeLevel) * (1.0f / 3.0f);
				emit_near_clipped_tri(ca, cq1, cq2, eab, 2u, eca, h_land, false);
				emit_near_clipped_tri(cq1, cb, cc, eab, ebc, 0u, kLakeLevel, true);
				emit_near_clipped_tri(cq1, cc, cq2, 0u, eca, 2u, kLakeLevel, true);
			}
			else
			{
				const float h1 = (kLakeLevel + b.raw_h + c.raw_h) * (1.0f / 3.0f);
				const float h2 = (kLakeLevel + c.raw_h + kLakeLevel) * (1.0f / 3.0f);
				emit_near_clipped_tri(cq1, cb, cc, eab, ebc, 0u, h1, false);
				emit_near_clipped_tri(cq1, cc, cq2, 0u, eca, 2u, h2, false);
				emit_near_clipped_tri(ca, cq1, cq2, eab, 2u, eca, kLakeLevel, true);
			}
		}

		void emit_quad(
			const WorldVertex &bl,
			const WorldVertex &br,
			const WorldVertex &tr,
			const WorldVertex &tl,
			int diag_mode)
		{
			// Winding produces upward (+Y) normal via (p2 - p0) x (p1 - p0).
			if(diag_mode == 0)
			{
				emit_world_tri(bl, br, tr, 1u, 1u, 1u);
				emit_world_tri(bl, tr, tl, 1u, 1u, 1u);
			}
			else
			{
				emit_world_tri(bl, br, tl, 1u, 1u, 1u);
				emit_world_tri(br, tr, tl, 1u, 1u, 1u);
			}
		}

		int row_half_span(float z_rel, int step)
		{
			const float z_pos = z_rel > 0.5f ? z_rel : 0.5f;
			const float span = z_pos * kHalfTanX + static_cast<float>(step) * 1.15f;
			int half = static_cast<int>(span) + step;
			half = (half + 1) & ~1;
			if(step == 1 && half < 4)
			{
				half = 4;
			}

			const int max_half = static_cast<int>(kMaxRowCols / 2u - 1u) * step;
			return half > max_half ? max_half : half;
		}

		void emit_row_pair(
			const WorldVertex *far_row,
			int far_ix0,
			int far_count,
			const WorldVertex *near_row,
			int near_ix0,
			int near_count,
			int iz_near,
			int step)
		{
			const int ix_start = std::max(far_ix0, near_ix0);
			const int ix_end = std::min(far_ix0 + (far_count - 1) * step, near_ix0 + (near_count - 1) * step);
			if(ix_start >= ix_end)
			{
				return;
			}

			const int num_quads = (ix_end - ix_start) / step;
			const int center_q = (static_cast<int>(kCamX) - ix_start) / step;

			auto emit_q = [&](int q)
			{
				const int ix = ix_start + q * step;
				const int fi = (ix - far_ix0) / step;
				const int ni = (ix - near_ix0) / step;
				const int diag = (step == 1)
					? ((ix + iz_near) & 1)
					: (((ix >> 1) + (iz_near >> 1)) & 1);
				emit_quad(near_row[ni], near_row[ni + 1], far_row[fi + 1], far_row[fi], diag);
			};

			// Painter's order within row: outer flanks inward toward camera X.
			for(int q = 0; q < center_q && q < num_quads; ++q)
			{
				emit_q(q);
			}
			for(int q = num_quads - 1; q > center_q && q >= 0; --q)
			{
				emit_q(q);
			}
			if(center_q >= 0 && center_q < num_quads)
			{
				emit_q(center_q);
			}
		}

		void build_terrain_mesh()
		{
			g.tri_count = 0;

			const int iz_cam_floor = static_cast<int>(g.cam_z);
			const int iz_cam_even = iz_cam_floor & ~1;
			const int iz_seam = iz_cam_even + 12;
			const int iz_far = iz_seam + 28;

			// Coarse LOD (step 2): far-to-near from iz_far down to iz_seam.
			int cur = 0;
			int prev_ix0 = 0;
			int prev_cnt = 0;
			for(int iz = iz_far; iz >= iz_seam; iz -= 2)
			{
				const float z_rel = static_cast<float>(iz) - g.cam_z;
				const int half = row_half_span(z_rel, 2);
				const int ix0 = 32 - half;
				const int cnt = (half / 2) * 2 + 1;
				for(int c = 0; c < cnt; ++c)
				{
					g.row_buf[cur][c] = eval_coarse_vertex(ix0 + c * 2, iz);
				}

				if(iz < iz_far)
				{
					emit_row_pair(
						g.row_buf[cur ^ 1], prev_ix0, prev_cnt,
						g.row_buf[cur], ix0, cnt,
						iz, 2);
				}

				prev_ix0 = ix0;
				prev_cnt = cnt;
				cur ^= 1;
			}

			// Fine LOD (step 1): start at iz_seam using exact fine row (matches coarse at m = 1).
			const float z_rel_seam = static_cast<float>(iz_seam) - g.cam_z;
			const int seam_half = std::max(row_half_span(z_rel_seam, 1), row_half_span(z_rel_seam, 2));
			prev_ix0 = 32 - seam_half;
			prev_cnt = seam_half * 2 + 1;
			if(prev_cnt > static_cast<int>(kMaxRowCols))
			{
				const int trim = (prev_cnt - static_cast<int>(kMaxRowCols) + 1) / 2;
				prev_ix0 += trim;
				prev_cnt = static_cast<int>(kMaxRowCols);
			}

			cur = 0;
			for(int c = 0; c < prev_cnt; ++c)
			{
				g.row_buf[cur][c] = eval_fine_vertex(prev_ix0 + c, iz_seam, g.cam_z);
			}

			cur ^= 1;
			for(int iz = iz_seam - 1; iz >= iz_cam_floor; --iz)
			{
				const float z_rel = static_cast<float>(iz) - g.cam_z;
				const int half = row_half_span(z_rel, 1);
				int ix0 = 32 - half;
				int cnt = half * 2 + 1;
				if(cnt > static_cast<int>(kMaxRowCols))
				{
					const int trim = (cnt - static_cast<int>(kMaxRowCols) + 1) / 2;
					ix0 += trim;
					cnt = static_cast<int>(kMaxRowCols);
				}

				for(int c = 0; c < cnt; ++c)
				{
					g.row_buf[cur][c] = eval_fine_vertex(ix0 + c, iz, g.cam_z);
				}

				emit_row_pair(
					g.row_buf[cur ^ 1], prev_ix0, prev_cnt,
					g.row_buf[cur], ix0, cnt,
					iz, 1);

				prev_ix0 = ix0;
				prev_cnt = cnt;
				cur ^= 1;
			}
		}

		void build_horizon_silhouette(std::int32_t vw)
		{
			const float z_sil = 46.0f;
			const float wz_sample = g.cam_z + z_sil;
			std::int32_t top_y = g.sky.horizon_y;

			for(unsigned k = 0; k <= kHorizonSamples; ++k)
			{
				const float u = static_cast<float>(k) / static_cast<float>(kHorizonSamples) - 0.5f;
				const float wx = kCamX + u * (static_cast<float>(vw) / g.proj_scale) * z_sil;
				const float h0 = sample_bilinear_height(wx, wz_sample);
				const float h1 = sample_bilinear_height(wx, wz_sample + 5.0f);
				const float h2 = sample_bilinear_height(wx, wz_sample + 10.0f);
				const float h_far = std::max(h0, std::max(h1 * 0.95f, h2 * 0.90f));
				const float base_ridge = 3.72f + 1.55f * (u * u * 4.0f);
				const float ridge_h = std::max(h_far, base_ridge);
				const float dy = ridge_h - kCamY;
				std::int32_t sy = g.sky.horizon_y - static_cast<std::int32_t>(dy * (g.proj_scale / z_sil));
				if(sy < g.bounds.y1)
				{
					sy = g.bounds.y1;
				}
				if(sy > g.sky.horizon_y)
				{
					sy = g.sky.horizon_y;
				}
				if(sy < top_y)
				{
					top_y = sy;
				}

				g.horizon_sil_y[k] = static_cast<std::int16_t>(sy);
			}

			g.min_sil_y = static_cast<std::int16_t>(top_y);
		}

		void update_clearance()
		{
			float max_h = kLakeLevel;
			for(int dz = 0; dz <= 1; ++dz)
			{
				const float wz = g.cam_z + static_cast<float>(dz) * 0.65f;
				for(int dx = -1; dx <= 1; ++dx)
				{
					const float wx = kCamX + static_cast<float>(dx) * 0.55f;
					const float h = sample_bilinear_height(wx, wz);
					if(h > max_h)
					{
						max_h = h;
					}
				}
			}

			const float diff = kCamY - max_h;
			const unsigned c_units = diff > 0.01f ? static_cast<unsigned>(diff * 100.0f + 0.5f) : 1u;
			const unsigned previous = g.min_clearance.load(std::memory_order_relaxed);
			if(previous == 0u || c_units < previous)
			{
				g.min_clearance.store(c_units, std::memory_order_relaxed);
			}
		}

		void update_scene(std::uint32_t now)
		{
			const std::int32_t vw = g.bounds.x2 - g.bounds.x1 + 1;
			const std::int32_t vh = g.bounds.y2 - g.bounds.y1 + 1;
			if(vw <= 0 || vh <= 0)
			{
				return;
			}

			g.proj_scale = static_cast<float>(vw) * kProjWidthRatio;
			const std::uint32_t elapsed_ms = (now - g.anim_start_ms) % kLoopMs;
			g.cam_z = static_cast<float>(elapsed_ms) * (static_cast<float>(kMapZ) / static_cast<float>(kLoopMs));

			const std::uint32_t utc = rp_demo::video_clock::utc_seconds();
			const std::uint32_t local_sec = (utc == 0u) ? kDefaultDaySeconds : rp_demo::video_clock::local_seconds(utc);

			update_sky(local_sec, vw, vh);
			update_clearance();
			build_horizon_silhouette(vw);
			build_terrain_mesh();
		}

		void update_fps_label(unsigned tenths)
		{
			if(!g.fps_label)
			{
				return;
			}

			const unsigned shown = tenths > 9999u ? 9999u : tenths;
			char buf[28];
			std::snprintf(buf, sizeof(buf), "%u.%u FPS", shown / 10u, shown % 10u);
			if(std::strcmp(buf, g.last_fps_text) != 0)
			{
				std::memcpy(g.last_fps_text, buf, sizeof(buf));
				lv_label_set_text(g.fps_label, g.last_fps_text);
			}
		}

		void update_cpu_label()
		{
			if(!g.cpu_label)
			{
				return;
			}

			const std::array<double, 2> cores = rp_demo::showcase::corePercent();
			const double avg = (cores[0] + cores[1]) * 0.5;
			int pct = static_cast<int>(avg + 0.5);
			if(pct < 0)
			{
				pct = 0;
			}
			else if(pct > 100)
			{
				pct = 100;
			}

			char buf[28];
			std::snprintf(buf, sizeof(buf), "CPU %u%%", static_cast<unsigned>(pct));
			if(std::strcmp(buf, g.last_cpu_text) != 0)
			{
				std::memcpy(g.last_cpu_text, buf, sizeof(buf));
				lv_label_set_text(g.cpu_label, g.last_cpu_text);
			}
		}

		struct Surface
		{
			std::uint8_t *base;
			std::int32_t stride;
			std::int32_t origin_x;
			std::int32_t origin_y;
			std::int32_t cx1;
			std::int32_t cy1;
			std::int32_t cx2;
			std::int32_t cy2;
			unsigned format;
		};

		inline std::uint8_t mono_dither_pat8(std::uint8_t luma, std::int32_t sy, std::int32_t origin_x)
		{
			const std::uint8_t *b = kBayer4[static_cast<unsigned>(sy) & 3u];
			const unsigned ph = static_cast<unsigned>(origin_x) & 3u;
			std::uint8_t pat4 = 0;
			for(unsigned k = 0; k < 4u; ++k)
			{
				const unsigned thresh = static_cast<unsigned>(b[(ph + k) & 3u]) * 16u + 8u;
				if(luma > thresh)
				{
					pat4 |= static_cast<std::uint8_t>(1u << (3u - k));
				}
			}

			return static_cast<std::uint8_t>((pat4 << 4) | pat4);
		}

		inline void gray2_dither_shades(
			std::uint8_t luma,
			std::int32_t sy,
			std::uint16_t out[4])
		{
			const std::uint8_t *b = kBayer4[static_cast<unsigned>(sy) & 3u];
			const unsigned scaled = static_cast<unsigned>(luma) * 3u;
			const unsigned base_s = scaled >> 8;
			const unsigned rem = scaled & 255u;
			for(int k = 0; k < 4; ++k)
			{
				const unsigned thresh = static_cast<unsigned>(b[k]) * 16u + 8u;
				unsigned s = base_s + (rem > thresh ? 1u : 0u);
				if(s > 3u)
				{
					s = 3u;
				}
				out[k] = kGray2Shades[s];
			}
		}

		inline void fill_span_mono(
			std::uint8_t *row,
			std::int32_t bx1,
			std::int32_t bx2,
			std::uint8_t pat8)
		{
			std::int32_t byte_l = bx1 >> 3;
			const std::int32_t byte_r = bx2 >> 3;
			const std::uint8_t left_mask = static_cast<std::uint8_t>(0xffu >> (bx1 & 7));
			const std::uint8_t right_mask = static_cast<std::uint8_t>(0xffu << (7 - (bx2 & 7)));

			if(byte_l == byte_r)
			{
				const std::uint8_t mask = static_cast<std::uint8_t>(left_mask & right_mask);
				row[byte_l] = static_cast<std::uint8_t>((row[byte_l] & ~mask) | (pat8 & mask));
				return;
			}

			if((bx1 & 7) != 0)
			{
				row[byte_l] = static_cast<std::uint8_t>((row[byte_l] & ~left_mask) | (pat8 & left_mask));
				++byte_l;
			}

			const std::int32_t full_end = ((bx2 & 7) == 7) ? (byte_r + 1) : byte_r;
			if(full_end > byte_l)
			{
				std::memset(row + byte_l, pat8, static_cast<std::size_t>(full_end - byte_l));
			}

			if((bx2 & 7) != 7)
			{
				row[byte_r] = static_cast<std::uint8_t>((row[byte_r] & ~right_mask) | (pat8 & right_mask));
			}
		}

		inline void fill_span_rgb565(std::uint16_t *row, std::int32_t bx1, std::int32_t bx2, std::uint16_t c)
		{
			std::uint16_t *p = row + bx1;
			std::int32_t len = bx2 - bx1 + 1;
			if(len >= 4 && (reinterpret_cast<std::uintptr_t>(p) & 2u) != 0u)
			{
				*p++ = c;
				--len;
			}

			if(len >= 2)
			{
				const std::uint32_t c32 = static_cast<std::uint32_t>(c) | (static_cast<std::uint32_t>(c) << 16);
				std::uint32_t *p32 = reinterpret_cast<std::uint32_t *>(p);
				std::int32_t pairs = len >> 1;
				while(pairs-- > 0)
				{
					*p32++ = c32;
				}
				p = reinterpret_cast<std::uint16_t *>(p32);
				len &= 1;
			}

			if(len > 0)
			{
				*p = c;
			}
		}

		inline void fill_span_gray2(
			std::uint16_t *row,
			std::int32_t bx1,
			std::int32_t bx2,
			std::int32_t origin_x,
			const std::uint16_t shades[4])
		{
			std::uint16_t *p = row + bx1;
			std::int32_t sx = origin_x + bx1;
			const std::int32_t sx_end = origin_x + bx2;
			while(sx <= sx_end)
			{
				*p++ = shades[static_cast<unsigned>(sx) & 3u];
				++sx;
			}
		}

		inline void fill_span_xrgb8888(std::uint32_t *row, std::int32_t bx1, std::int32_t bx2, std::uint32_t c)
		{
			std::uint32_t *p = row + bx1;
			std::int32_t len = bx2 - bx1 + 1;
			while(len-- > 0)
			{
				*p++ = c;
			}
		}

		inline std::uint32_t rgb565_to_xrgb8888(std::uint16_t c)
		{
			const std::uint32_t r5 = (c >> 11) & 0x1fu;
			const std::uint32_t g6 = (c >> 5) & 0x3fu;
			const std::uint32_t b5 = c & 0x1fu;
			const std::uint32_t r8 = (r5 << 3) | (r5 >> 2);
			const std::uint32_t g8 = (g6 << 2) | (g6 >> 4);
			const std::uint32_t b8 = (b5 << 3) | (b5 >> 2);
			return 0xff000000u | (r8 << 16) | (g8 << 8) | b8;
		}

		inline void plot_pixel(
			const Surface &s,
			std::int32_t sx,
			std::int32_t sy,
			std::uint8_t luma,
			std::uint16_t c565)
		{
			const std::int32_t bx = sx - s.origin_x;
			const std::size_t row_off = static_cast<std::size_t>(sy - s.origin_y) *
				static_cast<std::size_t>(s.stride);
			std::uint8_t *row_bytes = s.base + row_off;

			if(s.format == video::mono)
			{
				const std::uint8_t bit = static_cast<std::uint8_t>(0x80u >> (bx & 7));
				std::uint8_t &cell = row_bytes[bx >> 3];
				if(luma >= 128u)
				{
					cell |= bit;
				}
				else
				{
					cell = static_cast<std::uint8_t>(cell & ~bit);
				}
			}
			else if(s.format == video::gray2)
			{
				reinterpret_cast<std::uint16_t *>(row_bytes)[bx] = kGray2Shades[luma >> 6];
			}
			else if(s.format == video::gray8)
			{
				row_bytes[bx] = luma;
			}
			else if(s.format == video::xrgb8888)
			{
				reinterpret_cast<std::uint32_t *>(row_bytes)[bx] = rgb565_to_xrgb8888(c565);
			}
			else
			{
				reinterpret_cast<std::uint16_t *>(row_bytes)[bx] = c565;
			}
		}

		void draw_sky_and_horizon(const Surface &s)
		{
			const std::int32_t vw = g.bounds.x2 - g.bounds.x1 + 1;
			const std::int32_t sky_h = std::max<std::int32_t>(1, g.sky.horizon_y - g.bounds.y1);
			const std::int32_t bx1 = s.cx1 - s.origin_x;
			const std::int32_t bx2 = s.cx2 - s.origin_x;

			const Rgb fog_rgb = g.sky.fog_col;
			const std::uint16_t fog_565 = pack_rgb565(fog_rgb.r, fog_rgb.g, fog_rgb.b);
			const std::uint8_t fog_luma = rgb_luma(fog_rgb);
			const std::uint32_t fog_888 = 0xff000000u | (static_cast<std::uint32_t>(fog_rgb.r) << 16) |
				(static_cast<std::uint32_t>(fog_rgb.g) << 8) | fog_rgb.b;

			for(std::int32_t sy = s.cy1; sy <= s.cy2; ++sy)
			{
				const std::size_t row_off = static_cast<std::size_t>(sy - s.origin_y) *
					static_cast<std::size_t>(s.stride);
				std::uint8_t *row_bytes = s.base + row_off;

				Rgb row_rgb = fog_rgb;
				std::uint16_t row_565 = fog_565;
				std::uint8_t row_luma = fog_luma;
				std::uint32_t row_888 = fog_888;
				if(sy < g.sky.horizon_y)
				{
					const float t = static_cast<float>(sy - g.bounds.y1) / static_cast<float>(sky_h);
					row_rgb = lerp_rgb(g.sky.sky_top, g.sky.sky_hor, t * t * 0.35f + t * 0.65f);
					row_565 = pack_rgb565(row_rgb.r, row_rgb.g, row_rgb.b);
					row_luma = rgb_luma(row_rgb);
					row_888 = 0xff000000u | (static_cast<std::uint32_t>(row_rgb.r) << 16) |
						(static_cast<std::uint32_t>(row_rgb.g) << 8) | row_rgb.b;
				}

				if(s.format == video::mono)
				{
					const std::uint8_t pat8 = mono_dither_pat8(row_luma, sy, s.origin_x);
					fill_span_mono(row_bytes, bx1, bx2, pat8);
				}
				else if(s.format == video::gray2)
				{
					std::uint16_t shades[4];
					gray2_dither_shades(row_luma, sy, shades);
					fill_span_gray2(reinterpret_cast<std::uint16_t *>(row_bytes), bx1, bx2, s.origin_x, shades);
				}
				else if(s.format == video::gray8)
				{
					std::memset(row_bytes + bx1, row_luma, static_cast<std::size_t>(bx2 - bx1 + 1));
				}
				else if(s.format == video::xrgb8888)
				{
					fill_span_xrgb8888(reinterpret_cast<std::uint32_t *>(row_bytes), bx1, bx2, row_888);
				}
				else
				{
					fill_span_rgb565(reinterpret_cast<std::uint16_t *>(row_bytes), bx1, bx2, row_565);
				}
			}

			// Stars during deep twilight and night.
			if(g.sky.night_factor > 0.35f && s.cy1 < g.sky.horizon_y)
			{
				const std::int32_t star_area_h = std::max<std::int32_t>(1, sky_h - 3);
				const float b_scale = (g.sky.night_factor - 0.35f) * (1.0f / 0.65f);
				for(unsigned i = 0; i < kStarCount; ++i)
				{
					const std::int32_t sx = g.bounds.x1 +
						(static_cast<std::int32_t>(kStars[i].x_frac) * vw) / 256;
					const std::int32_t sy = g.bounds.y1 +
						(static_cast<std::int32_t>(kStars[i].y_frac) * star_area_h) / 256;
					if(sx >= s.cx1 && sx <= s.cx2 && sy >= s.cy1 && sy <= s.cy2)
					{
						const std::uint8_t sl = static_cast<std::uint8_t>(
							static_cast<float>(kStars[i].luma) * b_scale);
						if(sl >= 128u)
						{
							const std::uint16_t s565 = pack_rgb565(
								sl, sl, std::min<int>(255, sl + 16));
							plot_pixel(s, sx, sy, sl, s565);
						}
					}
				}
			}

			auto draw_celestial_disc = [&](std::int32_t cx, std::int32_t cy, std::int32_t r, Rgb core, Rgb glow)
			{
				const std::int32_t r_outer = r + std::max<std::int32_t>(2, r / 2);
				const std::int32_t y_min = std::max(s.cy1, cy - r_outer);
				const std::int32_t y_max = std::min(std::min(s.cy2, g.sky.horizon_y), cy + r_outer);
				if(y_min > y_max)
				{
					return;
				}

				const std::uint16_t core_565 = pack_rgb565(core.r, core.g, core.b);
				const std::uint8_t core_luma = rgb_luma(core);
				const std::uint32_t core_888 = 0xff000000u | (static_cast<std::uint32_t>(core.r) << 16) |
					(static_cast<std::uint32_t>(core.g) << 8) | core.b;

				const std::uint16_t glow_565 = pack_rgb565(glow.r, glow.g, glow.b);
				const std::uint8_t glow_luma = rgb_luma(glow);
				const std::uint32_t glow_888 = 0xff000000u | (static_cast<std::uint32_t>(glow.r) << 16) |
					(static_cast<std::uint32_t>(glow.g) << 8) | glow.b;

				auto isqrt_i32 = [](std::int32_t v) -> std::int32_t
				{
					std::int32_t res = 0;
					while((res + 1) * (res + 1) <= v)
					{
						++res;
					}
					return res;
				};

				for(std::int32_t sy = y_min; sy <= y_max; ++sy)
				{
					const std::int32_t dy = sy - cy;
					const std::int32_t dy2 = dy * dy;
					std::uint8_t *row_bytes = s.base + static_cast<std::size_t>(sy - s.origin_y) *
						static_cast<std::size_t>(s.stride);

					const std::int32_t gx = isqrt_i32(r_outer * r_outer - dy2);
					const std::int32_t gs = std::max(s.cx1, cx - gx) - s.origin_x;
					const std::int32_t ge = std::min(s.cx2, cx + gx) - s.origin_x;
					if(gs <= ge)
					{
						if(s.format == video::mono)
						{
							fill_span_mono(row_bytes, gs, ge, mono_dither_pat8(glow_luma, sy, s.origin_x));
						}
						else if(s.format == video::gray2)
						{
							std::uint16_t shades[4];
							gray2_dither_shades(glow_luma, sy, shades);
							fill_span_gray2(reinterpret_cast<std::uint16_t *>(row_bytes), gs, ge, s.origin_x, shades);
						}
						else if(s.format == video::gray8)
						{
							std::memset(row_bytes + gs, glow_luma, static_cast<std::size_t>(ge - gs + 1));
						}
						else if(s.format == video::xrgb8888)
						{
							fill_span_xrgb8888(reinterpret_cast<std::uint32_t *>(row_bytes), gs, ge, glow_888);
						}
						else
						{
							fill_span_rgb565(reinterpret_cast<std::uint16_t *>(row_bytes), gs, ge, glow_565);
						}
					}

					if(dy2 <= r * r)
					{
						const std::int32_t ix = isqrt_i32(r * r - dy2);
						const std::int32_t cs = std::max(s.cx1, cx - ix) - s.origin_x;
						const std::int32_t ce = std::min(s.cx2, cx + ix) - s.origin_x;
						if(cs <= ce)
						{
							if(s.format == video::mono)
							{
								fill_span_mono(row_bytes, cs, ce, mono_dither_pat8(core_luma, sy, s.origin_x));
							}
							else if(s.format == video::gray2)
							{
								std::uint16_t shades[4];
								gray2_dither_shades(core_luma, sy, shades);
								fill_span_gray2(reinterpret_cast<std::uint16_t *>(row_bytes), cs, ce, s.origin_x, shades);
							}
							else if(s.format == video::gray8)
							{
								std::memset(row_bytes + cs, core_luma, static_cast<std::size_t>(ce - cs + 1));
							}
							else if(s.format == video::xrgb8888)
							{
								fill_span_xrgb8888(reinterpret_cast<std::uint32_t *>(row_bytes), cs, ce, core_888);
							}
							else
							{
								fill_span_rgb565(reinterpret_cast<std::uint16_t *>(row_bytes), cs, ce, core_565);
							}
						}
					}
				}
			};

			if(g.sky.sun_visible)
			{
				draw_celestial_disc(g.sky.sun_x, g.sky.sun_y, g.sky.sun_r, g.sky.sun_col, g.sky.sun_glow);
			}

			if(g.sky.moon_visible)
			{
				const Rgb moon_glow = lerp_rgb(g.sky.sky_top, g.sky.moon_col, 0.38f);
				draw_celestial_disc(g.sky.moon_x, g.sky.moon_y, g.sky.moon_r, g.sky.moon_col, moon_glow);
			}

			// Distant horizon silhouette behind far terrain so mountains emerge out of haze.
			const std::int32_t sil_y_start = std::max(s.cy1, static_cast<std::int32_t>(g.min_sil_y));
			const std::int32_t sil_y_end = std::min(s.cy2, g.sky.horizon_y - 1);
			if(sil_y_start <= sil_y_end)
			{
				const Rgb sil = g.sky.sil_col;
				const std::uint16_t sil_565 = pack_rgb565(sil.r, sil.g, sil.b);
				const std::uint8_t sil_luma = rgb_luma(sil);
				const std::uint32_t sil_888 = 0xff000000u |
					(static_cast<std::uint32_t>(sil.r) << 16) |
					(static_cast<std::uint32_t>(sil.g) << 8) | sil.b;

				const std::int32_t x_span = std::max<std::int32_t>(1, vw - 1);
				auto emit_sil_span = [&](
					std::uint8_t *row_bytes,
					std::int32_t sy,
					std::int32_t sx_l,
					std::int32_t sx_r)
				{
					const std::int32_t cl = std::max(sx_l, s.cx1) - s.origin_x;
					const std::int32_t cr = std::min(sx_r, s.cx2) - s.origin_x;
					if(cl > cr)
					{
						return;
					}
					if(s.format == video::mono)
					{
						fill_span_mono(
							row_bytes,
							cl,
							cr,
							mono_dither_pat8(sil_luma, sy, s.origin_x));
					}
					else if(s.format == video::gray2)
					{
						std::uint16_t shades[4];
						gray2_dither_shades(sil_luma, sy, shades);
						fill_span_gray2(
							reinterpret_cast<std::uint16_t *>(row_bytes),
							cl,
							cr,
							s.origin_x,
							shades);
					}
					else if(s.format == video::gray8)
					{
						std::memset(
							row_bytes + cl,
							sil_luma,
							static_cast<std::size_t>(cr - cl + 1));
					}
					else if(s.format == video::xrgb8888)
					{
						fill_span_xrgb8888(
							reinterpret_cast<std::uint32_t *>(row_bytes),
							cl,
							cr,
							sil_888);
					}
					else
					{
						fill_span_rgb565(
							reinterpret_cast<std::uint16_t *>(row_bytes),
							cl,
							cr,
							sil_565);
					}
				};

				for(std::int32_t sy = sil_y_start; sy <= sil_y_end; ++sy)
				{
					std::uint8_t *row_bytes = s.base + static_cast<std::size_t>(sy - s.origin_y) *
						static_cast<std::size_t>(s.stride);

					std::int32_t run_l = -1;
					std::int32_t run_r = -2;
					for(unsigned seg = 0; seg < kHorizonSamples; ++seg)
					{
						const std::int32_t s_cur = static_cast<std::int32_t>(seg);
						const std::int32_t s_cnt = static_cast<std::int32_t>(kHorizonSamples);
						const std::int32_t xa = g.bounds.x1 + (s_cur * x_span) / s_cnt;
						const std::int32_t xb = g.bounds.x1 + ((s_cur + 1) * x_span) / s_cnt;
						if(xb < s.cx1 || xa > s.cx2)
						{
							continue;
						}

						const std::int32_t h0 = g.horizon_sil_y[seg];
						const std::int32_t h1 = g.horizon_sil_y[seg + 1u];
						if(sy < h0 && sy < h1)
						{
							continue;
						}

						std::int32_t seg_l = xa;
						std::int32_t seg_r = xb;
						if(sy >= h0 && sy >= h1)
						{
							// Entire segment covered.
						}
						else if(h1 != h0)
						{
							const std::int32_t dx_seg = xb - xa;
							const std::int32_t xc = xa + ((sy - h0) * dx_seg) / (h1 - h0);
							if(sy >= h0)
							{
								seg_r = std::min(xb, xc);
							}
							else
							{
								seg_l = std::max(xa, xc);
							}
						}

						if(seg_l <= seg_r)
						{
							if(run_r + 1 >= seg_l && run_l <= run_r)
							{
								run_r = std::max(run_r, seg_r);
							}
							else
							{
								if(run_l <= run_r)
								{
									emit_sil_span(row_bytes, sy, run_l, run_r);
								}
								run_l = seg_l;
								run_r = seg_r;
							}
						}
					}

					if(run_l <= run_r)
					{
						emit_sil_span(row_bytes, sy, run_l, run_r);
					}
				}
			}
		}

		void draw_clipped_edge(
			const Surface &s,
			std::int32_t x0,
			std::int32_t y0,
			std::int32_t x1,
			std::int32_t y1,
			std::uint8_t line_luma,
			std::uint16_t line_565)
		{
			if(std::max(y0, y1) < s.cy1 || std::min(y0, y1) > s.cy2)
			{
				return;
			}
			if(std::max(x0, x1) < s.cx1 || std::min(x0, x1) > s.cx2)
			{
				return;
			}

			// Liang-Barsky clip to [cx1..cx2] x [cy1..cy2] in 16.16 fixed point or float.
			float t0 = 0.0f;
			float t1 = 1.0f;
			const float dx = static_cast<float>(x1 - x0);
			const float dy = static_cast<float>(y1 - y0);

			auto clip_test = [&t0, &t1](float p, float q) -> bool
			{
				if(p == 0.0f)
				{
					return q >= 0.0f;
				}
				const float r = q / p;
				if(p < 0.0f)
				{
					if(r > t1)
					{
						return false;
					}
					if(r > t0)
					{
						t0 = r;
					}
				}
				else
				{
					if(r < t0)
					{
						return false;
					}
					if(r < t1)
					{
						t1 = r;
					}
				}
				return true;
			};

			if(!clip_test(-dx, static_cast<float>(x0 - s.cx1)))
			{
				return;
			}
			if(!clip_test(dx, static_cast<float>(s.cx2 - x0)))
			{
				return;
			}
			if(!clip_test(-dy, static_cast<float>(y0 - s.cy1)))
			{
				return;
			}
			if(!clip_test(dy, static_cast<float>(s.cy2 - y0)))
			{
				return;
			}

			const float ox0 = t0 * dx;
			const float oy0 = t0 * dy;
			const float ox1 = t1 * dx;
			const float oy1 = t1 * dy;
			std::int32_t cx0 = x0 + static_cast<std::int32_t>(ox0 + (ox0 >= 0.0f ? 0.5f : -0.5f));
			std::int32_t cy0 = y0 + static_cast<std::int32_t>(oy0 + (oy0 >= 0.0f ? 0.5f : -0.5f));
			std::int32_t cx1 = x0 + static_cast<std::int32_t>(ox1 + (ox1 >= 0.0f ? 0.5f : -0.5f));
			std::int32_t cy1 = y0 + static_cast<std::int32_t>(oy1 + (oy1 >= 0.0f ? 0.5f : -0.5f));
			cx0 = std::clamp(cx0, s.cx1, s.cx2);
			cx1 = std::clamp(cx1, s.cx1, s.cx2);
			cy0 = std::clamp(cy0, s.cy1, s.cy2);
			cy1 = std::clamp(cy1, s.cy1, s.cy2);

			const std::int32_t adx = std::abs(cx1 - cx0);
			const std::int32_t ady = -std::abs(cy1 - cy0);
			const std::int32_t sx_step = (cx0 < cx1) ? 1 : -1;
			const std::int32_t sy_step = (cy0 < cy1) ? 1 : -1;
			std::int32_t err = adx + ady;

			for(;;)
			{
				plot_pixel(s, cx0, cy0, line_luma, line_565);
				if(cx0 == cx1 && cy0 == cy1)
				{
					break;
				}
				const std::int32_t e2 = 2 * err;
				if(e2 >= ady)
				{
					err += ady;
					cx0 += sx_step;
				}
				if(e2 <= adx)
				{
					err += adx;
					cy0 += sy_step;
				}
			}
		}

		void rasterize_tri(const Surface &s, const DrawTri &t)
		{
			if(t.y2 < s.cy1 || t.y0 > s.cy2)
			{
				return;
			}

			const std::int32_t x0 = t.x0;
			const std::int32_t y0 = t.y0;
			const std::int32_t x1 = t.x1;
			const std::int32_t y1 = t.y1;
			const std::int32_t x2 = t.x2;
			const std::int32_t y2 = t.y2;

			const std::uint32_t c888 = (s.format == video::xrgb8888) ? rgb565_to_xrgb8888(t.color) : 0u;

			auto emit_span = [&](std::int32_t sy, std::int32_t xl, std::int32_t xr)
			{
				if(xl > xr)
				{
					std::swap(xl, xr);
				}
				if(xr < s.cx1 || xl > s.cx2)
				{
					return;
				}
				const std::int32_t bx1 = std::max(xl, s.cx1) - s.origin_x;
				const std::int32_t bx2 = std::min(xr, s.cx2) - s.origin_x;
				std::uint8_t *row_bytes = s.base + static_cast<std::size_t>(sy - s.origin_y) *
					static_cast<std::size_t>(s.stride);

				if(s.format == video::mono)
				{
					fill_span_mono(row_bytes, bx1, bx2, mono_dither_pat8(t.luma, sy, s.origin_x));
				}
				else if(s.format == video::gray2)
				{
					std::uint16_t shades[4];
					gray2_dither_shades(t.luma, sy, shades);
					fill_span_gray2(reinterpret_cast<std::uint16_t *>(row_bytes), bx1, bx2, s.origin_x, shades);
				}
				else if(s.format == video::gray8)
				{
					std::memset(row_bytes + bx1, t.luma, static_cast<std::size_t>(bx2 - bx1 + 1));
				}
				else if(s.format == video::xrgb8888)
				{
					fill_span_xrgb8888(reinterpret_cast<std::uint32_t *>(row_bytes), bx1, bx2, c888);
				}
				else
				{
					fill_span_rgb565(reinterpret_cast<std::uint16_t *>(row_bytes), bx1, bx2, t.color);
				}
			};

			const std::int32_t dy02 = y2 - y0;
			const std::int32_t slope02 = (dy02 > 0)
				? static_cast<std::int32_t>((static_cast<std::int64_t>(x2 - x0) << 16) / dy02)
				: 0;

			// Upper half: rows y0 .. y1 - 1.
			if(y1 > y0)
			{
				const std::int32_t y_start = std::max(y0, s.cy1);
				const std::int32_t y_end = std::min(y1 - 1, s.cy2);
				if(y_start <= y_end)
				{
					const std::int32_t dy01 = y1 - y0;
					const std::int32_t slope01 = static_cast<std::int32_t>(
						(static_cast<std::int64_t>(x1 - x0) << 16) / dy01);
					std::int32_t xl = (x0 << 16) + 0x8000 + (y_start - y0) * slope02;
					std::int32_t xs = (x0 << 16) + 0x8000 + (y_start - y0) * slope01;
					for(std::int32_t sy = y_start; sy <= y_end; ++sy)
					{
						emit_span(sy, xl >> 16, xs >> 16);
						xl += slope02;
						xs += slope01;
					}
				}
			}

			// Lower half: rows y1 .. y2.
			const std::int32_t y_start = std::max(y1, s.cy1);
			const std::int32_t y_end = std::min(y2, s.cy2);
			if(y_start <= y_end)
			{
				if(y2 == y1)
				{
					if(y0 == y2)
					{
						emit_span(y1, std::min(x0, std::min(x1, x2)), std::max(x0, std::max(x1, x2)));
					}
					else
					{
						const std::int32_t edge_x = ((x0 << 16) + 0x8000 + (y1 - y0) * slope02) >> 16;
						emit_span(y1, std::min(edge_x, std::min(x1, x2)), std::max(edge_x, std::max(x1, x2)));
					}
				}
				else
				{
					const std::int32_t dy12 = y2 - y1;
					const std::int32_t slope12 = static_cast<std::int32_t>(
						(static_cast<std::int64_t>(x2 - x1) << 16) / dy12);
					std::int32_t xl = (x0 << 16) + 0x8000 + (y_start - y0) * slope02;
					std::int32_t xs = (x1 << 16) + 0x8000 + (y_start - y1) * slope12;
					for(std::int32_t sy = y_start; sy <= y_end; ++sy)
					{
						emit_span(sy, xl >> 16, xs >> 16);
						xl += slope02;
						xs += slope12;
					}
				}
			}

			// Wireframe / ridge edges in monochrome modes for crisp 3D relief reading.
			if(t.edge_mask != 0u &&
				(s.format == video::mono || s.format == video::gray2 || s.format == video::gray8))
			{
				std::uint8_t edge_luma = 0;
				std::uint16_t edge_565 = 0;
				if(s.format == video::mono)
				{
					edge_luma = (t.luma >= 112u) ? 0u : 255u;
					edge_565 = (edge_luma > 0u) ? 0xffffu : 0x0000u;
				}
				else if(s.format == video::gray2)
				{
					const std::uint8_t shade = (t.luma >= 120u) ? 0u : 2u;
					edge_565 = kGray2Shades[shade];
					edge_luma = static_cast<std::uint8_t>(shade * 85u);
				}
				else
				{
					edge_luma = (t.luma >= 120u)
						? static_cast<std::uint8_t>((t.luma * 3u) >> 2)
						: static_cast<std::uint8_t>(std::min<int>(255, t.luma + 34));
					edge_565 = pack_rgb565(edge_luma, edge_luma, edge_luma);
				}

				if((t.edge_mask & 1u) != 0u)
				{
					draw_clipped_edge(s, x0, y0, x1, y1, edge_luma, edge_565);
				}
				if((t.edge_mask & 2u) != 0u)
				{
					draw_clipped_edge(s, x1, y1, x2, y2, edge_luma, edge_565);
				}
				if((t.edge_mask & 4u) != 0u)
				{
					draw_clipped_edge(s, x2, y2, x0, y0, edge_luma, edge_565);
				}
			}
		}

	} // namespace

	void bind(lv_obj_t *viewport, lv_obj_t *fps, lv_obj_t *cpu, video::Config config)
	{
		if(!viewport)
		{
			g.view = nullptr;
			g.fps_label = nullptr;
			g.cpu_label = nullptr;
			g.min_clearance.store(0, std::memory_order_relaxed);
			g.frame_count.store(0, std::memory_order_relaxed);
			g.last_fps_tenths.store(0, std::memory_order_relaxed);
			g.tri_count = 0;
			g.touched_viewport = false;
			g.last_fps_text[0] = '\0';
			g.last_cpu_text[0] = '\0';
			return;
		}

		g.view = viewport;
		g.fps_label = fps;
		g.cpu_label = cpu;
		g.cfg = config;

		const unsigned top = config.width < 224u ? 29u : 18u;
		const std::int32_t vh = (config.height > top + 16u)
			? static_cast<std::int32_t>(config.height - top - 16u)
			: 1;
		lv_obj_set_pos(viewport, 0, static_cast<std::int32_t>(top));
		lv_obj_set_size(viewport, static_cast<std::int32_t>(config.width), vh);

		const std::int32_t label_y = config.width < 224u ? 14 : 2;
		if(fps)
		{
			lv_obj_set_style_text_font(fps, &lv_font_montserrat_12, 0);
			lv_obj_set_style_text_align(fps, LV_TEXT_ALIGN_RIGHT, 0);
			lv_obj_align(fps, LV_ALIGN_TOP_LEFT, 4, label_y);
			lv_obj_set_width(fps, 54);
		}
		if(cpu)
		{
			lv_obj_set_style_text_font(cpu, &lv_font_montserrat_12, 0);
			lv_obj_set_style_text_align(cpu, LV_TEXT_ALIGN_RIGHT, 0);
			lv_obj_align(cpu, LV_ALIGN_TOP_LEFT, 63, label_y);
			lv_obj_set_width(cpu, 62);
		}

		lv_obj_update_layout(viewport);
		lv_obj_get_coords(viewport, &g.bounds);

		const std::uint32_t now = lv_tick_get();
		g.meter.reset(now);
		g.frame_count.store(0, std::memory_order_relaxed);
		g.last_fps_tenths.store(0, std::memory_order_relaxed);
		g.min_clearance.store(0, std::memory_order_relaxed);
		g.touched_viewport = false;
		g.anim_start_ms = now;
		g.last_draw_ms = now;
		g.last_end_ms = now;
		g.last_cpu_ms = now;
		g.last_fps_text[0] = '\0';
		g.last_cpu_text[0] = '\0';

		update_cpu_label();
		update_scene(now);
		lv_obj_invalidate(viewport);
	}

	void tick()
	{
		if(!g.view || g.cfg.scene != video::mountains_gneon)
		{
			return;
		}

		const std::uint32_t now = lv_tick_get();
		unsigned tenths = 0;
		if(g.meter.sample(now, g.frame_count.load(std::memory_order_relaxed), tenths))
		{
			g.last_fps_tenths.store(tenths, std::memory_order_relaxed);
			update_fps_label(tenths);
		}

		if(now - g.last_cpu_ms >= kCpuIntervalMs)
		{
			g.last_cpu_ms = now;
			update_cpu_label();
		}

		if(g.touched_viewport && (now - g.last_draw_ms >= 250u))
		{
			g.touched_viewport = false;
		}

		if(!g.touched_viewport &&
			(now - g.last_draw_ms >= kFrameIntervalMs) &&
			(now - g.last_end_ms >= kMinIdleGapMs))
		{
			g.last_draw_ms = now;
			update_scene(now);
			lv_obj_invalidate(g.view);
		}
	}

	void overlay(lv_display_t *display, const lv_area_t &area, std::uint8_t *data, video::Config config)
	{
		if(!g.view || config.scene != video::mountains_gneon)
		{
			return;
		}

		const std::int32_t cx1 = std::max(area.x1, g.bounds.x1);
		const std::int32_t cy1 = std::max(area.y1, g.bounds.y1);
		const std::int32_t cx2 = std::min(area.x2, g.bounds.x2);
		const std::int32_t cy2 = std::min(area.y2, g.bounds.y2);

		if(cx1 <= cx2 && cy1 <= cy2 && data != nullptr)
		{
			const bool partial = (config.mode == video::partial);
			const std::int32_t origin_x = partial ? area.x1 : 0;
			const std::int32_t origin_y = partial ? area.y1 : 0;
			const std::int32_t buf_width = partial
				? lv_area_get_width(&area)
				: static_cast<std::int32_t>(config.width);
			const std::uint32_t stride = lv_draw_buf_width_to_stride(
				static_cast<std::uint32_t>(buf_width),
				lv_display_get_color_format(display));

			std::uint8_t *base = (config.format == video::mono)
				? (data + video::monochrome_palette)
				: data;

			const Surface surf{
				base,
				static_cast<std::int32_t>(stride),
				origin_x,
				origin_y,
				cx1,
				cy1,
				cx2,
				cy2,
				config.format
			};

			draw_sky_and_horizon(surf);

			for(std::uint16_t i = 0; i < g.tri_count; ++i)
			{
				rasterize_tri(surf, g.tris[i]);
			}

			g.touched_viewport = true;
		}

		if(lv_display_flush_is_last(display))
		{
			g.last_end_ms = lv_tick_get();
			if(g.touched_viewport)
			{
				g.frame_count.fetch_add(1, std::memory_order_relaxed);
				g.touched_viewport = false;
			}
		}
	}

	std::uint32_t frames()
	{
		return g.frame_count.load(std::memory_order_relaxed);
	}

	unsigned fps_tenths()
	{
		return g.last_fps_tenths.load(std::memory_order_relaxed);
	}

	unsigned minimum_clearance()
	{
		return g.min_clearance.load(std::memory_order_relaxed);
	}

} // namespace rp_demo::terrain_gneon
