#include <Adafruit_TinyUSB.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <Adafruit_NeoPixel.h>
#include <EEPROM.h>
#include "config.h"

Adafruit_USBD_MIDI usbMidi;
Adafruit_SSD1306 oled(128, 64, &Wire, -1, 400000, 400000);
Adafruit_NeoPixel leds(12, PIN_RGB, NEO_GRB + NEO_KHZ800);

enum Mode : uint8_t { NOTES, CHORDS, DRUMS, MODE_COUNT };
const char *MODE_NAMES[] = {"NOTES", "CHORDS", "DRUMS"};
const char *NOTE_NAMES[] = {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
const uint8_t DRUM_MAP[12] = {36,37,38,39,40,41,42,43,46,45,49,51};

struct Knob { const char *name; uint8_t cc; uint8_t value; };
Knob knobs[] = {{"Mod", 1, 0}, {"Volume", 7, 100}, {"Cutoff", 74, 64}, {"Reso", 71, 0}};
constexpr uint8_t KNOB_COUNT = sizeof(knobs) / sizeof(knobs[0]);

enum Param : uint8_t { P_VELOCITY, P_CHANNEL, P_PROGRAM, P_OCTAVE, P_MODE, P_COUNT };

Mode mode = NOTES;
uint8_t knobSel = 0, param = P_VELOCITY;
int octave = 4;
int velocity = 100, channel = 0, program = 0;
bool sustain = false;
int bend = 8192;

bool touchOk = false, oledOk = false, uiDirty = true, ledDirty = true;
uint16_t keys = 0;

struct Voice { uint8_t ch, count, note[3]; } voices[12];
uint8_t noteRefs[16][128];

enum { S_BRIGHT, S_EFFECT, S_DIM, S_NOTES, S_CHORDS, S_DRUMS, S_PRESS,
       S_TOUCH, S_VELOCITY, S_CHANNEL, S_CHORD, S_COUNT };
struct Setting { const char *name; uint32_t lo, hi, def; };
const Setting SPEC[S_COUNT] = {
  {"bright", 0, 127, LED_BRIGHTNESS}, {"effect", 0, 3, 0}, {"dim", 0, 1, 1},
  {"notes", 0, 0xFFFFFF, 0x00143C}, {"chords", 0, 0xFFFFFF, 0x28003C},
  {"drums", 0, 0xFFFFFF, 0x3C1900}, {"press", 0, 0xFFFFFF, 0xFFFFFF},
  {"touch", 4, 64, TOUCH_THRESHOLD}, {"velocity", 1, 127, 100},
  {"channel", 1, 16, 1}, {"chord", 0, 3, 0}};
uint32_t cfg[S_COUNT];
constexpr uint32_t CFG_MAGIC = 0x41580001;

void loadDefaults() { for (int i = 0; i < S_COUNT; i++) cfg[i] = SPEC[i].def; }

void loadSettings() {
  EEPROM.begin(256);
  loadDefaults();
  uint32_t magic;
  EEPROM.get(0, magic);
  if (magic != CFG_MAGIC) return;
  for (int i = 0; i < S_COUNT; i++) {
    uint32_t v;
    EEPROM.get(4 + i * 4, v);
    if (v >= SPEC[i].lo && v <= SPEC[i].hi) cfg[i] = v;
  }
}

void saveSettings() {
  cfg[S_VELOCITY] = velocity;
  cfg[S_CHANNEL] = channel + 1;
  EEPROM.put(0, CFG_MAGIC);
  for (int i = 0; i < S_COUNT; i++) EEPROM.put(4 + i * 4, cfg[i]);
  EEPROM.commit();
}

void midiSend(uint8_t status, uint8_t d1, uint8_t d2) {
  if (!TinyUSBDevice.mounted()) return;
  uint8_t msg[3] = {status, d1, d2};
  usbMidi.write(msg, (status & 0xF0) == 0xC0 ? 2 : 3);
}
void sendCC(uint8_t ch, uint8_t cc, uint8_t v) { midiSend(0xB0 | ch, cc, v); }

void keyDown(uint8_t k) {
  Voice &v = voices[k];
  v.ch = (mode == DRUMS) ? 9 : channel;
  int root = (octave + 1) * 12 + k;
  const uint8_t SHAPES[4][3] = {{0,4,7}, {0,3,7}, {0,5,7}, {0,7,12}};
  const uint8_t *s = SHAPES[cfg[S_CHORD]];
  int notes[3] = {root + s[0], root + s[1], root + s[2]};
  if (mode == DRUMS) notes[0] = DRUM_MAP[k];
  uint8_t n = (mode == CHORDS) ? 3 : 1;
  v.count = 0;
  for (uint8_t i = 0; i < n; i++) {
    if (notes[i] < 0 || notes[i] > 127) continue;
    v.note[v.count++] = notes[i];
    if (noteRefs[v.ch][notes[i]]++) midiSend(0x80 | v.ch, notes[i], 0);
    midiSend(0x90 | v.ch, notes[i], velocity);
  }
}

void keyUp(uint8_t k) {
  Voice &v = voices[k];
  for (uint8_t i = 0; i < v.count; i++) {
    uint8_t n = v.note[i];
    if (noteRefs[v.ch][n] && --noteRefs[v.ch][n] == 0) midiSend(0x80 | v.ch, n, 0);
  }
  v.count = 0;
}

void panic() {
  for (uint8_t k = 0; k < 12; k++) keyUp(k);
  memset(noteRefs, 0, sizeof(noteRefs));
  sustain = false;
  bend = 8192;
  for (uint8_t ch = 0; ch < 16; ch++) {
    sendCC(ch, 64, 0);
    sendCC(ch, 123, 0);
    midiSend(0xE0 | ch, 0, 64);
  }
}

bool touchWrite(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(TOUCH_ADDR);
  Wire.write(reg);
  Wire.write(val);
  return Wire.endTransmission() == 0;
}

bool touchRead(uint8_t reg, uint8_t *buf, uint8_t len) {
  Wire.beginTransmission(TOUCH_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(TOUCH_ADDR, len) != len) return false;
  for (uint8_t i = 0; i < len; i++) buf[i] = Wire.read();
  return true;
}

bool touchBegin() {
  uint8_t id = 0;
  if (!touchRead(0, &id, 1) || id != 0x3E) return false;
  touchWrite(7, 1);
  delay(300);
  for (uint8_t k = 0; k < 12; k++) touchWrite(16 + k, TOUCH_THRESHOLD);
  touchWrite(12, 255);
  touchWrite(6, 1);
  delay(300);
  return true;
}

void scanKeys() {
  uint8_t st[3];
  uint16_t now = 0;
  if (touchRead(2, st, 3)) {
    if (st[0] & 0x80) return;
    now = (st[1] | (st[2] << 8)) & 0x0FFF;
  }
  uint16_t changed = now ^ keys;
  if (!changed) return;
  for (uint8_t k = 0; k < 12; k++) {
    if (!(changed & (1 << k))) continue;
    if (now & (1 << k)) keyDown(k); else keyUp(k);
  }
  keys = now;
  ledDirty = uiDirty = true;
}

void setChannel(int ch) {
  if (ch == channel) return;
  for (uint8_t k = 0; k < 12; k++) keyUp(k);
  if (sustain) sendCC(channel, 64, 0);
  channel = ch;
  if (sustain) sendCC(channel, 64, 127);
}

struct Encoder {
  uint8_t a, b;
  volatile uint8_t state;
  volatile int ticks;
  void update() {
    static const int8_t table[16] = {0,-1,1,0, 1,0,0,-1, -1,0,0,1, 0,1,-1,0};
    state = ((state << 2) | (digitalRead(a) << 1) | digitalRead(b)) & 0x0F;
    ticks += table[state];
  }
  int take() {
    noInterrupts();
    int clicks = ticks / ENC_STEPS;
    ticks -= clicks * ENC_STEPS;
    interrupts();
    return ENC_REVERSE ? -clicks : clicks;
  }
};
Encoder enc1{PIN_ENC1_A, PIN_ENC1_B, 0, 0}, enc2{PIN_ENC2_A, PIN_ENC2_B, 0, 0};
void isr1() { enc1.update(); }
void isr2() { enc2.update(); }

void handleEncoders() {
  int d = enc1.take();
  if (d) {
    Knob &k = knobs[knobSel];
    k.value = constrain(k.value + d * 4, 0, 127);
    sendCC(channel, k.cc, k.value);
    uiDirty = true;
  }
  d = enc2.take();
  if (d) {
    if (param == P_VELOCITY) velocity = constrain(velocity + d * 4, 1, 127);
    if (param == P_CHANNEL) setChannel(constrain(channel + d, 0, 15));
    if (param == P_PROGRAM) {
      program = constrain(program + d, 0, 127);
      midiSend(0xC0 | channel, program, 0);
    }
    if (param == P_OCTAVE) octave = constrain(octave + d, 0, 8);
    if (param == P_MODE) mode = Mode(constrain(mode + d, 0, MODE_COUNT - 1));
    uiDirty = ledDirty = true;
  }
}

struct Button {
  uint8_t pin;
  bool down = false, pressed = false, released = false;
  uint32_t changedAt = 0;
  void update() {
    pressed = released = false;
    bool raw = digitalRead(pin) == LOW;
    if (raw != down && millis() - changedAt > 10) {
      down = raw;
      changedAt = millis();
      (down ? pressed : released) = true;
    }
  }
};
Button btn[6], knobBtn1, knobBtn2;

void handleButtons() {
  for (auto &b : btn) b.update();
  knobBtn1.update();
  knobBtn2.update();

  for (uint8_t i = 0; i < 6; i++) {
    uint8_t note = 36 + i;
    if (btn[i].pressed) {
      noteRefs[9][note]++;
      midiSend(0x99, note, velocity);
    }
    if (btn[i].released && noteRefs[9][note] && --noteRefs[9][note] == 0)
      midiSend(0x89, note, 0);
    if (btn[i].pressed || btn[i].released) uiDirty = true;
  }
  static bool held = false;
  if (knobBtn1.pressed) held = false;
  if (knobBtn1.down && !held && millis() - knobBtn1.changedAt > 1000) {
    held = true;
    panic();
    uiDirty = ledDirty = true;
  }
  if (knobBtn1.released && !held) {
    knobSel = (knobSel + 1) % KNOB_COUNT;
    uiDirty = true;
  }
  if (knobBtn2.pressed) {
    param = (param + 1) % P_COUNT;
    uiDirty = true;
  }
}

void updateLeds() {
  static uint32_t last = 0;
  uint32_t effect = cfg[S_EFFECT];
  bool animated = effect == 1 || effect == 3;
  if (!ledDirty && !(animated && millis() - last >= 30)) return;
  last = millis();
  ledDirty = false;
  const uint16_t BLACK_KEYS = 0b010101001010;
  leds.setBrightness(cfg[S_BRIGHT]);
  for (uint8_t k = 0; k < 12; k++) {
    uint32_t c = cfg[S_NOTES + mode];
    if (effect == 1) c = leds.ColorHSV(millis() * 12 + k * 5461, 255, 80);
    if (effect == 2) c = 0;
    if (effect == 3) {
      uint32_t p = millis() % 4000;
      uint32_t level = 30 + (p < 2000 ? p : 4000 - p) * 225 / 2000;
      c = leds.Color(((c >> 16) & 255) * level / 255, ((c >> 8) & 255) * level / 255,
                     (c & 255) * level / 255);
    }
    if (cfg[S_DIM] && (BLACK_KEYS & (1 << k))) c = (c >> 2) & 0x3F3F3F;
    if (keys & (1 << k)) c = cfg[S_PRESS];
    leds.setPixelColor(k, c);
  }
  leds.show();
}

void drawUi() {
  oled.clearDisplay();
  oled.setTextColor(SSD1306_WHITE);
  oled.setTextSize(2);
  oled.setCursor(0, 0);
  oled.print(MODE_NAMES[mode]);
  oled.setCursor(92, 0);
  oled.printf("o%d", octave);

  oled.setTextSize(1);
  oled.setCursor(0, 20);
  oled.printf("K1 %s (CC%d): %d", knobs[knobSel].name, knobs[knobSel].cc, knobs[knobSel].value);
  oled.setCursor(0, 32);
  if (param == P_VELOCITY) oled.printf("K2 Velocity: %d", velocity);
  if (param == P_CHANNEL) oled.printf("K2 Channel: %d", channel + 1);
  if (param == P_PROGRAM) oled.printf("K2 Program: %d", program);
  if (param == P_OCTAVE) oled.printf("K2 Octave: %d", octave);
  if (param == P_MODE) oled.printf("K2 Mode: %s", MODE_NAMES[mode]);
  oled.setCursor(0, 44);
  if (!touchOk) oled.print("TOUCH CHIP NOT FOUND");
  else {
    for (uint8_t i = 0; i < 6; i++)
      if (btn[i].down) oled.printf("PAD%d ", i + 1);
  }
  oled.setCursor(0, 56);
  for (uint8_t k = 0; k < 12; k++)
    if (keys & (1 << k)) { oled.print(NOTE_NAMES[k]); oled.print(' '); }
}

void serviceDisplay() {
  static int page = -1;
  if (!oledOk) return;
  if (page < 0) {
    if (!uiDirty) return;
    uiDirty = false;
    drawUi();
    page = 0;
  }
  Wire.beginTransmission(OLED_ADDR);
  const uint8_t cmd[] = {0x00, 0x21, 0, 127, 0x22, (uint8_t)page, 7};
  Wire.write(cmd, sizeof(cmd));
  Wire.endTransmission();
  const uint8_t *buf = oled.getBuffer() + page * 128;
  for (uint8_t x = 0; x < 128; x += 32) {
    Wire.beginTransmission(OLED_ADDR);
    Wire.write(0x40);
    Wire.write(buf + x, 32);
    Wire.endTransmission();
  }
  if (++page == 8) page = -1;
}

void applySetting(int i) {
  if (i == S_VELOCITY) velocity = cfg[i];
  if (i == S_CHANNEL) setChannel(cfg[i] - 1);
  if (i == S_TOUCH && touchOk)
    for (uint8_t k = 0; k < 12; k++) touchWrite(16 + k, cfg[i]);
  ledDirty = uiDirty = true;
}

void sendSettings() {
  Serial.print("AXIOM");
  for (int i = 0; i < S_COUNT; i++) {
    uint32_t v = cfg[i];
    if (i == S_VELOCITY) v = velocity;
    if (i == S_CHANNEL) v = channel + 1;
    Serial.printf(" %s=%lu", SPEC[i].name, (unsigned long)v);
  }
  Serial.println();
}

void runCommand(char *line) {
  char name[12];
  unsigned long v;
  if (!strcmp(line, "get")) sendSettings();
  else if (!strcmp(line, "save")) { saveSettings(); Serial.println("OK"); }
  else if (!strcmp(line, "defaults")) {
    loadDefaults();
    for (int i = 0; i < S_COUNT; i++) applySetting(i);
    sendSettings();
  } else if (sscanf(line, "set %11s %lu", name, &v) == 2) {
    for (int i = 0; i < S_COUNT; i++)
      if (!strcmp(name, SPEC[i].name)) {
        cfg[i] = constrain((uint32_t)v, SPEC[i].lo, SPEC[i].hi);
        applySetting(i);
      }
  }
}

void serviceSerial() {
  static char line[48];
  static uint8_t len = 0;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n') { line[len] = 0; len = 0; runCommand(line); }
    else if (c != '\r' && len < sizeof(line) - 1) line[len++] = c;
  }
}

