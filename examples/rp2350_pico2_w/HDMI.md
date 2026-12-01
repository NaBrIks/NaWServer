# Pico 2 W and Pico DVI Sock

[Русский](HDMI.ru.md) · [Pico 2 W demo](README.md) · [Hardware results](verification.md#hdmi)

This lab runs LVGL scenes on a monitor from a Raspberry Pi Pico 2 W with a
Pico DVI Sock. HSTX and DMA generate the display signal. NaWServer serves
the control panel over Wi-Fi. Use it to compare formats and buffering
strategies under a real SRAM budget, or as a starting point for a service
display or equipment dashboard.

## Build and load

Set up Pico SDK, Arm GNU, the example dependencies, and a local Wi-Fi profile
using the [Pico 2 W build instructions](README.md#среда-и-сборка). The checked
build uses LVGL 9.6.0, [NaCBORUIforLVGL](https://github.com/NaBrIks/NaCBORUIforLVGL/tree/f0136e3),
and TinyCBOR from `espressif/cbor` `0.6.1~4`. Run `npm ci` at the repository
root to install the shared dashboard dependencies.

Run the build from the example directory. Point it at an LVGL source tree
containing `lvgl.h`, for example `examples/s3_style_lab/managed_components/lvgl__lvgl`
inside NaCBORUIforLVGL.

```powershell
.\Build.ps1 -HdmiLvglPath '<path-to-lvgl>'
```

For separate checkout layouts, set `NAWSERVER_DEMO_RP_HDMI_LVGL_PATH`,
`NAWSERVER_DEMO_RP_NACBORUI_PATH`, and `NAWSERVER_DEMO_RP_TINYCBOR_PATH`
in CMake. Point the last option at the TinyCBOR sources containing `cbor.h`.
Node.js builds the dashboard and packs the scenes on the development computer.

The HDMI image uses the [Pico A/B flash layout](../compact/rp/README.md#exact-flash-layout).
Review the layout before a first installation on a dedicated board. The
partition table occupies the first flash sector. For an ordinary update,
verify the USB serial and put the board in BOOTSEL. This command targets
the installed slot B at `0x100000..0x1FEFFF`. LittleFS and the settings
journal occupy separate partitions.

```text
picotool partition info --ser <USB_SERIAL>
picotool load -p 1 -x build/hdmi/nawserver_pico2_w.slot.uf2 --ser <USB_SERIAL>
```

The HDMI build serves the dashboard assets from flash. After startup, the
monitor shows a scene and the USB log reports the board's IP address.

## Browser controls

Open `http://<DEVICE_IP>/#video`. The default output is 640×480 at 59.52 Hz.
Choose a scene or a size preset, enter width and height, or drag the point
on the size diagram. The boundary combines scanout limits and video memory
for the selected format and rendering mode. The expand icon opens the same
diagram in a bigger panel. Press Esc to close it.

The board applies size changes as you drag. While a change is pending, the
browser keeps the latest position and submits it after confirmation. The
matrix compares the memory cost of each format and mode for the same size.

## Scanout and SRAM

The HDMI refresh field sets a nominal 20–60 Hz. The pixel clock stays at
25 MHz. The firmware picks the largest supported timing profile for the
requested rate.

| Requested Hz | HDMI output |
| --- | --- |
| 20–25 | 1280×720 |
| 26–46 | 720×576 |
| 47–60 | 640×480 |

The panel displays the calculated refresh rate alongside the output resolution.
The tested monitor lost the picture below 50 Hz. At a fixed refresh,
changing the scene size, pixel format, or buffering keeps HDMI timing active.
If both frame allocations fit within the video arena, scanout holds the
previous image until the new one is ready. Overlapping allocations may show
black frames while synchronization continues.

Available formats are I1, Gray2, RGB121, RGB332, L8, RGB565, and XRGB8888.
The matrix identifies the formats for which LVGL can draw directly into the
scanout buffer. PARTIAL uses one complete scanout frame and a draw strip
of up to eight rows. DIRECT and FULL use two complete buffers. DIRECT ×1
shares a single frame between LVGL and DMA. At 1280×720 and 20 Hz, I1 PARTIAL
uses 116,488 of the 118,784 bytes reserved for video. The SRAM map attributes
all 520 KiB to video, DMA, FreeRTOS, newlib, and other allocations.

## Scenes and API

The included scenes show flight instruments and radar, live system metrics,
a display test chart, a color wheel and gradients, and a moving spiral.
The [scene descriptions](scenes/) are packed into CBOR at build time and
loaded by LVGL on the board. The animation asset is
[Magic Spiral by Edo 555, public domain](https://commons.wikimedia.org/wiki/File:MagicSpiral.gif),
converted to ten 48×28 RGB565 frames.

HDMI metrics are published in `data.video` on `/ws` and in the initial HTTP
summary. `GET /api/rp/video` reads the configuration and counters.
`POST /api/rp/video` accepts CBOR fields `width`, `height`, `format`, `mode`,
`scene`, and `refresh_hz`. Commands are queued and acknowledged by the
resulting status. The Pico profile admits one shared web client and uses
WebSocket for live telemetry. See the [build flags](../../docs/readme_build_flags.md)
and [hardware verification](verification.md#hdmi).
