#pragma once
#include <Arduino.h>

constexpr uint8_t PIN_SDA = 4, PIN_SCL = 5;
constexpr uint8_t OLED_ADDR = 0x3C;   // some modules use 0x3D
constexpr uint8_t TOUCH_ADDR = 0x1C;

constexpr uint8_t PIN_ENC1_A = 6, PIN_ENC1_B = 7, PIN_ENC1_SW = 8;
constexpr uint8_t PIN_ENC2_A = 9, PIN_ENC2_B = 10, PIN_ENC2_SW = 11;

constexpr uint8_t BTN_PINS[6] = {12, 13, 14, 15, 16, 17};

constexpr uint8_t PIN_RGB = 18;

constexpr uint8_t LED_BRIGHTNESS = 50;
constexpr uint8_t TOUCH_THRESHOLD = 12;  // lower = more sensitive
constexpr int ENC_STEPS = 4;             // use 2 if one click needs two detents
constexpr bool ENC_REVERSE = false;      // true if the knobs count backwards
