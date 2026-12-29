#pragma once

// MAC address parsing. No Arduino dependencies, so it can be unit tested.

#include <stdint.h>
#include <string.h>

// Parse exactly 12 hex characters without separators. Rejects group addresses (odd first byte),
// which are not valid for a single device.
inline bool parseMacAddress(const char *text, uint8_t mac[6]) {
  if (text == nullptr || strlen(text) != 12) return false;
  uint8_t parsed[6] = {0};
  for (int i = 0; i < 12; i++) {
    const char c = text[i];
    uint8_t digit;
    if (c >= '0' && c <= '9') digit = c - '0';
    else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
    else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
    else return false;
    parsed[i / 2] = (uint8_t)(parsed[i / 2] * 16 + digit);
  }
  if (parsed[0] & 1) return false;
  memcpy(mac, parsed, 6);
  return true;
}
