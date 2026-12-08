// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2024 Raspberry Pi (Trading) Ltd.
//
// Adapted from Raspberry Pi's dvi_out_hstx_encoder example:
// https://github.com/raspberrypi/pico-examples/tree/0d62f75bafc2c8120d3276c3343d1a9195e909e9/hstx/dvi_out_hstx_encoder
// See LICENSE.pico-examples.txt in the Compact Pico example directory.

#include <assert.h>
#include <string.h>

#include "pico/stdlib.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/structs/hstx_ctrl.h"
#include "hardware/structs/hstx_fifo.h"
#include "lvgl.h"
enum { video_width = 640, demo_height = 160, line_commands = 9,
       draw_width = video_width / NAWSERVER_DEMO_HDMI_SCALE,
       draw_height = demo_height / NAWSERVER_DEMO_HDMI_SCALE };
typedef struct {
    uint32_t commands[line_commands];
    uint8_t pixels[video_width];
} ActiveLine;
static ActiveLine frame[draw_height];
static ActiveLine color_bars;
static uint16_t draw_buf[draw_width * 8];
static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels) {
    const uint16_t *src = (const uint16_t *)pixels;
    for (int y = area->y1; y <= area->y2; ++y) {
        for (int x = area->x1; x <= area->x2; ++x) {
            uint16_t rgb = *src++;
            const uint8_t pixel = ((rgb >> 8) & 0xe0) | ((rgb >> 6) & 0x1c) | ((rgb >> 3) & 3);
            for (int i = 0; i < NAWSERVER_DEMO_HDMI_SCALE; ++i)
                frame[y].pixels[x * NAWSERVER_DEMO_HDMI_SCALE + i] = pixel;
        }
    }
    lv_display_flush_ready(display);
}
static uint32_t tick_ms(void) { return to_ms_since_boot(get_absolute_time()); }
static bool make_demo(void)
{
    const uint8_t colors[] = {255, 252, 31, 28, 227, 224, 3, 0};
    for (unsigned x = 0; x < 640; ++x) color_bars.pixels[x] = colors[x / 80];
    lv_init();
    lv_tick_set_cb(tick_ms);
    lv_display_t *display = lv_display_create(draw_width, draw_height);
    if(!display)
    {
        lv_deinit();
        return false;
    }
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, draw_buf, NULL, sizeof draw_buf, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x102050), 0);
    lv_obj_t *title = lv_label_create(screen);
    lv_label_set_text(title, "LVGL on Raspberry Pi Pico 2 W");
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_align(title, LV_ALIGN_CENTER, 0, -52 / NAWSERVER_DEMO_HDMI_SCALE);
    lv_obj_t *bar = lv_bar_create(screen);
    lv_obj_set_size(bar, 340 / NAWSERVER_DEMO_HDMI_SCALE, 32 / NAWSERVER_DEMO_HDMI_SCALE);
    lv_obj_center(bar);
    lv_obj_t *status = lv_label_create(screen);
    lv_label_set_text(status, "HDMI / HSTX   640 x 480");
    lv_obj_set_style_text_color(status, lv_color_white(), 0);
    lv_obj_align(status, LV_ALIGN_CENTER, 0, 48 / NAWSERVER_DEMO_HDMI_SCALE);
    lv_bar_set_value(bar, 65, LV_ANIM_OFF);
    lv_refr_now(display);
    return true;
}


// ----------------------------------------------------------------------------
// DVI constants

#define TMDS_CTRL_00 0x354u
#define TMDS_CTRL_01 0x0abu
#define TMDS_CTRL_10 0x154u
#define TMDS_CTRL_11 0x2abu

#define SYNC_V0_H0 (TMDS_CTRL_00 | (TMDS_CTRL_00 << 10) | (TMDS_CTRL_00 << 20))
#define SYNC_V0_H1 (TMDS_CTRL_01 | (TMDS_CTRL_00 << 10) | (TMDS_CTRL_00 << 20))
#define SYNC_V1_H0 (TMDS_CTRL_10 | (TMDS_CTRL_00 << 10) | (TMDS_CTRL_00 << 20))
#define SYNC_V1_H1 (TMDS_CTRL_11 | (TMDS_CTRL_00 << 10) | (TMDS_CTRL_00 << 20))

