# ESP32-S3 OBS runtime check

This application runs WSClient on an ESP32-S3 and connects directly to an
already configured OBS WebSocket 5 server. It performs one sequence.

1. Obtain an IP through NaWFstore and saved Wi-Fi profiles.
2. Complete WebSocket upgrade and OBS Identify for RPC version 1.
3. Read GetVersion and GetStats.
4. Read GetStudioModeEnabled, send SetStudioModeEnabled with the value read,
   then read it back and check equality.
5. Complete the WebSocket close and stop the TCP transport.

Event subscriptions are disabled. Request IDs, types, result flags and status
code 100 are validated. There is one outstanding OBS request at a time.
Successful execution prints WSCLIENT_OBS_PASS.
The command check preserves the current studio-mode setting.

## Local configuration

Provide the server's numeric IPv4 address through an ignored
main/obs_secret.hpp. For example, use the documentation-only address below
as a template, then substitute the reachable server address locally.

    #define NAWSERVER_DEMO_OBS_ADDRESS "192.0.2.10"
    #define NAWSERVER_DEMO_OBS_PORT 4455

The application reads NaWFstore's existing NWF1 records from nvs/nawfstore,
cfg0 and cfg1. Its application startup policy enables an unlimited Wi-Fi
session, while the stored MAIN startup window stays stored for MAIN.
The addition limit is five profiles, and existing sets of up to eight are read.

An optional ignored main/wifi_secret.hpp can provide
NAWSERVER_DEMO_WIFI_SSID and NAWSERVER_DEMO_WIFI_PASSWORD only when the shared
store has no record. An intentionally empty stored configuration has priority.
NVS initialization errors stop the fixture without erasing settings.

The runtime fixture expects OBS authentication to be disabled on the existing
trusted-LAN endpoint. It reports authentication_required if OBS asks for a
challenge. The Windows OBS example supports the challenge-response path.

## Build and deployment ownership

Use the already installed ESP-IDF toolchain with target esp32s3 and ESP-IDF
Component Manager enabled. NaWFstore is pinned through main/idf_component.yml.
HTTP server, server WS, SSE, authentication, API keys, quotas, managed HTTP
and MCP are disabled. The fixture attaches the existing bounded JSON backend.

This profile's partitions.csv is the shared Waveshare LCD7 16 MiB layout.

| Region | Offset | Size |
| --- | --- | --- |
| NVS | 0x9000 | 0x6000 |
| PHY | 0xF000 | 0x1000 |
| OTA 0 | 0x10000 | 0x500000 |
| OTA data | 0x510000 | 0x2000 |
| OTA 1 | 0x520000 | 0x500000 |
| Project SPIFFS | 0xC00000 | 0x400000 |

Identify the actual board, installed partition table and active application
before writing an app image. The runtime check itself does not write a
partition table, filesystem image or erase NVS. Board selection and app-only
flashing remain explicit operator steps.

## Resource bounds

| Caller-owned static storage | Bytes |
| --- | ---: |
| WS received message | 32768 |
| Upgrade handshake | 2048 |
| Masked TX scratch | 1024 |
| JSON workspace | 8192 |
| JSON outgoing request | 1024 |

Wi-Fi IP wait is bounded to 60 seconds. Each OBS reply has a five-second
absolute deadline. The fixture performs a single pass and prints internal
free/minimum heap snapshots before connection, after connection and after
close. Runtime logs and results belong in ignored local storage.

Wi-Fi retry remains with the shared profile manager. The fixture does not
restart the board or implement a second reconnect loop.

## Measured hardware result

On 22 November 2026 the physical LCD7 completed this sequence in 370 ms after
obtaining an IP. Every OBS request returned code 100. Studio mode remained
disabled and normal WebSocket close and transport shutdown passed.
Internal free heap was 222528 B before connect and 220932 B after close.
The historical minimum was 214552 B. The final sample precedes WSClient
destruction. The application image is 829296 B.

The test used the secondary OTA slot. The original NaSDeck 0.1.0 application
was selected again in OTA0, with its boot log confirmed. Raw serial logs,
device identifiers, endpoint addresses and firmware images stay in local/.
