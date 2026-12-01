// SPDX-License-Identifier: MIT
#pragma once

#ifdef __cplusplus
extern "C" {
#endif
struct _lv_draw_sw_blend_fill_dsc_t;
void rp_demo_blend_i1_masked(const struct _lv_draw_sw_blend_fill_dsc_t *draw);
#ifdef __cplusplus
}
#endif

#define LV_DRAW_SW_COLOR_BLEND_TO_I1_WITH_OPA(draw) (rp_demo_blend_i1_masked(draw), LV_RESULT_OK)
#define LV_DRAW_SW_COLOR_BLEND_TO_I1_WITH_MASK(draw) (rp_demo_blend_i1_masked(draw), LV_RESULT_OK)
#define LV_DRAW_SW_COLOR_BLEND_TO_I1_MIX_MASK_OPA(draw) (rp_demo_blend_i1_masked(draw), LV_RESULT_OK)