#define MODE_H_SYNC_POLARITY 0
#define MODE_H_FRONT_PORCH   16
#define MODE_H_SYNC_WIDTH    96
#define MODE_H_BACK_PORCH    48
#define MODE_H_ACTIVE_PIXELS 640

#define MODE_V_SYNC_POLARITY 0
#define MODE_V_FRONT_PORCH   10
#define MODE_V_SYNC_WIDTH    2
#define MODE_V_BACK_PORCH    33
#define MODE_V_ACTIVE_LINES  480

#define MODE_H_TOTAL_PIXELS ( \
    MODE_H_FRONT_PORCH + MODE_H_SYNC_WIDTH + \
    MODE_H_BACK_PORCH  + MODE_H_ACTIVE_PIXELS \
)
#define MODE_V_TOTAL_LINES  ( \
    MODE_V_FRONT_PORCH + MODE_V_SYNC_WIDTH + \
    MODE_V_BACK_PORCH  + MODE_V_ACTIVE_LINES \
)

#define HSTX_CMD_RAW         (0x0u << 12)
#define HSTX_CMD_RAW_REPEAT  (0x1u << 12)
#define HSTX_CMD_TMDS        (0x2u << 12)
#define HSTX_CMD_TMDS_REPEAT (0x3u << 12)
#define HSTX_CMD_NOP         (0xfu << 12)

// ----------------------------------------------------------------------------
// HSTX command lists

// Lists are padded with NOPs to be >= HSTX FIFO size, to avoid DMA rapidly
// pingponging and tripping up the IRQs.

static uint32_t vblank_line_vsync_off[] = {
    HSTX_CMD_RAW_REPEAT | MODE_H_FRONT_PORCH,
    SYNC_V1_H1,
    HSTX_CMD_RAW_REPEAT | MODE_H_SYNC_WIDTH,
    SYNC_V1_H0,
    HSTX_CMD_RAW_REPEAT | (MODE_H_BACK_PORCH + MODE_H_ACTIVE_PIXELS),
    SYNC_V1_H1,
    HSTX_CMD_NOP
};

static uint32_t vblank_line_vsync_on[] = {
    HSTX_CMD_RAW_REPEAT | MODE_H_FRONT_PORCH,
    SYNC_V0_H1,
    HSTX_CMD_RAW_REPEAT | MODE_H_SYNC_WIDTH,
    SYNC_V0_H0,
    HSTX_CMD_RAW_REPEAT | (MODE_H_BACK_PORCH + MODE_H_ACTIVE_PIXELS),
    SYNC_V0_H1,
    HSTX_CMD_NOP
};

static uint32_t vactive_line[] = {
    HSTX_CMD_RAW_REPEAT | MODE_H_FRONT_PORCH,
    SYNC_V1_H1,
    HSTX_CMD_NOP,
    HSTX_CMD_RAW_REPEAT | MODE_H_SYNC_WIDTH,
    SYNC_V1_H0,
    HSTX_CMD_NOP,
    HSTX_CMD_RAW_REPEAT | MODE_H_BACK_PORCH,
    SYNC_V1_H1,
    HSTX_CMD_TMDS       | MODE_H_ACTIVE_PIXELS
};

// ----------------------------------------------------------------------------
// DMA logic

typedef struct {
    uint32_t control;
    uintptr_t write_address;
    uint32_t count;
    uintptr_t read_address;
} LineTransfer;

static LineTransfer transfers[MODE_V_TOTAL_LINES];
static uintptr_t first_transfer;
static int rewind_channel;
static volatile uint32_t hdmi_frames;

static void frame_complete(void) {
    dma_hw->ints1 = 1u << rewind_channel;
    ++hdmi_frames;
}

