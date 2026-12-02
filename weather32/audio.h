// Sound: the board's ES8311 codec on I2S, with the speaker amplifier enabled by GPIO 46.
// Everything is synthesised (no sound files): a task on core 0 fills the I2S buffers with
//   rain   - a soft hiss with single drops ticking in it, denser and louder for heavier rain
//   wind   - a whoosh that rises and falls with gusts, only when it's windy
//   thunder - a rolling rumble a moment after each lightning flash, with a crack for close ones
//   chime  - two soft bell notes (on the hour, if turned on)
// Drops and bells are resonators struck by an impulse: two multiplies a sample, no sinf.
#pragma once
#include <Wire.h>
#include <ESP_I2S.h>

namespace audio {

const int RATE = 22050, BLOCK = 256;
const uint8_t ES8311 = 0x18;
const int PIN_MCLK = 16, PIN_BCLK = 9, PIN_WS = 45, PIN_DOUT = 8, PIN_DIN = 10, PIN_PA = 46;

I2SClass i2s;
bool ok = false;

bool wr(uint8_t reg, uint8_t v) {
  Wire.beginTransmission(ES8311);
  Wire.write(reg);
  Wire.write(v);
  return Wire.endTransmission() == 0;
}

// codec as I2S slave, MCLK = 256 x sample rate from the ESP32, 16-bit I2S, DAC to the speaker output
bool codecInit() {
  bool good = wr(0x00, 0x1F);  // reset
  delay(20);
  good &= wr(0x00, 0x00);
  good &= wr(0x00, 0x80);  // power on, slave
  if (!good) return false;
  wr(0x01, 0x3F);  // clocks on, MCLK from its pin
  wr(0x02, 0x00);  // pre-divide 1, multiply 1
  wr(0x03, 0x10);  // ADC fs mode single speed, OSR 16
  wr(0x04, 0x10);  // DAC OSR 16
  wr(0x05, 0x00);  // ADC, DAC clock dividers 1
  wr(0x06, 0x03);  // BCLK = MCLK / 4
  wr(0x07, 0x00);  // LRCK = MCLK / 256
  wr(0x08, 0xFF);
  wr(0x09, 0x0C);  // DAC input: I2S, 16 bit
  wr(0x0A, 0x0C);  // ADC output: I2S, 16 bit
  wr(0x0B, 0x00);
  wr(0x0C, 0x00);
  wr(0x10, 0x1F);  // analog: references, bias
  wr(0x11, 0x7F);
  wr(0x13, 0x10);  // output drive for the speaker amplifier
  wr(0x1B, 0x0A);
  wr(0x1C, 0x6A);
  wr(0x0D, 0x01);  // power up the analog circuits
  wr(0x0E, 0x02);
  wr(0x12, 0x00);  // DAC on
  wr(0x14, 0x1A);
  wr(0x15, 0x40);
  wr(0x37, 0x08);  // DAC: bypass the equaliser
  wr(0x45, 0x00);
  wr(0x32, 0xBF);  // DAC volume 0 dB (set by setVolume)
  wr(0x31, 0x00);  // unmute
  return true;
}

// 0..100; the codec's DAC volume is 0.5 dB a step, 0xBF = 0 dB
void setVolume(int pct) {
  pct = constrain(pct, 0, 100);
  wr(0x32, pct == 0 ? 0 : 0xBF - (100 - pct) * 120 / 100);  // 0 dB down to -60 dB
}

// ---- what to play: set from the drawing loop ---------------------------------------------------
volatile float wantRain = 0;    // 0..1
volatile float wantWind = 0;    // 0..1
volatile bool quiet = true;     // everything fades out (night, loading screen, sound off)
volatile int thunderReq = 0;    // bumped for each lightning flash
volatile int chimeReq = 0;      // bumped for each chime

// ---- synthesis ------------------------------------------------------------------------------
uint32_t rng = 0x9E3779B9;
inline float noise() {  // -1..1
  rng ^= rng << 13;
  rng ^= rng >> 17;
  rng ^= rng << 5;
  return (int32_t)rng * (1.0f / 2147483648.0f);
}
inline float rnd() { return (rng = rng * 1664525 + 1013904223) * (1.0f / 4294967296.0f); }  // 0..1

// a decaying sine: struck with an impulse, rings at freq, falling to 1/e in `decay` seconds
struct Res {
  float y1 = 0, y2 = 0, c = 0, r2 = 0;
  void strike(float freq, float decay, float amp) {
    float r = expf(-1.0f / (decay * RATE)), w = 2 * PI * freq / RATE;
    c = 2 * r * cosf(w);
    r2 = r * r;
    y1 += amp * sinf(w);  // adds to whatever it's still ringing
    live = true;
  }
  void check() { live = fabsf(y1) + fabsf(y2) > 1e-5f; }  // once a block
  bool live = false;  // still audible: silent ones are skipped
  inline float tick() {
    if (!live) return 0;
    float y = c * y1 - r2 * y2;
    y2 = y1;
    y1 = y;
    return y;
  }
};

struct Thunder {
  int wait = 0;          // samples before it's heard (light travels faster than sound)
  int t = 0, len = 0;    // samples since it started, and how long it lasts
  float amp = 0, crack = 0, lp1 = 0, lp2 = 0, roll = 0, rollTo = 0;
  bool on = false;
};

void task(void *) {
  static int16_t buf[BLOCK * 2];
  static Res drops[10], bells[6];
  static Thunder th[2];
  int nextDrop = 0, nextBell = 0, chimeSeen = chimeReq, thunderSeen = thunderReq, bell2 = -1;
  float rain = 0, wind = 0, master = 0;                        // smoothed levels
  float hpL = 0, lpL = 0, hpR = 0, lpR = 0;                     // rain hiss filters
  float wLow = 0, wBand = 0, wFreq = 500, wFreqTo = 500, gust = 1, gustTo = 1;  // wind filter
  float swell = 1, swellTo = 1;
  bool paOn = true;
  uint32_t silentBlocks = 0;
  for (;;) {
    // per block: follow the targets smoothly (~1.5 s), pick new drift targets, start new sounds
    const float k = 1.0f - expf(-(float)BLOCK / (1.5f * RATE));
    rain += (wantRain - rain) * k;
    wind += (wantWind - wind) * k;
    master += ((quiet ? 0.0f : 1.0f) - master) * k;
    if (rnd() < 0.01f) wFreqTo = 300 + rnd() * 600;
    if (rnd() < 0.02f) gustTo = 0.45f + rnd() * 0.8f;
    if (rnd() < 0.01f) swellTo = 0.8f + rnd() * 0.35f;
    if (thunderReq != thunderSeen) {
      thunderSeen = thunderReq;
      for (auto &h : th)
        if (!h.on) {
          float near = rnd();  // 1: close by
          h = Thunder();
          h.on = true;
          h.wait = (int)((0.3f + (1 - near) * 2.2f) * RATE);
          h.len = (int)((2.5f + rnd() * 2.5f) * RATE);
          h.amp = 0.35f + 0.45f * near;
          h.crack = near > 0.6f ? (near - 0.6f) * 2.0f : 0;
          break;
        }
    }
    if (chimeReq != chimeSeen) {
      chimeSeen = chimeReq;
      bell2 = (int)(0.38f * RATE);
      bells[0].strike(1318.5f, 1.6f, 0.16f);  // E6, with a bell's inharmonic partials
      bells[1].strike(1318.5f * 2.76f, 0.5f, 0.05f);
      bells[2].strike(1318.5f * 5.4f, 0.2f, 0.02f);
    }
    for (auto &dr : drops) dr.check();
    for (auto &bl : bells) bl.check();
    bool any = master > 0.002f;
    for (auto &h : th) any |= h.on;
    any |= bell2 >= 0;
    for (auto &bl : bells) any |= bl.live;

    for (int i = 0; i < BLOCK; i++) {
      float l = 0, r = 0;
      if (master > 0.002f) {
        // rain: hiss, band-limited (cut the hum below and the fizz above)
        if (rain > 0.002f) {
          float a = 0.25f + 0.35f * rain;  // heavier rain is brighter
          lpL += (noise() - lpL) * a;
          hpL += (lpL - hpL) * 0.03f;
          lpR += (noise() - lpR) * a;
          hpR += (lpR - hpR) * 0.03f;
          swell += (swellTo - swell) * 0.00002f;
          float g = rain * rain * 0.32f * swell;
          l += (lpL - hpL) * g;
          r += (lpR - hpR) * g;
          // single drops: more of them, and louder, the heavier it is
          if (--nextDrop <= 0) {
            drops[(int)(rnd() * 10)].strike(1400 + rnd() * 3600, 0.004f + rnd() * 0.01f, (0.08f + rnd() * 0.25f) * rain);
            float perSec = 3 + 45 * rain * rain;
            nextDrop = (int)(-logf(1 - rnd() * 0.999f) * RATE / perSec);
          }
        }
        float d = 0;
        for (auto &dr : drops) d += dr.tick();
        l += d;
        r += d;
        // wind: brown-ish noise through a slowly wandering band-pass, rising and falling in gusts
        if (wind > 0.002f) {
          wFreq += (wFreqTo - wFreq) * 0.00005f;
          gust += (gustTo - gust) * 0.00003f;
          float f = 2 * sinf(PI * wFreq / RATE);
          float hi = noise() - wLow - 1.2f * wBand;  // state-variable filter, Q about 0.8
          wBand += f * hi;
          wLow += f * wBand;
          float s = wBand * wind * gust * 0.5f;
          l += s;
          r += s;
        }
        l *= master;  // the ambience fades in and out as a whole
        r *= master;
      }
      // thunder: a rumble that rolls (its loudness wanders), and for a close strike a crack first
      for (auto &h : th) {
        if (!h.on) continue;
        if (h.wait > 0) {
          h.wait--;
          continue;
        }
        float t = (float)h.t / RATE;
        float env = min(1.0f, t / 0.06f) * expf(-t / (h.len / (float)RATE * 0.35f));
        if ((h.t & 511) == 0) h.rollTo = 0.35f + rnd() * 0.9f;
        h.roll += (h.rollTo - h.roll) * 0.0015f;
        float n = noise();
        h.lp1 += (n - h.lp1) * 0.06f;      // low rumble
        h.lp2 += (h.lp1 - h.lp2) * 0.15f;
        float s = h.lp2 * 3.2f * env * h.roll * h.amp;
        if (h.crack > 0 && t < 0.25f) s += n * h.crack * 0.35f * expf(-t / 0.05f);
        l += s * master;
        r += s * master;
        if (++h.t >= h.len) h.on = false;
      }
      // chime: second note after the first
      if (bell2 >= 0 && bell2-- == 0) {
        bells[3].strike(1046.5f, 2.0f, 0.16f);  // C6
        bells[4].strike(1046.5f * 2.76f, 0.6f, 0.05f);
        bells[5].strike(1046.5f * 5.4f, 0.25f, 0.02f);
      }
      float b = 0;
      for (auto &bl : bells) b += bl.tick();
      l += b * master;
      r += b * master;
      // soft clip
      l = l > 1 ? 1 : l < -1 ? -1 : l * (1.5f - 0.5f * l * l);
      r = r > 1 ? 1 : r < -1 ? -1 : r * (1.5f - 0.5f * r * r);
      buf[i * 2] = (int16_t)(l * 30000);
      buf[i * 2 + 1] = (int16_t)(r * 30000);
    }
    // amplifier off after a few seconds of silence (no hiss at night), back on when there's sound
    silentBlocks = any ? 0 : silentBlocks + 1;
    bool wantPa = silentBlocks < (uint32_t)(3 * RATE / BLOCK);
    if (wantPa != paOn) {
      paOn = wantPa;
      digitalWrite(PIN_PA, paOn ? HIGH : LOW);
    }
    i2s.write((uint8_t *)buf, sizeof buf);  // waits while the DMA buffers are full
  }
}

bool begin(int volume) {
  pinMode(PIN_PA, OUTPUT);
  digitalWrite(PIN_PA, LOW);
  i2s.setPins(PIN_BCLK, PIN_WS, PIN_DOUT, PIN_DIN, PIN_MCLK);
  if (!i2s.begin(I2S_MODE_STD, RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO)) return false;
  if (!codecInit()) return false;
  setVolume(volume);
  digitalWrite(PIN_PA, HIGH);  // amplifier on
  // above the frame sender on core 0, so the sound never stutters; it sleeps in i2s.write
  xTaskCreatePinnedToCore(task, "audio", 6144, nullptr, 4, nullptr, 0);
  ok = true;
  return true;
}

}  // namespace audio
