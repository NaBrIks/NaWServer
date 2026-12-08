# NaWServer build flags and compile-time limits

[Русский](readme_build_flags_ru.md) · [Flash and RAM per feature](readme_build_flags_memory.md) · [Demo and tool flags](readme_build_flags_profiles.md)

Use this reference for library configuration. Defaults below are the source defaults. Example and product profiles may override them. The memory reference gives the measurement platform, baseline and what the numbers include.

## Select the build entry point

| Entry point | Where to set options |
| --- | --- |
| Root CMake project | Set the `NAWSERVER_*` **CMake cache options** in the feature table using `cmake -D`. Link `NaWServer::NaWServer`. |
| CMake embedding | Include `cmake/NaWServer.cmake` and call `nawserver_add_library(target …)`. For a client-only target use `cmake/NaWServerWSClient.cmake` and `nawserver_add_wsclient(target …)`. Pass the factory arguments in the table directly to the function. Root-project cache options do not configure an independently called factory. |
| ESP-IDF component | Select the NaWServer menu in menuconfig, or set the generated `CONFIG_NAWSERVER_*` entries in the application's `sdkconfig.defaults`. An existing `sdkconfig` may override defaults. |
| Repository host harness and tools | Build `host/` or the specific tool directory. These are separate CMake projects with their own options. See [demo and tool flags](readme_build_flags_profiles.md). |

Use the target's exported compile definitions. A **C++ definition** passed with `target_compile_definitions` affects code compiled with it. It does not edit CMake's source list or SDK dependencies. When changing a numeric definition on a public type, build the library and every consumer with the same value. Rebuild when changing ABI-affecting limits.

The root CMake `NAWSERVER_PLATFORM` is empty by default. Windows and Linux are detected; pass `pico` in a configured Pico SDK build. The factories take `PLATFORM windows|linux|pico` with the same auto-detection. ESP-IDF selects its own adapter independently. See the [portable build guide](readme_portable_build_ru.md).

## Feature switches

The IDF column gives Kconfig defaults when dependencies are satisfied. `y/n` correspond to ON/OFF. The direct full factory always creates the HTTP server.

| Root CMake option | Root default | ESP-IDF entry and default | Direct CMake factory | Purpose and when to use it |
| --- | --- | --- | --- | --- |
| `NAWSERVER_SERVER` | ON | `CONFIG_NAWSERVER_SERVER=y` | `nawserver_add_library` | Incoming HTTP/1.1 and the server runtime. Set OFF for an outgoing-only program. With both server and WSClient disabled, root CMake exports an interface target. |
| `NAWSERVER_WEBSOCKET` | ON | `CONFIG_NAWSERVER_WEBSOCKET=y`, needs server | `NO_WEBSOCKET` to omit | Incoming WebSocket endpoints. Use for a long-lived, bidirectional session. Independent of the outgoing client. |
| `NAWSERVER_SSE` | ON | `CONFIG_NAWSERVER_SSE=y`, needs server | `NO_SSE` to omit | Server-to-client events over HTTP. Use for dashboards, status or progress. The application creates and starts the SSE adapter when needed. |
| `NAWSERVER_TCP_MANAGED` | ON | `CONFIG_NAWSERVER_TCP_MANAGED=n`, needs server | `MANAGED` to include; direct factory default OFF | Compiles managed HTTP workspaces, sliced I/O and bounded keep-alive. Set `TcpOptions.http_memory`, `managed` and `keep_alive` at runtime. The switch alone does not start a pool or enable keep-alive. |
| `NAWSERVER_AUTH` | ON | `CONFIG_NAWSERVER_AUTH=y`, needs server | `NO_AUTH` to omit | Builds authentication providers. Use with protected routes or application-managed principals. Protected routes still require a valid principal; the flag does not make them public. |
| `NAWSERVER_CLIENT_QUOTAS` | ON | `CONFIG_NAWSERVER_CLIENT_QUOTAS=y`, needs server | `NO_CLIENT_QUOTAS` to omit | Allows the application's early quota policy to distinguish clients and reserve admission capacity. Configure the middleware and its tables explicitly. Quotas are independent of authentication and managed buffers. |
| `NAWSERVER_API_KEYS` | ON with full target | `CONFIG_NAWSERVER_API_KEYS=y`, independent of server | `NO_API_KEYS` to omit | Bounded persistent key store, with platform storage where provided. Opt out if the program never creates or checks persistent keys. Disabling the store does not disable authentication or quotas. The root client-only factory excludes the store; set the IDF flag to n explicitly for the same profile. |
| `NAWSERVER_WS_CLIENT` | OFF | `CONFIG_NAWSERVER_WS_CLIENT=n` | `WS_CLIENT` on full target, or `nawserver_add_wsclient` alone | Outgoing WebSocket. Use when the application dials a peer. The application owns connection scheduling, RX/handshake/TX buffers and reconnect policy. |
| `NAWSERVER_TLS_SERVER` | OFF | `CONFIG_NAWSERVER_TLS_SERVER=n`, needs server | `TLS_SERVER` | Accept HTTPS, WSS and SSE over HTTPS. Supply a matching server PEM/DER certificate and key, choose the secure transport and configure handshake/session caps. Use direct TX mode. |
| `NAWSERVER_TLS_CLIENT` | OFF | `CONFIG_NAWSERVER_TLS_CLIENT=n`, needs WSClient | `TLS_CLIENT`; full factory also needs `WS_CLIENT` | Outgoing WSS with mandatory trusted CA and peer name. Client identity is optional. Set TLS options on the endpoint; failure is reported without a plaintext retry. The two TLS roles are independent. |
| `NAWSERVER_MCP` | Not a root option | `CONFIG_NAWSERVER_MCP=n`, needs server | Host harness option, not a factory argument | Local JSON-RPC tool endpoint. Enable with exactly one JSON reader and supply a tool registry plus workspace/output buffers. No MCP endpoint or JSON reader is selected by the root CMake build. |

