# Example, fixture and tool flags

[Русский](readme_build_flags_profiles_ru.md) · [Library build flags](readme_build_flags.md)

These settings belong to the shipped examples, fixtures and tools. `NAWSERVER_DEMO_*` names are outside the library contract. Supply wrapper-only options to `Build.ps1` as PowerShell parameters. A cache setting or preprocessor definition takes effect only in the project that consumes it. SDK settings and dependencies remain platform-owned.

## Compact ESP / Pico / host

Sources: [Compact ESP](../examples/compact/esp/main/CMakeLists.txt), [ESP build wrapper](../examples/compact/esp/Build.ps1), [Compact Pico](../examples/compact/rp/CMakeLists.txt), [Compact host](../examples/compact/host/CMakeLists.txt), [runtime sizing](../examples/compact/common/demo.cpp).

| Setting | Context and default | Purpose and memory |
| --- | --- | --- |
| `NAWSERVER_DEMO_STATUS_WS` | `OFF` / `0` | Selects WebSocket instead of SSE for Compact status. The Compact host project builds both variants as separate targets. |
| `NAWSERVER_DEMO_COMPACT_VERSION` | `0.1.0-compact` | ESP image identity in the app descriptor. The build wrapper exposes it as `-Version`. It does not enable a protocol or allocate a pool. |
| `NAWSERVER_DEMO_TX_MEMORY_MODE` | `0` | `0` allocates payload on demand, `1` preallocates all heap blocks at startup, `2` reserves a static payload arena. In modes 1/2 the payload reservation is block count × block bytes; the default dimensions give 4 KiB. Metadata is separate. |
| `NAWSERVER_DEMO_TX_EXECUTOR` | `0` (ESP) | `0` is the dedicated TX task, `1` services TX cooperatively. This changes task memory, not queue payload capacity. The measured README profiles normally choose cooperative TX irrespective of this setting. |
| `NAWSERVER_DEMO_TX_METADATA_MODE`, `NAWSERVER_DEMO_TX_METADATA_STATIC_BYTES` | `0`, `2048` B | Mode `0` uses the allocator, `1` reserves a static arena of the specified size (256–65536 B), `2` places metadata strictly in S3 PSRAM. Pico offers modes 0/1. The arena must fit the connection/job tables. |
| `NAWSERVER_DEMO_TX_INTERNAL_ONLY`, `NAWSERVER_DEMO_TX_PAYLOAD_PSRAM` | ESP: `1`, `0` | Keep TCP/TX allocations internal by default in the ESP fixture. The second flag places TX payload strictly in S3 PSRAM and cannot be combined with static payload mode. PSRAM changes placement; account for total allocation and internal SRAM separately. |
| `NAWSERVER_DEMO_TX_BLOCKS`, `NAWSERVER_DEMO_TX_BLOCK_BYTES` | `4`, `1024` B | Wrapper/Pico ranges are 2–12 blocks and 768–4096 B per block, with size divisible by 16. Their product caps payload bytes. Set a block size that fits a complete SSE frame when using that transport. |
| `NAWSERVER_DEMO_HTTP_JOBS`, `NAWSERVER_DEMO_CONNECTIONS` | `2`, `4` | Concurrent managed HTTP jobs and accepted connections. Wrapper/Pico: 2–8 jobs; connections cover jobs + 2 streams and are at most 12. Extra jobs allow more 1 KiB headers, 1 KiB response bodies and independent response headers on demand, plus tables and request bodies. |
| `NAWSERVER_DEMO_INGRESS_SLOTS` | ESP `2` (1–12) | Prepares incoming header slots, separate from the HTTP job cap. In the Compact profile, each slot uses a 1024 B header workspace plus parser/control metadata. |
| `NAWSERVER_DEMO_UPLOAD_TIMEOUT_MS` | `120000` ms; Pico cache `600000` ms | Total exchange/firmware-upload deadline in Compact. Increase for a slower controlled transfer while retaining the separate inactivity bound; no equal-sized buffer. |

For example, a Compact C3 sizing build keeps lazy TX and caps the queue to three 1024 B blocks. The wrapper requires the project's existing SDK:

```powershell
./examples/compact/esp/Build.ps1 -Target esp32c3 -NAWSERVER_DEMO_MEMORY_PROFILE tight `
  -NAWSERVER_DEMO_TX_BLOCKS 3 -NAWSERVER_DEMO_TX_BLOCK_BYTES 1024
