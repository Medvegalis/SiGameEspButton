// RosterCodec.h - pure encoder for the internal kMsgRoster frame.
//
// Payload: {"r":[[slot,"name",sum],...]} containing present players only, in
// ascending slot order. This frame travels bridge -> node over ESP-NOW; it is
// NOT part of the PC protocol (ESP32-Protocol.md sections 4-5 are unchanged).
//
// This header is deliberately free of Arduino and ArduinoJson includes so the
// encoder can be unit tested on the host with `pio test -e native`.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "Config.h"
#include "ProtocolLogic.h"

namespace roster {

constexpr size_t kMaxPayload = ROSTER_PAYLOAD_MAX;

namespace detail {

inline bool isContinuationByte(unsigned char c) { return (c & 0xC0) == 0x80; }

// Length in bytes of the UTF-8 sequence starting at s[0]. Returns 1 for ASCII
// and for malformed input; the writer renders a malformed lead byte as '?' so
// the JSON stays valid UTF-8.
inline size_t sequenceLength(const char* s) {
  const unsigned char lead = (unsigned char)s[0];
  size_t length = 1;
  if ((lead & 0xE0) == 0xC0) {
    length = 2;
  } else if ((lead & 0xF0) == 0xE0) {
    length = 3;
  } else if ((lead & 0xF8) == 0xF0) {
    length = 4;
  }

  if (length == 1) {
    return 1;
  }
  for (size_t i = 1; i < length; i++) {
    if (!isContinuationByte((unsigned char)s[i])) {
      return 1;  // not a valid sequence: treat the lead byte as malformed
    }
  }
  return length;
}

// Number of source bytes that fit in `cap` without splitting a UTF-8
// sequence. This is the only truncation point the encoder uses.
inline size_t utf8BytesFit(const char* s, size_t cap) {
  size_t i = 0;
  while (s[i] != '\0') {
    const size_t length = sequenceLength(s + i);
    if (i + length > cap) {
      break;
    }
    i += length;
  }
  return i;
}

// Length, in JSON bytes, of `bytes` source bytes after escaping `"`, `\` and
// bytes below 0x20. Computed on the escaped text, never on the raw text.
inline size_t escapedLength(const char* s, size_t bytes) {
  size_t total = 0;
  size_t i = 0;
  while (i < bytes) {
    const unsigned char byte = (unsigned char)s[i];
    const size_t length = sequenceLength(s + i);
    if (length == 1 && byte >= 0x80) {
      total += 1;  // rendered as '?'
      i++;
      continue;
    }
    for (size_t k = 0; k < length && i + k < bytes; k++) {
      const unsigned char b = (unsigned char)s[i + k];
      if (b < 0x20) {
        total += 6;  // \u00XX
      } else if (b == '"' || b == '\\') {
        total += 2;
      } else {
        total += 1;
      }
    }
    i += length;
  }
  return total;
}

inline size_t unsignedDigits(uint32_t value) {
  size_t digits = 1;
  while (value >= 10) {
    value /= 10;
    digits++;
  }
  return digits;
}

inline size_t int32Digits(int32_t value) {
  if (value < 0) {
    // INT32_MIN needs 11 characters; widen before negating.
    const uint32_t magnitude = (uint32_t)(-(int64_t)value);
    return 1 + unsignedDigits(magnitude);
  }
  return unsignedDigits((uint32_t)value);
}

// Exact rendered length for a given uniform name cap.
inline size_t totalLength(const HostState& state, size_t nameCap) {
  size_t total = 6;  // {"r":[
  bool first = true;
  for (uint8_t slot = 0; slot < MAX_PLAYER_SLOTS; slot++) {
    const PlayerSlotState& player = state.slots[slot];
    if (!player.present) {
      continue;
    }
    if (!first) {
      total += 1;  // comma between entries
    }
    first = false;

    const size_t nameBytes = utf8BytesFit(player.name, nameCap);
    total += 6;  // [ slot , " name " , sum ]
    total += unsignedDigits(slot);
    total += escapedLength(player.name, nameBytes);
    total += int32Digits(player.sum);
  }
  total += 2;  // ]}
  return total;
}

inline size_t writeUnsigned(char* out, size_t pos, uint32_t value) {
  char digits[10];
  size_t count = 0;
  do {
    digits[count++] = (char)('0' + (value % 10));
    value /= 10;
  } while (value != 0);

  while (count > 0) {
    out[pos++] = digits[--count];
  }
  return pos;
}

inline size_t writeInt32(char* out, size_t pos, int32_t value) {
  if (value < 0) {
    out[pos++] = '-';
    return writeUnsigned(out, pos, (uint32_t)(-(int64_t)value));
  }
  return writeUnsigned(out, pos, (uint32_t)value);
}

inline size_t writeEscaped(char* out, size_t pos, const char* s, size_t bytes) {
  static const char kHex[] = "0123456789abcdef";
  size_t i = 0;
  while (i < bytes) {
    const unsigned char byte = (unsigned char)s[i];
    const size_t length = sequenceLength(s + i);
    if (length == 1 && byte >= 0x80) {
      out[pos++] = '?';
      i++;
      continue;
    }
    for (size_t k = 0; k < length && i + k < bytes; k++) {
      const unsigned char b = (unsigned char)s[i + k];
      if (b < 0x20) {
        out[pos++] = '\\';
        out[pos++] = 'u';
        out[pos++] = '0';
        out[pos++] = '0';
        out[pos++] = kHex[b >> 4];
        out[pos++] = kHex[b & 0x0F];
      } else if (b == '"') {
        out[pos++] = '\\';
        out[pos++] = '"';
      } else if (b == '\\') {
        out[pos++] = '\\';
        out[pos++] = '\\';
      } else {
        out[pos++] = (char)b;
      }
    }
    i += length;
  }
  return pos;
}

inline size_t writeState(const HostState& state, size_t nameCap, char* out) {
  memcpy(out, "{\"r\":[", 6);
  size_t pos = 6;
  bool first = true;
  for (uint8_t slot = 0; slot < MAX_PLAYER_SLOTS; slot++) {
    const PlayerSlotState& player = state.slots[slot];
    if (!player.present) {
      continue;
    }
    if (!first) {
      out[pos++] = ',';
    }
    first = false;

    out[pos++] = '[';
    pos = writeUnsigned(out, pos, slot);
    out[pos++] = ',';
    out[pos++] = '"';
    pos = writeEscaped(out, pos, player.name,
                       utf8BytesFit(player.name, nameCap));
    out[pos++] = '"';
    out[pos++] = ',';
    pos = writeInt32(out, pos, player.sum);
    out[pos++] = ']';
  }
  out[pos++] = ']';
  out[pos++] = '}';
  out[pos] = '\0';
  return pos;
}

}  // namespace detail

// Renders the roster into `out` (NUL-terminated) and returns the text length,
// excluding the NUL. Returns 0 without touching `out` when it cannot fit.
//
// Policy: encode every present player (never drop one). If full names do not
// fit, binary-search a uniform name cap in 0..PLAYER_NAME_MAX-2 and re-render
// until the frame fits, always cutting on a UTF-8 sequence boundary.
inline size_t encode(const HostState& state, char* out, size_t capacity) {
  if (out == nullptr || capacity == 0) {
    return 0;
  }

  // Hard cap: the ESP-NOW payload budget (H1). Leave room for the NUL.
  const size_t limit =
      (capacity - 1 < kMaxPayload) ? (capacity - 1) : kMaxPayload;

  constexpr size_t kFullNameCap = (size_t)(PLAYER_NAME_MAX - 1);
  const size_t fullLength = detail::totalLength(state, kFullNameCap);
  if (fullLength <= limit) {
    return detail::writeState(state, kFullNameCap, out);
  }

  constexpr size_t kTruncationMax = (size_t)(PLAYER_NAME_MAX - 2);
  size_t lo = 0;
  size_t hi = kTruncationMax;
  size_t best = 0;
  size_t bestLength = 0;
  bool found = false;

  while (lo <= hi) {
    const size_t mid = lo + (hi - lo) / 2;
    const size_t candidate = detail::totalLength(state, mid);
    if (candidate <= limit) {
      best = mid;
      bestLength = candidate;
      found = true;
      if (mid == kTruncationMax) {
        break;
      }
      lo = mid + 1;
    } else {
      if (mid == 0) {
        break;  // even empty names are too big
      }
      hi = mid - 1;
    }
  }

  if (!found) {
    return 0;
  }

  const size_t written = detail::writeState(state, best, out);
  if (written != bestLength || written > limit) {
    return 0;  // defensive: never hand out a half or oversized frame
  }
  return written;
}

}  // namespace roster