void setup() {
  TinyUSBDevice.setManufacturerDescriptor("AXIOM");
  TinyUSBDevice.setProductDescriptor("AXIOM MIDI");
  Serial.begin(115200);
  usbMidi.begin();
  if (TinyUSBDevice.mounted()) {
    TinyUSBDevice.detach();
    delay(10);
    TinyUSBDevice.attach();
  }

  for (uint8_t i = 0; i < 6; i++) {
    btn[i].pin = BTN_PINS[i];
    pinMode(BTN_PINS[i], INPUT_PULLUP);
  }
  knobBtn1.pin = PIN_ENC1_SW;
  knobBtn2.pin = PIN_ENC2_SW;
  const uint8_t inputs[] = {PIN_ENC1_A, PIN_ENC1_B, PIN_ENC1_SW, PIN_ENC2_A, PIN_ENC2_B, PIN_ENC2_SW};
  for (uint8_t p : inputs) pinMode(p, INPUT_PULLUP);
  delay(5);
  enc1.update(); enc1.ticks = 0;
  enc2.update(); enc2.ticks = 0;
  attachInterrupt(digitalPinToInterrupt(PIN_ENC1_A), isr1, CHANGE);
  attachInterrupt(digitalPinToInterrupt(PIN_ENC1_B), isr1, CHANGE);
  attachInterrupt(digitalPinToInterrupt(PIN_ENC2_A), isr2, CHANGE);
  attachInterrupt(digitalPinToInterrupt(PIN_ENC2_B), isr2, CHANGE);

  loadSettings();
  velocity = cfg[S_VELOCITY];
  channel = cfg[S_CHANNEL] - 1;
  leds.begin();

  Wire.setSDA(PIN_SDA);
  Wire.setSCL(PIN_SCL);
  Wire.begin();
  Wire.setClock(400000);
  Wire.setTimeout(25, true);
  delay(100);
  oledOk = oled.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR, false, false);
  touchOk = touchBegin();
  applySetting(S_TOUCH);
}

void loop() {
  static uint32_t lastScan = 0;
  handleButtons();
  handleEncoders();
  if (touchOk && millis() - lastScan >= 4) {
    lastScan = millis();
    scanKeys();
  }
  updateLeds();
  serviceDisplay();
  serviceSerial();
  while (usbMidi.available()) usbMidi.read();
}
