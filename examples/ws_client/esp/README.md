# ESP32-S3 WSClient link check

This fixture builds WSClient with the ESP-IDF TCP transport with CONFIG_NAWSERVER_SERVER disabled. The server
WebSocket endpoint, SSE, authentication, API keys, client quotas, managed HTTP
buffers and MCP are also disabled. Its application instantiates the transport/client
with static borrowed buffers, aborts the inert client and logs the fixture name.
It contains no Wi-Fi credentials or connection setup.

Use an already installed ESP-IDF SDK and its matching compiler. From an
activated ESP-IDF shell in the NaWServer repository root, select a fresh ignored
build directory.

```powershell
$build = Join-Path (Get-Location) 'local/ws-client-s3'
idf.py -C examples/ws_client/esp -B $build -DIDF_TARGET=esp32s3 "-DSDKCONFIG=$build/sdkconfig" build
```

An existing generated sdkconfig can override defaults. Use a fresh directory
for this fixture and verify `CONFIG_NAWSERVER_WS_CLIENT=y` together with the
disabled options in its `sdkconfig`.

This is compile/link evidence. The fixture is not a hardware networking test.
The SDK supplies its ordinary default partition profile for producing a build
artifact. No board, stored partition table, NVS data or filesystem is accessed
by the build command.
