// Tests for the hardware-independent parts. They run on a PC, not on the ESP32.
// From a Visual Studio developer prompt in the repository root:
//   cl /nologo /EHsc /std:c++17 /Iinclude /Fe:%TEMP%\txtest.exe /Fo:%TEMP%\ test\host\test_logic.cpp && %TEMP%\txtest.exe
#include <cstdio>
#include <string>
#include "lineReader.h"
#include "mac_address.h"

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { failures++; printf("FAIL line %d: %s\n", __LINE__, #cond); } } while (0)

static void testMac() {
  uint8_t mac[6] = {9, 9, 9, 9, 9, 9};
  const uint8_t relay[6] = {0xEC, 0xFA, 0xBC, 0x2F, 0xE8, 0x67};
  CHECK(parseMacAddress("ECFABC2FE867", mac) && memcmp(mac, relay, 6) == 0);
  memset(mac, 9, 6);
  CHECK(parseMacAddress("ecfabc2fe867", mac) && memcmp(mac, relay, 6) == 0);
  memset(mac, 9, 6);
  CHECK(!parseMacAddress("ECFABC2FE86G", mac));  // not hex
  CHECK(!parseMacAddress("ECFABC2FE86", mac));   // too short
  CHECK(!parseMacAddress("ECFABC2FE8677", mac)); // too long
  CHECK(!parseMacAddress("EC:FA:BC:2F:", mac));
  CHECK(!parseMacAddress("FFFFFFFFFFFF", mac));  // broadcast
  CHECK(!parseMacAddress("", mac));
  CHECK(!parseMacAddress(nullptr, mac));
  CHECK(mac[0] == 9 && mac[5] == 9);             // untouched when invalid
}

static void testLines() {
  LineReader<8> r; using R = LineReader<8>::Result;
  auto send = [&](const std::string &s) { R last = R::Pending; for (char c : s) last = r.feed(c); return last; };
  CHECK(send("abc\r\n") == R::Line && std::string(r.text()) == "abc");
  CHECK(send("1234567\n") == R::Line && std::string(r.text()) == "1234567"); // exactly fits
  CHECK(send("12345678\n") == R::TooLong);
  CHECK(send("ok\n") == R::Line && std::string(r.text()) == "ok");           // next one is intact
  CHECK(send("part") == R::Pending);
  CHECK(send("ial\n") == R::Line && std::string(r.text()) == "partial");
}

int main() {
  testMac();
  testLines();
  printf(failures ? "%d checks FAILED\n" : "all checks passed\n", failures);
  return failures ? 1 : 0;
}