Examples from the library root:

```sh
cmake -S . -B local/build-http -DNAWSERVER_WEBSOCKET=OFF -DNAWSERVER_SSE=OFF -DNAWSERVER_API_KEYS=OFF
cmake -S . -B local/build-wss-client -DNAWSERVER_SERVER=OFF -DNAWSERVER_WS_CLIENT=ON -DNAWSERVER_TLS_CLIENT=ON
cmake -S host -B local/build-mcp -DNAWSERVER_MCP=ON -DNAWSERVER_JSON_BOUNDED=ON
```

Examples are configurations, not universal minimums. For an IDF WSS-only profile select WSClient and client TLS, disable the HTTP server and API keys. Include the SDK `mbedtls` component in the firmware graph, enabling the TLS role used. Windows/Linux use the Mbed TLS CMake package; Pico uses the SDK's `pico_mbedtls` target. See [server TLS](readme_tls_server_ru.md) and [WSClient](readme_ws_client_ru.md).

`NAWSERVER_API_KEYS=0` is the generated C++ gate. When using custom build integration, remove the omitted source files and platform dependency as well. Use the cache/Kconfig/factory entries above for standard builds. Disabling a compiler gate is not a recommended substitute for the build option.

## Managed buffers and workers

Values are bytes unless a row says otherwise. For ESP-IDF the left column gives the actual sdkconfig name; for C++ overrides, use the explicitly listed definition. Capacities are limits or defaults for real allocations, not a promise of allocation when the module is merely compiled.

