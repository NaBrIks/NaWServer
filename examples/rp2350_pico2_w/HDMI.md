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

The Pico 2 W runs a single HDMI application at physical Flash offset
`0x080000`. NaBootloader reserves 3084 KiB for the application and the
last 500 KiB at `0x383000` for LittleFS. The ROM partition table occupies
the first sector. Wi-Fi profiles live in the shared NVS. Use the loader's
Wi-Fi service for ordinary updates.

The HDMI build serves the dashboard assets from flash. After startup, the
monitor shows a scene and the USB log reports the board's IP address.

## Browser controls

Open `http://<DEVICE_IP>/#video`. The default output is 640×480 at 59.52 Hz.
Choose a scene using its illustrated button. Pick a size preset, enter width
and height, or drag the point
on the size diagram. The boundary combines scanout limits and video memory
for the selected format and rendering mode. The expand icon opens the same
diagram almost edge to edge. The dot grid follows logical pixels, thinning
out as needed to stay legible. Arrow keys move width by 32 pixels or height
by one pixel. Press Esc to close the editor.

**Scene larger than HDMI** unlocks logical dimensions up to 2016×1023,
within the selected mode's video memory budget. HDMI uses its current
timing and shows a centered, DMA-aligned window of the scene. Turning the
option off fits the scene back into the active timing.

The board applies size changes as you drag. While a change is pending, the
browser keeps the latest position and submits it after confirmation. The
matrix shows the size and memory cost that each supported combination will use.
If the requested size exceeds the budget, clicking the cell switches the mode
and selects the largest smaller size that preserves the aspect ratio to the
nearest pixel. The minimum scene size is 128×64, with a 32-pixel width step.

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

