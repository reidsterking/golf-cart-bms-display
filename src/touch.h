// XPT2046 touch controller read with software SPI, so the hardware SPI bus it used to share
// can serve the microSD card. Pins are the CYD's touch wiring.
#pragma once
#include <stdint.h>

void touch_begin();
// True while a finger is down; fills the raw 12 bit readings (0 to 4095, landscape).
bool touch_read(int &rawX, int &rawY);
