# TTGO Hidden GRAM

Use **88,800 bytes** of off-screen ST7789 display memory as a circular buffer on the original ESP32 TTGO T-Display.

I needed somewhere to buffer a 128 kbps MP3 stream while the ESP32 was running Wi-Fi, Helix and Bluetooth A2DP. The unused pixels hold 5.55 seconds of compressed audio. This sketch tests the memory using generated data. It requires no network, speaker or external display library.

## Run the test

1. Download the repository ZIP from GitHub and extract it. Rename the extracted folder to `TTGO_Hidden_GRAM` if GitHub added a branch suffix.
2. Open [TTGO_Hidden_GRAM.ino](TTGO_Hidden_GRAM.ino) in Arduino IDE. Select **ESP32 Dev Module** with the Espressif ESP32 board package installed.
3. Upload to a spare original T-Display. This replaces the current sketch.
4. Open Serial Monitor at **115200 baud** and press RESET.

The red, green and blue bars should stay unchanged. Expected output

```text
Testing 88800 bytes of hidden GRAM
Checked 1920000 bytes, wraps 21, bad bytes 0
PASS
```

The standalone sketch passed a simulated display test. The original radio's GRAM routines were tested on hardware. The test here runs at full speed and uses different write and read sizes to exercise partial pixels and wraparound.

## Address mapping

With MADCTL set to 0xA0 the controller addresses 320 × 240 pixels. The visible area covers x = 40–279 and y = 52–186. Each pixel stores two bytes in RGB565.

| Hidden region | Rows | Pixels per row | Bytes |
|---|---|---:|---:|
| Above | 0–51 | 320 | 33,280 |
| Left and right | 52–186 | 40 + 40 | 21,600 |
| Below | 187–239 | 320 | 33,920 |

The sketch uses GPIO18 for clock, GPIO19 for bidirectional data, GPIO5 for CS, GPIO16 for DC, GPIO23 for reset and GPIO4 for backlight.

Writes use RGB565. For reads, the code switches to RGB666, releases GPIO19 before the final falling edge of RAMRD (0x2E), skips eight dummy clocks and converts the three returned bytes back to RGB565. The timing-sensitive part reads at most 16 pixels per critical section.

## Using the buffer

Call `LCD::begin()` once. The sketch already declares a global `GramRing ring`. Use the same task for all buffer and display operations.

```cpp
uint8_t input[] = {0x12, 0x34, 0x56};
uint8_t output[sizeof input];
if (ring.push(input, sizeof input)) {
  bool ok = ring.pop(output, sizeof output);
  if (ok && memcmp(input, output, sizeof input) == 0)
    Serial.println("Round trip OK");
}
```

`ring.space()` and `ring.available()` report bytes. A push or pop returns false if the full request cannot fit or be satisfied. The data lives in the display and is accessed over GPIO. It does not increase the ESP32 heap.

Display wiring and offsets vary. This code uses classic ESP32 GPIO registers. Other boards, including the T-Display S3, may require changes. Keep other display drivers off the same pins while testing.