Eight scene buttons open flight instruments and radar, live system metrics,
a display test chart, a color wheel and gradients, a moving spiral, a 3D cube,
two mountain flights, and a Nixie clock.
The [scene descriptions](scenes/) are packed into CBOR at build time and
loaded by LVGL on the board. The animation asset is
[Magic Spiral by Edo 555, public domain](https://commons.wikimedia.org/wiki/File:MagicSpiral.gif),
converted to ten 48×28 RGB565 frames.

HDMI metrics are published in `data.video` on `/ws` and in the initial HTTP
summary. `GET /api/rp/video` reads the configuration and counters.
`POST /api/rp/video` accepts CBOR fields `width`, `height`, `format`, `mode`,
`scene`, and `refresh_hz`. Commands are queued and acknowledged by the
resulting status. Set the optional boolean field `allow_crop` to true to
allow a scene larger than scanout. The Pico profile admits one shared web
client and uses
WebSocket for live telemetry. See the [build flags](../../docs/readme_build_flags.md)
and [hardware verification](verification.md#hdmi).

## System screen

The HDMI **System** scene samples the two CPU cores once per second
and retains the last 30 samples. The plots share a 0–100% scale.
Memory bars show used capacity for the FreeRTOS heap and video arena.
The newlib heap has a third column at widths of 300 pixels and above.
The layout compacts for small resolutions.

## 3D cube

Select **3D** and switch between **Solid** and **Wireframe** in the browser.
The HDMI overlay shows cube render FPS, and the footer shows the active
pixel format, buffer mode and logical resolution. The cube rotates at a
rate derived from elapsed time.

The renderer shades visible faces with a fixed light direction in RGB332,
RGB565 and XRGB8888. RGB121 uses fixed face colors, L8 uses luminance, and
I1 and Gray2 use ordered dithering. The cube writes to the existing LVGL
draw buffers during flush, using the same renderer for partial and
full-size draw buffers.

The video command accepts `cube_wire` as an optional boolean and can
change it while the scene runs. Status includes `cube_frames` and
`cube_fps_x10` in addition to the HDMI scanout frame counter.

### 3D hardware measurements

Pico 2 W with HDMI set to 60 Hz. Each row uses roughly two seconds of
steady rendering. CPU is the average across both cores over three
samples. Video RAM is the active buffer allocation from the fixed
116 KiB arena. The scanout counter recorded 59.1–59.9 Hz. FreeRTOS had
14,280 bytes free and newlib had about 59,100 bytes available.

| Mode | Size | Cube FPS | CPU, % | Video RAM, KiB |
| --- | ---: | ---: | ---: | ---: |
| I1 DIRECT solid | 640×480 | 29.2 | 11.3 | 75.0 |
| I1 DIRECT wire | 640×480 | 29.2 | 12.0 | 75.0 |
| I1 PARTIAL solid | 640×480 | 25.6 | 20.1 | 38.1 |
| Gray2 PARTIAL solid | 480×320 | 26.1 | 29.5 | 45.0 |
| RGB121 PARTIAL solid | 320×240 | 25.6 | 19.8 | 42.5 |
| RGB332 PARTIAL solid | 320×240 | 25.7 | 19.7 | 80.0 |
| L8 DIRECT x1 solid | 320×240 | 24.5 | 10.8 | 75.0 |
| RGB565 PARTIAL solid | 160×120 | 24.8 | 10.8 | 40.0 |
| RGB565 DIRECT solid | 160×120 | 24.9 | 9.4 | 75.0 |
| RGB565 FULL solid | 160×120 | 27.5 | 15.0 | 75.0 |
| XRGB8888 PARTIAL solid | 160×120 | 24.5 | 11.3 | 80.0 |

The renderer invalidates the union of the old and new cube bounds.
Compared with repainting the whole viewport, I1 PARTIAL at 640×480
went from 15.3 to 25.6 FPS and from 45.2% to 20.1% average CPU.
The physical monitor showed the rotating solid RGB565 cube and the FPS label.

## Mountain flight

Select **Mountains** in the scene list. RGB output shows lakes on the
valley floor, green forest slopes, gray rock, and white snow high up.
Lake surfaces are flat and clipped at the shore. Grayscale output shows
the triangulated terrain grid, with ordered dithering in I1 and Gray2.
The HUD shows completed terrain frames per second with one decimal digit
in a fixed-width field and average CPU load across both cores. The FPS
meter uses a rolling window of four samples.

The HDMI web panel shows the Pico's NTP time in UTC+05:00. The mountain
scene uses this local time for a day and night cycle. Dawn runs from
06:00 to 08:00 and dusk from 18:00 to 20:00. The sun and crescent moon
cross the sky from left to right. The scene uses midday lighting while
the Pico waits for its first NTP update. Pico uses a server supplied
by DHCP option 42, or time.google.com and pool.ntp.org if the option is absent.

The height map is fixed in world coordinates and stored in Flash. The
camera flies through the valley at a constant height with a level horizon.
The near mesh uses staggered vertices and alternating diagonals.
In the distance, extra vertices converge to the coarse triangle edges
before being dropped. Fog blends the mesh into a fixed 2D skyline. The
scene is rasterized into the current LVGL buffers.

**Mountains GNeon** is a separate mountain flight with its own height map, sky and terrain shading. It uses the same HDMI mode controls. The video status API exposes its frame count, FPS in tenths and minimum terrain clearance.

The current Wi-Fi address stays in the upper-right corner across scenes
and video mode changes. The label updates when the address changes and
shows `IP --` while the interface has no address.

## Nixie clock

Select **Clock** to show six IN-18-style tubes with glass reflections,
an anode mesh, pins, and individually shaped cathodes. Orange is the
default glow. **Glow color** changes the cathode light in RGB modes.

**Flame** controls the amount of heat emitted by the cathode. A small
integer grid per tube moves heat upward with sideways eddies and cooling.
Each lit stroke feeds that grid, so changing the digit changes the plume.
At 0% the heat simulation stops and the digits update once per second.
The six heat grids use 5,760 bytes of SRAM. The renderer composites the
effect in the current LVGL buffers.

On a large scene the lamp shader evaluates each block of output pixels
once. The six cached rows use 984 bytes of SRAM. I1 dithering stays
aligned to the output pixel grid, including across LVGL flush bands.
After each animated frame, the renderer pauses for at least the measured
time spent preparing and drawing that frame. This reserves application
loop time for Wi-Fi and the web server. HDMI scanout runs independently.

The clock uses the same NTP time as the mountain scene. Until the first
sync, the display shows elapsed uptime and identifies it as uptime.
Color and flame settings apply for the current session.

The authenticated POST /api/rp/video/neon takes a CBOR map with
color (0xRRGGBB as an integer) and flame (0–100). The reply returns
the applied values. Video status carries neon_color, neon_flame,
and neon_updates.

## Updating over Wi-Fi

The HDMI build reads Wi-Fi from the latest NaWFstore NVS record and tries
enabled profiles in their configured priority order. Output mode and scene selection live in RAM for the current session.

In **Flash / settings**, enter the update key if required and select
**Open bootloader**. The application reboots and opens /bootloader.
Choose the HDMI .bin there. The page calculates SHA-256 and shows progress.

Build.ps1 accepts -HdmiLvglPath, -NaBootloaderPath and -NaWFstorePath.
The HDMI build requires the Pico 2 W platform and web access modules
from NaBootloader and the NWF1 header
`include/NaWFstore/detail/Nwf1.hpp` from NaWFstore. The hardware build
was verified with local checkouts that provide these companion sources.

Use -UpdateKeyDirectory to supply the optional initial key. The application
and NaBootloader both read the current key from shared NVS when present.
Update-Pico.ps1 takes -DeviceUrl and -Firmware. It requests bootloader
entry, validates the loader key before transfer and waits for the updated
application. Supply -KeyFile for the loader key or -UpdateKey with a
SecureString. If the application entry uses a different key, pass its
header with -EntryKeyFile.

Pass a stored NVS profile ID as -WifiProfile to select it explicitly.
Passing 0 uses the configured priorities. Set the same profile in both
builds to keep the application and service on the same Wi-Fi network.
