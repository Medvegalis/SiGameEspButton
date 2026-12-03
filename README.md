# ButtonController — ESP32 button bridge & node

Two firmwares built from one PlatformIO source tree, implementing the wire
protocol in [`ESP32-Protocol.md`](ESP32-Protocol.md).

| Environment | Board role | Talks to |
|---|---|---|
| `bridge` (default) | USB serial link to the Simulator PC + ESP-NOW master | PC (newline-delimited JSON, 115200 8N1) and up to 6 nodes (ESP-NOW) |
| `node` | one physical button per player slot | the bridge only (ESP-NOW) |

## Topology

```text
PC (SImulator app)
   |
   | USB CDC serial, 115200 8N1, newline-delimited JSON
   |
bridge (esp32-c3)  <-- relays state/feedback down, presses up
   |        |        (ESP-NOW, channel 1)
node 0   ...  node 5
```

- The PC is authoritative. The bridge never scores or blocks; it relays
  `state`/`feedback` down and forwards node presses up (protocol §7.3).
- The bridge is the only board wired to the PC.

## Internal roster frame (`kMsgRoster`)

The PC protocol is unchanged. To let a node render the full standings, the bridge
keeps the names/scores from the last `state` snapshot (`HostState::slots[]`) and
sends an internal ESP-NOW frame:

- message id `kMsgRoster` (7), bridge → node unicast;
- payload `{"r":[[slot,"name",sum],...]}`, present players only, ascending slot;
- UTF-8 names with `"`, `\` and control bytes escaped; the payload is capped at
  240 bytes and long names are truncated uniformly on a UTF-8 boundary, so every
  present player still appears;
- sent on node `hello` and whenever the roster revision changes — never on a
  `canPress`/selection-only state tick.

A node commits a roster only after the whole payload validates, so a truncated
frame cannot partially overwrite good names. Names are assumed to be ASCII on
the OLED; non-ASCII bytes are passed through unchanged (the 6x10 U8g2 font is
ASCII-only). The node display is off by default: flip `NODE_OLED_ENABLE` to `1`
in `[env:node]` when the panel is fitted.

## Building and flashing

> `pio` is PlatformIO Core. If it is not on your `PATH`, use
> `%USERPROFILE%\.platformio\penv\Scripts\pio.exe` on Windows.

```text
# Bridge (default; talks to the PC)
pio run -e bridge -t upload

# Node for a given player slot (0..5); each board must get a unique slot
pio run -e node -t upload --project-option "build_flags=-D BUTTON_SLOT=2"
```

The node's `BUTTON_SLOT` must match the zero-based player slot it represents.
Flash each node once with its own slot.

## Wiring

| Board | GPIO | Purpose |
|---|---|---|
| Bridge | 0,1,2,3,6,7 | per-slot status LEDs 0..5 (see `LED_SLOT_n` in [`platformio.ini`](platformio.ini)) |
| Bridge | `LED_LINK_PIN` (default none) | optional "PC link up" LED |
| Node | 3 | button to GND (internal pull-up) |
| Node | 21 | status LED |
| Node | 6 / 7 (optional) | I²C OLED SDA / SCL (`NODE_OLED_SDA` / `NODE_OLED_SCL`) |

Bridge LED pins, node button/LED pins, and the local-button list are all
overridable via `platformio.ini` `build_flags` (guarded with `#ifndef` in
[`src/Config.h`](src/Config.h) and [`src/BridgePins.h`](src/BridgePins.h)).

## Source layout

| File | Purpose |
|---|---|
| [`src/main.cpp`](src/main.cpp) | bridge firmware: relay loop, local buttons, LEDs |
| [`src/HostLink.h`](src/HostLink.h) / [`src/HostLink.cpp`](src/HostLink.cpp) | PC serial framing + JSON parse/serialize |
| [`src/RadioPort.h`](src/RadioPort.h) / [`src/RadioPort.cpp`](src/RadioPort.cpp) | ESP-NOW transport (broadcast from nodes, unicast back) |
| [`src/RadioPacket.h`](src/RadioPacket.h) | fixed ESP-NOW frame layout |
| [`src/ProtocolLogic.h`](src/ProtocolLogic.h) | pure protocol rules (eventId, retries, slots) |
| [`src/RosterCodec.h`](src/RosterCodec.h) | pure encoder for the internal `kMsgRoster` frame |
| [`src/NodeRoster.h`](src/NodeRoster.h) | roster/state accessors used by the node display |
| [`src/NodeDisplay.h`](src/NodeDisplay.h) / [`src/NodeDisplay.cpp`](src/NodeDisplay.cpp) | optional node OLED standings display |
| [`src/BridgeUi.h`](src/BridgeUi.h) / [`src/BridgeUi.cpp`](src/BridgeUi.cpp) | bridge LEDs |
| [`src/node_main.cpp`](src/node_main.cpp) | node firmware |
| [`src/arduino_main_stub.cpp`](src/arduino_main_stub.cpp) | node `setup()`/`loop()` glue |

## Host tests

```text
pio test -e native
```

Runs the pure protocol-rule tests in
[`test/test_protocol_logic/test_protocol_logic.cpp`](test/test_protocol_logic/test_protocol_logic.cpp)
on the host. This requires a native C++ toolchain (`gcc`/`g++`; on Windows,
MinGW). The embedded `bridge` and `node` builds do not need it.