```

## Compact ESP measurements and diagnostics

| Setting | Context and default | Purpose and memory |
| --- | --- | --- |
| `NAWSERVER_DEMO_MEMORY_PROFILE` | `baseline` (Build.ps1) | `lowmem` and `tight` reduce Wi-Fi/lwIP pools, socket count, TCP windows and mailbox capacity. `readme` fixes the SDK settings used for the README benchmark. Select an isolated build directory per profile. |
| `NAWSERVER_DEMO_README_PROFILE` | `0` | `0` runs the regular Compact demo; `1`/`2`/`3` use the separate Mini/Normal/Max benchmark (HTTP + 0/3/6 WS endpoints in use, and 0/0/4 SSE connections). Profile limits replace individual knobs where the fixture fixes them. |
| `NAWSERVER_DEMO_PSRAM`, `NAWSERVER_DEMO_PSRAM_PROFILE` | `off`, `caps` (Build.ps1) | `on` is for the Compact S3 octal PSRAM profile. `caps` selects explicit-capability allocations; `wide` permits general `malloc` to use PSRAM. Both overlays leave direct Wi-Fi/lwIP PSRAM allocation disabled. Compare internal SRAM, PSRAM and SDK settings separately. |
| `NAWSERVER_DEMO_MAIN_STACK` | `8192` B (Build.ps1) | `6144` is an isolated lower-main-stack test: it reserves 2048 B less for main. This does not change the Compact HTTP worker's 8192 B stack. |
| `NAWSERVER_DEMO_CPU_STATS`, `NAWSERVER_DEMO_CPU_SAMPLE_INTERVAL_MS` | `1`, `1000` ms | ESP platform compile definitions. Turning off sampling removes its per-instance mutex/counters plus code; no sample-buffer heap growth. Interval must be positive. |
| `NAWSERVER_DEMO_STACK_DIAGNOSTICS`, `NAWSERVER_DEMO_MEMORY_SAMPLER` | `OFF` | USB worker stack watermarks and internal/PSRAM samples, respectively. These add diagnostics and can perturb timing; do not use them as a clean baseline. |
| `NAWSERVER_DEMO_MEMORY_PROBE`, `NAWSERVER_DEMO_MEMORY_BREAKDOWN`, `NAWSERVER_DEMO_MEMORY_TRACE` | `OFF` | Select at most one startup fixture from probe/breakdown. Trace requires breakdown and an isolated build. It adds 256 × `sizeof(heap_trace_record_t)` of static trace storage, plus SDK instrumentation. These builds may link IDF HTTPD as a measurement baseline only. |
| `NAWSERVER_DEMO_MEMORY_LINK_PROFILE` | `0` | Linker-only comparison: `0` ordinary, `1` network, `2` SDK HTTPD reference, `3` plain NaWServer HTTP, `4` managed HTTP/TX. Nonzero benchmark artifacts are not deployment images or supported library backends. |
| `NAWSERVER_DEMO_ASYNC_PROBE` | `OFF` | Requires README profile 3. Adds periodic application interference and measurement endpoints. Adds 3072 B of task stack per core, instrumentation and about 64 KiB of immutable Flash data in the recorded build. [Workload measurements](readme_async_workload_ru.md). |
| `NAWSERVER_DEMO_FULL_STOP_PROBE`, `NAWSERVER_DEMO_NATIVE_ACCEPT_DIAGNOSTICS`, `NAWSERVER_DEMO_TX_BULK_PROBE` | `OFF` | Stop/restart requires memory probe or sampler; native accept counters require sampler; TX bulk is defined for S3/SSE and increases fixture I/O slice and copied response capacity to 4096 B. |

**Measured scale.** With ESP-IDF 5.5.6 on C3/S3 and PSRAM off, benchmark profile 1 used about 19 KiB of heap at HTTP startup, and profiles 2/3 used about 32–41 KiB. Those are complete profiles with different limits and routes. A separate matched comparison found that the dedicated TX task cost 4484 B more dynamic SRAM at idle than cooperative servicing, with identical static sections. Separate linker fixtures showed about +89/+77 KiB mapped Flash and +1.7/+1.5 KiB static SRAM on C3/S3 for networking → plain NaWServer HTTP. These figures are reference points for those builds. [Profiles](readme_profile_benchmarks_ru.md) · [Heap and linker results](../examples/compact/MEMORY_BRICKS_RU.md)

## Full demos

Source defaults: [shared demo key profile](../examples/common/demo_key_config.hpp), [Showcase](../examples/showcase/main/CMakeLists.txt), [full Pico example](../examples/rp2350_pico2_w/CMakeLists.txt).

| Setting | Context and default | Purpose and memory |
| --- | --- | --- |
| `NAWSERVER_DEMO_API_KEYS` | `NAWSERVER_API_KEYS && NAWSERVER_AUTH && NAWSERVER_CLIENT_QUOTAS` | Connects the full-demo key management and admission policy. Application example, not an alternative name for the library module. |
| `NAWSERVER_DEMO_SHARED_CLIENTS`, `NAWSERVER_DEMO_SHARED_HTTP`, `NAWSERVER_DEMO_BOOTSTRAP_HTTP` | `2`, `3`, `3` before profile overrides | Shared page profiles, HTTP quota per profile and bootstrap quota. Showcase C3 and full Pico choose one shared page, other Showcase builds default to two. Quotas describe policy; physical reserve is set separately below. |
| `NAWSERVER_DEMO_HTTP_RESERVED_REQUESTS`, `NAWSERVER_DEMO_HTTP_INITIAL_REQUESTS`, `NAWSERVER_DEMO_HTTP_MAXIMUM_REQUESTS` | `reserved`, `initial`, `max` | With demo key policy: `reserved = API_KEYS_MAX + bootstrap`, `initial = reserved`. Otherwise `reserved=0`, `initial=2`. Default `max = initial + shared_clients + 1`; full Pico pins 10. Prepared workspace memory scales with `initial`; growth is bounded by `max` and the buffer budget. |
| `NAWSERVER_DEMO_HTTP_BODY_BYTES`, `NAWSERVER_DEMO_LED_GPIO` | `1024` B, `-1` | Limit the full demo's request body and select its optional LED pin. `-1` disables LED hardware use. A body limit bounds admitted data, not a new permanent global pool. |

`NAWSERVER_DEMO_WIFI_SSID` and `NAWSERVER_DEMO_WIFI_PASSWORD` are supplied through the local credential header of examples that accept it. Some LCD variants use `NAWSERVER_DEMO_LCD7_WIFI_SSID` and `NAWSERVER_DEMO_LCD7_WIFI_PASSWORD`. For NaWFstore profiles follow the example's setup. `NAWSERVER_DEMO_WIFI_PREFER_WPA3` selects WPA3 over WPA2 on Compact Pico (example value `0`). `NAWSERVER_DEMO_OBS_ADDRESS` and `NAWSERVER_DEMO_OBS_PORT` are private OBS fixture inputs, independent of `WSClient`. The fixture defaults to an empty address and port `4455`. These settings do not reserve any NaWServer buffer pool. [Compact ESP setup](../examples/compact/esp/README.md) · [OBS fixture](../examples/ws_client/esp_obs/README.md)

## Pico profile settings

| Setting | Context and default | Purpose and memory |
| --- | --- | --- |
| `NAWSERVER_DEMO_RP_RTOS_HEAP_BYTES`, `NAWSERVER_DEMO_RP_LWIP_HEAP_BYTES` | `163840`, `32768` B | Separate FreeRTOS and lwIP heap regions in Compact Pico. Sizes reserve RAM close to the given capacities and are not interchangeable with available C++ heap. |
| `NAWSERVER_DEMO_RP_PBUF_POOL_SIZE`, `NAWSERVER_DEMO_RP_TCP_SEGMENTS`, `NAWSERVER_DEMO_RP_TCP_PCB_COUNT`, `NAWSERVER_DEMO_RP_NETCONN_COUNT` | `24`, `48`, `12`, `16` | Fixed SDK packet, segment, PCB and netconn entry counts. Larger counts require more SDK pool RAM (count × aligned entry size). Netconn count also bounds application connections and sets the library's lwIP wait capacity. |
| `NAWSERVER_DEMO_RP_TASK_DIAGNOSTICS`, `NAWSERVER_DEMO_RP_STARTUP_MEASURE`, `NAWSERVER_DEMO_RP_NO_WEB_BASELINE`, `NAWSERVER_DEMO_RP_PROBE_CYCLES` | `OFF`, `OFF`, `OFF`, `1` | Compact Pico diagnostics: task watermarks, startup snapshots, no-web linker baseline, and repeat count for the stop/restart probe (1–5). Task diagnostics add static accounting. The no-web build is for comparison. |
| `NAWSERVER_DEMO_RP_LVGL_PATH` | Empty | Set an LVGL source tree to enable Compact HDMI for Pico 2 W with Pico DVI Sock. Compact uses a 125 MHz system clock and a 24 KiB LVGL heap. No HDMI code, LVGL or display buffers are linked when the path is empty. [Scanout license](../examples/compact/rp/LICENSE.pico-examples.txt) |
| `NAWSERVER_DEMO_HDMI_SCALE` | `2` | Compact HDMI only. `2` draws at 320×80 and doubles pixels for the 640×160 picture area. `1` draws at 640×160. Include about 67 or 124 KiB, respectively, for scanline, DMA and drawing buffers, plus the 24 KiB LVGL heap. Full HDMI timing remains 640×480. |
| `NAWSERVER_DEMO_RP_HDMI_LVGL_PATH`, `NAWSERVER_DEMO_RP_NACBORUI_PATH`, `NAWSERVER_DEMO_RP_TINYCBOR_PATH` | LVGL path empty | Set the first path to build the full Pico HDMI application for the NaBootloader application partition. The other paths select the scene dependencies. Both Pico HDMI builds set the demo-local `NAWSERVER_DEMO_RP_HDMI=1`. Flash and RAM costs vary with the scene and video mode. [Full HDMI setup and measurements](../examples/rp2350_pico2_w/HDMI.md) |
| `NAWSERVER_DEMO_LITTLEFS_PATH`, `NAWSERVER_DEMO_WIFI_CONFIG_DIR` | Demo-local dependency/header directories | Choose existing LittleFS sources and a private Wi-Fi configuration header for Compact Pico. These are CMake paths, not library preprocessor switches. |
| `NAWSERVER_DEMO_RP_BOUNDED_WIFI_WAIT`, `NAWSERVER_DEMO_FILE_READERS` | `OFF`, `2` | Full Pico only. The former is an experimental CYW43 wait probe; the supported RTOS profile uses the normal driver. The latter bounds file readers with one static `AssetReader` context per slot; budget storage and live file handles separately. |

`NAWSERVER_PICO_HTTP_STACK_WORDS`, `NAWSERVER_PICO_TX_STACK_WORDS`, `NAWSERVER_PICO_STREAM_STACK_WORDS` and `NAWSERVER_LWIP_SOCKET_COUNT` are covered by the [library reference](readme_build_flags.md). The Compact Pico project's CMake passes these to the library.

## Tests and tools

| Setting | Context and default | Purpose and memory |
| --- | --- | --- |
| `NAWSERVER_HOST_TCP_MANAGED` | `host/`, `ON` | Selects the managed engine in the host suite and tests that include it. Standalone library consumers use `NAWSERVER_TCP_MANAGED` or factory `MANAGED`. |
| `NAWSERVER_MCP`, `NAWSERVER_JSON_BOUNDED`, `NAWSERVER_JSON_YYJSON`, `NAWSERVER_JSON_RAPIDJSON` | `host/`, all `OFF` | Set MCP and exactly one reader to `ON`. Its numeric limits and optional reuse targets are described in the library reference. Root standalone CMake does not consume these cache switches. |
| `NAWSERVER_JSON_BACKEND` | `tools/mcp`, `tools/json_bench`, `bounded` | Tools accept `bounded`, `yyjson` or `rapidjson`. This cache selector is separate from the IDF choice. A link to an existing backend does not turn on the production MCP endpoint. |
| `NAWSERVER_BENCH_EXISTING_YYJSON`, `NAWSERVER_BENCH_EXISTING_RAPIDJSON` | JSON bench, `OFF` | Enable at most one to model an application already using that reader. Its Flash result tests shared linkage, not the standalone marginal cost of adding the reader. |
| `NAWSERVER_BUILD_WIRE_FUZZERS` | `tests/`, `OFF` | Build isolated HTTP/WS fuzz executables with Clang libFuzzer/ASan/UBSan. Diagnostic binaries and instrumentation have no firmware RAM/Flash cost. |
| `NAWSERVER_WS_CLIENT_TESTS` | `examples/ws_client/`, `OFF` | Build the WS client and shared-wire test targets. It does not enable WSS. `tests/tls_client` and `tests/tls_server` are separate projects using their respective `NAWSERVER_TLS_CLIENT` or `NAWSERVER_TLS_SERVER` cache flag, each `OFF` by default. |
| `NAWSERVER_DEMO_PROFILE_TEST_OUTPUT` | Minimal profile metadata script | Required output directory for the CMake script that generates HTTP-test board metadata. No firmware feature; use an ignored build directory. |

Example JSON benchmark configuration in a separate build directory:

```text
cmake -S tools/json_bench -B local/json-bench -DNAWSERVER_JSON_BACKEND=rapidjson
```

Fixture environment inputs such as `NAWSERVER_DEMO_MONITOR_URL`, `NAWSERVER_C6_URL`, `NAWSERVER_SOURCE_ADDRESS`, `NAWSERVER_BROWSER_EXECUTABLE` and `NAWSERVER_TEST_ASSET_ROOT` do not change the compiled library. Build tools may separately discover Node or Go. `NAWSERVER_TEST_TCP`, `NAWSERVER_JSON_BENCH_HOST`, `NAWSERVER_HTTP_TEST_ASSETS` and computed CMake names such as `NAWSERVER_DEMO_HTTP_TEST_BOARD`, `NAWSERVER_DEMO_STREAM_EXCLUDE` and `NAWSERVER_DEMO_TX_ALIGNMENT_REMAINDER` belong to test/build implementation. Historical experiments and measurements do not add supported settings.
