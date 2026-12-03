# ESP32 ↔ SImulator host — serial protocol specification

This document defines the wire protocol between the SImulator host (this repo) and
an ESP32 button bridge. It is the reference the ESP firmware should be implemented
against. The PC-side implementation lives in:

- `src/SImulator/SImulator.ViewModel/ButtonManagers/Esp/` (framing, parsing, DTOs)
- `src/SImulator/SImulator/Implementation/ButtonManagers/CustomEspButtonHook.cs` (serial adapter)

---

## 1. Topology

- **One ESP32 "bridge"** connects to the PC over USB serial (a single COM port).
- The bridge aggregates up to **6 physical button nodes** (over ESP-NOW, or wired GPIO).
  The PC never talks to individual nodes — it only talks to the bridge.
- Player identity is a **zero-based "player slot"** = button number.
  Button 0 → first player in the roster, button 1 → second, and so on.
- **The PC is authoritative.** The ESP only *requests* presses. The PC decides
  accept/reject, first-press-wins, scoring, and blocking, then reports results back.

---

## 2. Transport

| Setting | Value |
|---|---|
| Baud rate | **115200** |
| Data bits | **8** |
| Parity | **None** |
| Stop bits | **1** |
| Flow control | **None** (PC sets DTR/RTS off) |
| Encoding | **UTF-8** |
| Framing | **newline-delimited JSON** — each message is one JSON object terminated by `\n` (0x0A) |

- `\r\n` is also accepted (the host trims a trailing `\r`).
- Leading/trailing spaces/tabs are trimmed; empty lines are ignored.
- Field names are **camelCase and case-sensitive**.
- Malformed JSON, non-object roots, a missing `type`, and unknown `type` values are
  **silently ignored** by the host (treat a missing response as "try again").

---

## 3. Message envelope

Every message is a single-line JSON object that always has a `"type"` field.
All messages carry `"version":1`.

---

## 4. ESP → PC messages (the bridge sends)

### 4.1 `hello`

Send on power-up, after a reset, and on every (re)connect.

```json
{"type":"hello","version":1}
```

| field | type | meaning |
|---|---|---|
| `type` | string | `"hello"` |
| `version` | int | protocol version `1` |

### 4.2 `press`

Send once per physical button press.

```json
{"type":"press","player":0,"eventId":42}
```

| field | type | meaning |
|---|---|---|
| `type` | string | `"press"` |
| `player` | int | zero-based slot, **`0..5`** (6 slots max) |
| `eventId` | int | unique counter per physical press (see §7.1) |

Host validation: `player` must be an integer in `0..5`. Anything else
(negative, `>= 6`, non-integer) rejects the frame.

---

## 5. PC → ESP messages (the host sends)

### 5.1 `state` — full snapshot

Sent in reply to `hello`, and whenever player names/scores/selection/arming change.

```json
{"type":"state","version":1,"sequence":18,"canPress":true,"selectedPlayer":1,"players":[{"index":0,"name":"Ana","sum":100,"selected":false},{"index":1,"name":"Ben","sum":200,"selected":true}]}
```

| field | type | meaning |
|---|---|---|
| `type` | string | `"state"` |
| `version` | int | `1` |
| `sequence` | int | monotonic counter, **shared** with `feedback` messages |
| `canPress` | bool | `true` **only** while buttons are armed (question is in its pressing window) |
| `selectedPlayer` | int \| null | zero-based index of the currently selected/answering player, or `null` |
| `players` | array | one object per roster player (may be empty `[]`) |
| `players[].index` | int | zero-based slot |
| `players[].name` | string | display name |
| `players[].sum` | int | current score (signed; can be negative) |
| `players[].selected` | bool | whether this player is the selected/answering one |

### 5.2 `feedback` — one-shot press outcome

Sent immediately after each `press`.

```json
{"type":"feedback","version":1,"sequence":7,"player":2,"eventId":42,"kind":"rejected"}
```

| field | type | meaning |
|---|---|---|
| `type` | string | `"feedback"` |
| `version` | int | `1` |
| `sequence` | int | monotonic counter |
| `player` | int | slot the press was for |
| `eventId` | int | echoes the press's `eventId` |
| `kind` | string | `accepted` \| `rejected` \| `out_of_range` \| `duplicate` |

### 5.3 `kind` values and suggested ESP reactions

| `kind` | meaning | suggested LED reaction |
|---|---|---|
| `accepted` | the press won the question | flash winning button **green** |
| `rejected` | late, blocked, or that player was already selected | flash **red** |
| `out_of_range` | that slot has no player in the roster | flash **red** (or ignore) |
| `duplicate` | the same `(player, eventId)` was already processed | **ignore** (this is a retransmit) |

---