| ESP-IDF entry / C++ override | Default and IDF range | Change it when… |
| --- | --- | --- |
| `CONFIG_NAWSERVER_TCP_MANAGED_HEAD_BYTES` / `NAWSERVER_TCP_MANAGED_HEAD_BYTES` | 1024; 128–8192 | A managed slot needs a larger header, for example several application headers. Sets `TcpManagedOptions.header_bytes`. |
| `CONFIG_NAWSERVER_TCP_MANAGED_RESPONSE_BYTES` / `NAWSERVER_TCP_MANAGED_RESPONSE_BYTES` | 4096; 256–65536 | A managed slot needs a larger **copied** reply. Prefer immutable or streamed replies for large resources. Sets `response_body_bytes`. |
| `CONFIG_NAWSERVER_TCP_MANAGED_STREAM_BYTES` / `NAWSERVER_TCP_MANAGED_STREAM_BYTES` | 16384; 4096–65536 | The managed WS input/callback/output needs a larger arena per client. IDF exposes it only with managed + server WS. Sets `stream_bytes_per_client`. |
| `NAWSERVER_TCP_MANAGED_BODY_BLOCK_BYTES` | 1024, C++ | Choose the default temporary body block for managed receiving; set `request_body_block_bytes` per backend to tune it. |
| `NAWSERVER_HTTP_BODY_BLOCK_BYTES` | 1024, C++ | Choose the route's default streaming block size; change it via `HttpBodyStreamOptions` for particular routes. This is separate from limits for buffered request bodies. |
| `NAWSERVER_TCP_TRANSMISSION_BLOCK_BYTES` | 5840, C++ (4 × 1460) | Set the default TX block size for `TransmissionOptions.block_bytes`. Queue activation, payload/metadata budget, initial blocks, step and backpressure are runtime settings. |
| `CONFIG_NAWSERVER_TCP_BUFFER_BYTES` / `CONFIG_NAWSERVER_SSE_BUFFER_BYTES` | 65536 / 16384; 1024–1048576 each | Change separate TCP/SSE pool ceilings. With other SDKs, change the runtime buffer options. These are requested bytes, excluding stacks, SDK networking and allocator overhead. |
| `CONFIG_NAWSERVER_TCP_MEMORY_POLICY` / `CONFIG_NAWSERVER_SSE_MEMORY_POLICY` | 0; 0–4 | Choose where the library-managed TCP/SSE buffers go: 0 system, 1 internal only, 2 PSRAM only, 3 prefer internal, 4 prefer PSRAM. The last two explicitly permit another RAM type. SDK stacks and TLS/SDK buffers are separate. |
| `CONFIG_NAWSERVER_TCP_HTTP_STACK_SIZE` | 6144, or 8192 with MCP; 4096–65536 | Adjust the ESP-IDF HTTP worker after measuring task stack high water under the actual callbacks, TLS and parser workload. Other worker roles use 4096 bytes each when started. |
| `NAWSERVER_PICO_HTTP_STACK_WORDS` / `NAWSERVER_PICO_TX_STACK_WORDS` / `NAWSERVER_PICO_STREAM_STACK_WORDS` | 3072 / 1024 / 1536 **words**, C++ | Tune the HTTP, dedicated TX and stream workers on Pico. These are 12 / 4 / 6 KiB with 32-bit stack words, plus RTOS overhead. |
| `NAWSERVER_LWIP_SOCKET_COUNT` | `MEMP_NUM_NETCONN`, C++ lwIP adapter | Ensure the adapter's poll capacity matches the SDK socket capacity; stack cost scales with `sizeof(pollfd)` per entry. The flag does not resize SDK pools. |
| `NAWSERVER_FREERTOS_MUTEX` / `NAWSERVER_MUTEX_STORAGE_BYTES` | Full Pico factory selects 1; 128 bytes per mutex storage by default | Relevant to a custom FreeRTOS port. Storage must fit the SDK's `StaticSemaphore_t`; keep the ABI uniform. Other targets use their selected native synchronization. |

Tune runtime options for one application instance before changing a compile-time default everywhere. See [buffer placement and limits](readme_buffer_memory_ru.md), [transmission](readme_unified_transmission_ru.md), and [memory costs](readme_build_flags_memory.md).

## Identity, keys and header gates

These are C++ definitions, not default CMake cache options or IDF Kconfig entries.

| Definition | Source default | Meaning and tuning |
| --- | --- | --- |
| `NAWSERVER_API_KEYS_MAX` | 4; 1–16 | Slots per store. Persistent record size is `24 + 62 × slots` bytes, with two generations and storage overhead. RAM includes live slots and temporary read/write records. Changing the slot count changes the stored format; plan to reprovision or migrate data explicitly. |
| `NAWSERVER_ADMISSION_KEY_BYTES` | 64 | Stored admission identity length per client entry. Increase only for longer validated identifiers; each affected table entry grows. |
| `NAWSERVER_ADMISSION_MAX_ACTIVE` | 32 | Number of active permits per policy object, with a fixed permit table. Distinct from listener backlog and socket limits. |
| `NAWSERVER_ADMISSION_MAX_RESERVED_KEYS` | 5 | Extra table entries for reserved identities, in addition to the shared template capacity. This does not reserve sockets or HTTP payload buffers. |
| `NAWSERVER_PAGE_ID_BYTES` | 32 | Max page-ID length, with stack scratch for header reading and combined identity. Use enough bytes for the application's nonsecret identifiers. |
| `NAWSERVER_AUTHORIZATION_MAX_BYTES` | 512 | Stack scratch is limit + 1 bytes in handlers that copy `Authorization`. Tune only as needed for the authentication scheme. |
| `NAWSERVER_HEADER_REPLY_MAX_BYTES` | 512 | Cap for early header-phase reply body; changing it does not allocate a buffer. Oversized replies are rejected. |

For a minimal ESP-IDF firmware with `CONFIG_NAWSERVER_API_KEYS=y`, add `nvs_flash`
to the application component requirements. See [API keys](readme_api_keys_ru.md)
and [admission](readme_admission_ru.md) for lifecycle and runtime policies.

## JSON and MCP limits