bool compact_hdmi_start(void)
{
    const int pixel_channel = dma_claim_unused_channel(false);
    if(pixel_channel < 0) return false;

    const int list_channel = dma_claim_unused_channel(false);
    if(list_channel < 0)
    {
        dma_channel_unclaim(pixel_channel);
        return false;
    }

    rewind_channel = dma_claim_unused_channel(false);
    if(rewind_channel < 0 || !make_demo())
    {
        if(rewind_channel >= 0) dma_channel_unclaim(rewind_channel);
        dma_channel_unclaim(list_channel);
        dma_channel_unclaim(pixel_channel);
        return false;
    }
    // Configure HSTX's TMDS encoder for RGB332
    hstx_ctrl_hw->expand_tmds =
        2  << HSTX_CTRL_EXPAND_TMDS_L2_NBITS_LSB |
        0  << HSTX_CTRL_EXPAND_TMDS_L2_ROT_LSB   |
        2  << HSTX_CTRL_EXPAND_TMDS_L1_NBITS_LSB |
        29 << HSTX_CTRL_EXPAND_TMDS_L1_ROT_LSB   |
        1  << HSTX_CTRL_EXPAND_TMDS_L0_NBITS_LSB |
        26 << HSTX_CTRL_EXPAND_TMDS_L0_ROT_LSB;

    // Pixels (TMDS) come in 4 8-bit chunks. Control symbols (RAW) are an
    // entire 32-bit word.
    hstx_ctrl_hw->expand_shift =
        4 << HSTX_CTRL_EXPAND_SHIFT_ENC_N_SHIFTS_LSB |
        8 << HSTX_CTRL_EXPAND_SHIFT_ENC_SHIFT_LSB |
        1 << HSTX_CTRL_EXPAND_SHIFT_RAW_N_SHIFTS_LSB |
        0 << HSTX_CTRL_EXPAND_SHIFT_RAW_SHIFT_LSB;

    // Serial output config: clock period of 5 cycles, pop from command
    // expander every 5 cycles, shift the output shiftreg by 2 every cycle.
    hstx_ctrl_hw->csr = 0;
    hstx_ctrl_hw->csr =
        HSTX_CTRL_CSR_EXPAND_EN_BITS |
        5u << HSTX_CTRL_CSR_CLKDIV_LSB |
        5u << HSTX_CTRL_CSR_N_SHIFTS_LSB |
        2u << HSTX_CTRL_CSR_SHIFT_LSB |
        HSTX_CTRL_CSR_EN_BITS;

    // The Compact HDMI build sets the HSTX source clock to 125 MHz; since
    // we shift out two bits per HSTX clock cycle, this gives us an output of
    // 250 Mbps, which is very close to the bit clock for 480p 60Hz (252 MHz).
    // If we want the exact rate then we'll have to reconfigure PLLs.

    // HSTX outputs 0 through 7 appear on GPIO 12 through 19.
    // Pinout on Pico DVI sock:
    //
    //   GP12 D0+  GP13 D0-
    //   GP14 CK+  GP15 CK-
    //   GP16 D2+  GP17 D2-
    //   GP18 D1+  GP19 D1-

    // Assign clock pair to two neighbouring pins:
    hstx_ctrl_hw->bit[2] = HSTX_CTRL_BIT0_CLK_BITS;
    hstx_ctrl_hw->bit[3] = HSTX_CTRL_BIT0_CLK_BITS | HSTX_CTRL_BIT0_INV_BITS;
    for (uint lane = 0; lane < 3; ++lane) {
        // For each TMDS lane, assign it to the correct GPIO pair based on the
        // desired pinout:
        static const int lane_to_output_bit[3] = {0, 6, 4};
        int bit = lane_to_output_bit[lane];
        // Output even bits during first half of each HSTX cycle, and odd bits
        // during second half. The shifter advances by two bits each cycle.
        uint32_t lane_data_sel_bits =
            (lane * 10    ) << HSTX_CTRL_BIT0_SEL_P_LSB |
            (lane * 10 + 1) << HSTX_CTRL_BIT0_SEL_N_LSB;
        // The two halves of each pair get identical data, but one pin is inverted.
        hstx_ctrl_hw->bit[bit    ] = lane_data_sel_bits;
        hstx_ctrl_hw->bit[bit + 1] = lane_data_sel_bits | HSTX_CTRL_BIT0_INV_BITS;
    }

    for (int i = 12; i <= 19; ++i) {
        gpio_set_function(i, 0); // HSTX
    }

    static_assert(count_of(vactive_line) == line_commands, "active line command count");
    for (unsigned y = 0; y < draw_height; ++y) {
        memcpy(frame[y].commands, vactive_line, sizeof vactive_line);
    }
    memcpy(color_bars.commands, vactive_line, sizeof vactive_line);

    dma_channel_config pixel_config = dma_channel_get_default_config(pixel_channel);
    channel_config_set_dreq(&pixel_config, DREQ_HSTX);
    channel_config_set_high_priority(&pixel_config, true);
    channel_config_set_irq_quiet(&pixel_config, true);
    channel_config_set_chain_to(&pixel_config, list_channel);
    dma_channel_config end_config = pixel_config;
    channel_config_set_chain_to(&end_config, rewind_channel);

    const unsigned vertical_blank = MODE_V_TOTAL_LINES - MODE_V_ACTIVE_LINES;
    const unsigned demo_top = vertical_blank + (MODE_V_ACTIVE_LINES - demo_height) / 2;
    for (unsigned y = 0; y < MODE_V_TOTAL_LINES; ++y) {
        LineTransfer *entry = &transfers[y];
        entry->control = (y + 1 == MODE_V_TOTAL_LINES ? end_config : pixel_config).ctrl;
        entry->write_address = (uintptr_t)&hstx_fifo_hw->fifo;
        if (y < vertical_blank) {
            const bool vsync = y >= MODE_V_FRONT_PORCH && y < MODE_V_FRONT_PORCH + MODE_V_SYNC_WIDTH;
            entry->read_address = (uintptr_t)(vsync ? vblank_line_vsync_on : vblank_line_vsync_off);
            entry->count = count_of(vblank_line_vsync_off);
        } else {
            const ActiveLine *line = y >= demo_top && y < demo_top + demo_height
                ? &frame[(y - demo_top) / NAWSERVER_DEMO_HDMI_SCALE] : &color_bars;
            entry->read_address = (uintptr_t)line;
            entry->count = sizeof *line / sizeof(uint32_t);
        }
    }

    // Each descriptor writes DMA alias 3 and triggers one scanline.
    // The final scanline chains to the rewind channel, which starts the next frame.
    dma_channel_config list_config = dma_channel_get_default_config(list_channel);
    channel_config_set_write_increment(&list_config, true);
    channel_config_set_ring(&list_config, true, 4);
    channel_config_set_high_priority(&list_config, true);
    channel_config_set_irq_quiet(&list_config, true);
    dma_channel_hw_t *pixels = dma_channel_hw_addr(pixel_channel);
    dma_channel_configure(list_channel, &list_config, &pixels->al3_ctrl,
                          transfers, sizeof(LineTransfer) / sizeof(uint32_t), false);

    first_transfer = (uintptr_t)transfers;
    dma_channel_config rewind_config = dma_channel_get_default_config(rewind_channel);
    channel_config_set_read_increment(&rewind_config, false);
    channel_config_set_high_priority(&rewind_config, true);
    dma_channel_hw_t *list = dma_channel_hw_addr(list_channel);
    dma_channel_configure(rewind_channel, &rewind_config, &list->al3_read_addr_trig,
                          &first_transfer, 1, false);
    irq_set_exclusive_handler(DMA_IRQ_1, frame_complete);
    dma_channel_set_irq1_enabled(rewind_channel, true);
    irq_set_enabled(DMA_IRQ_1, true);
    dma_channel_start(list_channel);
    return true;
}

uint32_t compact_hdmi_frames(void)
{
    return hdmi_frames;
}