## 6. Example session

```text
ESP → PC   {"type":"hello","version":1}
PC  → ESP  {"type":"state","version":1,"sequence":1,"canPress":false,"selectedPlayer":null,"players":[{"index":0,"name":"Ana","sum":0,"selected":false},{"index":1,"name":"Ben","sum":0,"selected":false}]}

(host enters the pressing phase of a question)
PC  → ESP  {"type":"state","version":1,"sequence":2,"canPress":true,"selectedPlayer":null,"players":[{"index":0,"name":"Ana","sum":0,"selected":false},{"index":1,"name":"Ben","sum":0,"selected":false}]}

ESP → PC   {"type":"press","player":0,"eventId":1}
PC  → ESP  {"type":"feedback","version":1,"sequence":3,"player":0,"eventId":1,"kind":"accepted"}
PC  → ESP  {"type":"state","version":1,"sequence":4,"canPress":false,"selectedPlayer":0,"players":[{"index":0,"name":"Ana","sum":0,"selected":true},{"index":1,"name":"Ben","sum":0,"selected":false}]}

(late press from the other button)
ESP → PC   {"type":"press","player":1,"eventId":2}
PC  → ESP  {"type":"feedback","version":1,"sequence":5,"player":1,"eventId":2,"kind":"rejected"}
```

---

## 7. Rules the ESP MUST follow

### 7.1 `eventId` (critical)
- Increment a monotonic counter for **every distinct physical press**
  (a global `uint32_t` counter is fine).
- If you **retransmit** the same press (e.g. no response yet), keep the **same**
  `eventId` so the host can dedupe it.
- **Never send a constant `eventId`** (e.g. always `0`) — the host dedupes on
  `(player, eventId)`, so a constant value would make only the first press per
  button ever register.

### 7.2 Player slots
- Only `0..5`. Six buttons → six slots. A press for a slot that has no player in
  the roster gets `kind:"out_of_range"` (not a host error).

### 7.3 PC is authoritative
- Do **not** implement first-press-wins, blocking timers, "who can press", or
  scoring on the ESP. Send the press and react to `feedback`/`state`.

### 7.4 `canPress` is a display/arming signal, not a gate
- Use `canPress` to light/arm LEDs: armed = lit, disarmed = dim/unlit.
- Simplest correct behavior: **always forward presses** and let the host reject with
  `kind:"rejected"`. Optionally you may locally suppress presses while
  `canPress == false`; both are acceptable because the host is still the final arbiter.

### 7.5 Reconnect / reset
- On any reset or USB reconnect: open the port, send `hello`, and wait for a `state`
  reply (arrives in ~50 ms). Re-send `hello` if none arrives.

---

## 8. Host behavior you can rely on

- **`hello` → `state`**: the host replies with a full snapshot (after a ~50 ms debounce).
  Receiving any message means the host is connected.
- **`state` on change**: roster, score, selection, and `canPress` changes each push a
  `state` snapshot. Rapid changes are coalesced (~50 ms) so only the latest is sent.
- **`feedback` per press**: exactly one `feedback` follows each accepted `press`
  (immediately).
- **`sequence`**: strictly increasing, shared across `state` and `feedback`, in write
  order. You can use it to detect gaps, though USB serial is reliable.

---

## 9. ESP implementation checklist

1. Configure UART: `115200 8N1`, no flow control.
2. **Receive framing**: accumulate bytes into a buffer; split on `\n`; parse each
   complete line. Handle partial frames and multiple frames arriving together.
   Buffer ≥ **1 KB** (a full 6-player state with long names fits comfortably).
3. **JSON**: parse incoming `state`/`feedback` (ArduinoJSON or cJSON), and serialize
   `hello`/`press` with the exact field names above.
4. On boot/reset/reconnect → send `hello`.
5. On button press → send `press` with a fresh `eventId`.
6. On `state` → update LEDs from `canPress`, `players[].selected`, and `selectedPlayer`.
7. On `feedback` → flash the corresponding button per the `kind` table.
8. Debounce physical buttons in hardware/software so one press = one event.

---

## 10. Do NOT do on the ESP

- No scoring, no "first press wins", no blocking/late-press logic.
- No fixed `eventId`.
- No guessing the roster — always mirror it from the `players` array in `state`.

---

### Note on slot ↔ LED mapping

`players[].index` in `state` is the same zero-based slot as the `player` field in
`press`, so the bridge can key its per-button LED state directly off `index`.

---

> **Internal note — not part of the PC protocol.** The bridge also sends an
> ESP-NOW-only `kMsgRoster` frame (message id 7) to each node, carrying the
> names/scores mirrored from the last `state` snapshot. It never travels over the
> serial link, and sections 4–5 above are unchanged.