Choose one of `NAWSERVER_JSON_BOUNDED`, `NAWSERVER_JSON_YYJSON` and `NAWSERVER_JSON_RAPIDJSON`. IDF presents these as the choice `NAWSERVER_JSON_BACKEND` under MCP and selects bounded by default. Set one `CONFIG_NAWSERVER_JSON_*=y` in an IDF profile. The host harness defaults all three OFF and requires an explicit ON selection when MCP is enabled. For a custom CMake target call `nawserver_attach_json(target bounded|yyjson|rapidjson)`, which attaches exactly one reader plus the shared writer. Selecting a reader alone does not enable MCP.

Start with bounded for compact JSON. Select yyjson or RapidJSON when sharing the dependency with the application or when the measured performance profile warrants it. `NAWSERVER_YYJSON_TARGET` and `NAWSERVER_RAPIDJSON_TARGET` name existing compatible CMake targets for reuse. The string cache option `NAWSERVER_JSON_BACKEND` in tools is a separate entry point, not a root-project option.

IDF prepends `CONFIG_` to the symbols below. IDF ranges apply to menuconfig. The host harness accepts numeric cache overrides when MCP is on, or uses the header defaults.

| Definition | Default; IDF range | Effect |
| --- | --- | --- |
| `NAWSERVER_JSON_INPUT_BYTES` | 4096; 128–65535 | Limit on input document bytes, not a separate input buffer. HTTP's body limit must admit the request. |
| `NAWSERVER_JSON_STRING_BYTES` | 512; 16–65535 | Decoded UTF-8 bytes per string or key, after unescaping. |
| `NAWSERVER_JSON_CONTAINER_ITEMS` | 32; 1–32767 | Members/elements per container, independent of nesting. |
| `NAWSERVER_JSON_DEPTH` | 8; 1–32 | Nested containers, root is level one. More depth can use more parser/serializer stack. |
| `NAWSERVER_JSON_VALUE_CAPACITY` | 256; 8–65535 | Logical values, including object keys. For bounded, budget 8 workspace bytes per value. |
| `NAWSERVER_JSON_WORKSPACE_BYTES` | 2048 bounded / 16384 yyjson / 8192 RapidJSON; 64–1048576 | Caller-owned arena reused per endpoint, with no growing buffer. Bounded header default is `8 × NAWSERVER_JSON_VALUE_CAPACITY`; IDF keeps 2048 by default, so raise the arena explicitly if increasing the value limit there. |
| `NAWSERVER_MCP_OUTPUT_BYTES` | 2048; 256–65535 | Caller-owned buffer for a complete MCP response. Enlarge for tools or schemas that do not fit. |

Outside Kconfig the headers allow 1–65535 for input/string/item/value, 1–32 for depth and positive workspace; MCP output still requires 256–65535. The limits are independent: increasing the accepted document size does not increase the arena, response buffer or worker stack. See [JSON readers](readme_json_backends_ru.md) and their [measurements](readme_build_flags_memory.md).

## URL decoder

`NAWSERVER_URL_DECODE_BACKEND` selects `NAWSERVER_URL_DECODE_LOOKUP` (1, default) or `NAWSERVER_URL_DECODE_FROM_CHARS` (2). Set the C++ definition consistently when compiling the decoder rather than passing it as a root CMake cache option. Both implementations have the same byte-oriented contract. Lookup uses a 256-byte table; the decoder itself allocates no heap. Choose another implementation only after measuring it with the target toolchain. See the [decoder guide](readme_url_decode_integration_ru.md).

## Generated names and retired inputs

`NAWSERVER_TCP_WEBSOCKET` and `NAWSERVER_TCP_SSE` are derived by the build or backend. Set the documented build feature, not the derived macro. `NAWSERVER_SERVER`, `NAWSERVER_WS_CLIENT` and the TLS/auth/key definitions supplied by public targets have to match their built sources. Internal CMake variables such as `NAWSERVER_SOURCES_*`, generated `NaWServer_*_DIR` cache entries, SDK `CONFIG_* / LWIP_* / PICO_*` settings and compiler switches are separate.

Old mixed-case flags, `NAWSERVER_MCP_CJSON`, old `NAWSERVER_WIFI_SSID` and `NAWSERVER_WIFI_PASSWORD`, `NAWSERVER_TCP_ADMISSION*`, `NAWSERVER_HOST_TCP_ADMISSION*` and `CONFIG_NAWSERVER_BACKEND_HTTPD` / `CONFIG_NAWSERVER_BACKEND_TCP` are not supported inputs. Use the current names and a clean CMake cache. ESP-IDF supplies sockets to the common HTTP engine; there is no native-HTTPD selector. For exact source defaults and guards see [root CMake](../CMakeLists.txt), [Kconfig](../Kconfig), [CMake factories](../cmake/NaWServer.cmake), and [public headers](../include/NaWServer).
