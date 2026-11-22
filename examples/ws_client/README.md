# OBS control through WSClient

This Windows example connects directly to OBS WebSocket 5 and performs its JSON
RPC handshake. It uses the public NaWServer WSClient, Windows TCP transport and
existing bounded JSON reader/writer. OBS authentication and request names live
in the example. The WSClient library accepts arbitrary text or binary messages.

Enable the WebSocket server in OBS through Tools → WebSocket Server Settings.
The example defaults to numeric IPv4 `127.0.0.1`, port `4455`, path `/` and
subprotocol `obswebsocket.json`.

## Run

After building the `nawserver_obs_control` example target, run its executable.

```powershell
.\nawserver_obs_control.exe
.\nawserver_obs_control.exe --address 192.0.2.10 --port 4455
.\nawserver_obs_control.exe --verify-control
```

The default run sends `GetVersion` and `GetStats` and prints versions, FPS and
CPU usage. The optional `--verify-control` run also reads studio mode, sends
`SetStudioModeEnabled` with the value just read and reads it back. It checks
that OBS accepts a setter. The selected studio mode value is preserved by that
sequence. Run it while no other controller is changing studio mode.

If the OBS Hello message requires authentication, provide the password through
the process environment variable `OBS_WS_PASSWORD`. The example computes the
OBS SHA-256 challenge response with Windows BCrypt and Base64 with Crypt32.
It never prints the password or authentication response. Without this variable,
an authentication-required server produces an error. Passwords are limited to
1024 UTF-8 bytes in this example.

## Resource bounds and ownership

| Storage | Bytes |
| --- | ---: |
| Received WebSocket message | 32768 |
| HTTP upgrade handshake | 2048 |
| Masked transmission scratch | 1024 |
| JSON workspace | 8192 |
| JSON outgoing request | 1024 |

The larger receive/document bounds accommodate the list of available requests in
`GetVersion`. They are example-owned buffers. An MCU application chooses its own
message capacities and selects the OBS requests it needs. Reply deadlines are
five seconds. The example negotiates RPC version 1 and disables event
subscriptions. It uses one sequential outstanding request and validates each
reply's request ID, request type and success flag.

The example needs the bounded JSON implementation (`src/json/json.cpp` and
`src/json/bounded.cpp`, with `NAWSERVER_JSON_BOUNDED=1`) plus Windows libraries
`bcrypt` and `crypt32`. Its CMake target supplies these dependencies. Selecting
WSClient alone does not select JSON or OBS functionality.

The endpoint uses plain `ws://`. OBS authentication is its application-level
challenge response. Select an appropriately protected network for remote access.

Protocol reference — [OBS WebSocket 5](https://github.com/obsproject/obs-websocket/blob/master/docs/generated/protocol.md).

## Physical ESP32-S3 example

[esp_obs](esp_obs/README.md) connects to OBS directly from the MCU using saved
NaWFstore profiles. On 22 November 2026 it passed Identify, GetVersion, GetStats,
same-value SetStudioModeEnabled with readback and normal close on a physical S3.
The original OTA0 application was selected again after the test.
