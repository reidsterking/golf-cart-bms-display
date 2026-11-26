#include "touch.h"
#include <Arduino.h>

static const int T_CLK = 25, T_MISO = 39, T_MOSI = 32, T_CS = 33;
static const int Z_THRESHOLD = 400;  // same pressure threshold the hardware-SPI driver used

// One conversion: 8 bit control byte out, then 16 clocks in (busy bit, 12 data bits, 3 filler).
static uint16_t convert(uint8_t cmd) {
  for (int i = 7; i >= 0; i--) {
    digitalWrite(T_MOSI, (cmd >> i) & 1);
    digitalWrite(T_CLK, HIGH);
    digitalWrite(T_CLK, LOW);
  }
  digitalWrite(T_MOSI, LOW);
  uint16_t v = 0;
  for (int i = 0; i < 16; i++) {
    digitalWrite(T_CLK, HIGH);
    v = (uint16_t)((v << 1) | digitalRead(T_MISO));
    digitalWrite(T_CLK, LOW);
  }
  return (v >> 3) & 0x0FFF;
}

static uint16_t median3(uint16_t a, uint16_t b, uint16_t c) {
  if (a > b) { uint16_t t = a; a = b; b = t; }
  if (b > c) b = c;
  return a > b ? a : b;
}

void touch_begin() {
  pinMode(T_CLK, OUTPUT);
  pinMode(T_MOSI, OUTPUT);
  pinMode(T_CS, OUTPUT);
  pinMode(T_MISO, INPUT);
  digitalWrite(T_CLK, LOW);
  digitalWrite(T_CS, HIGH);
}

bool touch_read(int &rawX, int &rawY) {
  digitalWrite(T_CS, LOW);
  int z1 = convert(0xB1);
  int z2 = convert(0xC1);
  int z = z1 + 4095 - z2;
  bool down = z >= Z_THRESHOLD;
  if (down) {
    convert(0x91);  // the first X reading after a Z reading is noisy, discard it
    uint16_t x[3], y[3];
    for (int i = 0; i < 3; i++) {
      x[i] = convert(0x91);
      y[i] = convert(0xD1);
    }
    rawX = median3(x[0], x[1], x[2]);
    rawY = median3(y[0], y[1], y[2]);
  }
  convert(0x90);  // power down between readings
  digitalWrite(T_CS, HIGH);
  return down;
}
