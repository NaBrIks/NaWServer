// SPDX-License-Identifier: MIT
#include "src/draw/sw/blend/lv_draw_sw_blend_private.h"

void rp_demo_blend_i1_masked(const lv_draw_sw_blend_fill_dsc_t *draw)
{
	// Round opacity to the nearest I1 level. Below half coverage the destination stays intact.
	const unsigned opacity = draw->opa >= LV_OPA_MAX ? LV_OPA_COVER : draw->opa;
	if(opacity < 128) return;
	const unsigned min_coverage = (128u * LV_OPA_COVER + opacity - 1) / opacity;
	const bool white = lv_color_luminance(draw->color) > LV_DRAW_SW_I1_LUM_THRESHOLD;
	const unsigned bit_offset = draw->relative_area.x1 & 7;
	const lv_opa_t *mask = draw->mask_buf;
	uint8_t *row = draw->dest_buf;
	for(int y = 0; y < draw->dest_h; ++y, row += draw->dest_stride)
	{
		for(int x = 0; x < draw->dest_w; ++x)
		{
			if(mask && mask[x] < min_coverage) continue;
			const unsigned bit = bit_offset + x;
			const unsigned flag = 0x80u >> (bit & 7);
			uint8_t *dest = &row[bit / 8];
			if(white) *dest |= flag;
			else *dest &= ~flag;
		}
		if(mask) mask += draw->mask_stride;
	}
}
