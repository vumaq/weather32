// Sound: the board's ES8311 codec on I2S, with the speaker amplifier enabled by GPIO 46.
// A task on core 0 fills the I2S buffers with
//   rain    - recordings (sounds.h), light to heavy, looped and blended by how heavy it is
//   thunder - a recorded strike a moment after each lightning flash: a different one each time, a little
//             faster or slower, nearer or further
//   wind    - synthesised: a whoosh that rises and falls with gusts, only when it's windy
//   chime   - synthesised: two soft bell notes (on the hour, if turned on)
// Bells are resonators struck by an impulse: two multiplies a sample, no sinf.
#pragma once
#include <Wire.h>
#include <ESP_I2S.h>
#include "sounds.h"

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
volatile float thunderNear = 1; // with it: 1 overhead .. 0 far away
volatile int chimeReq = 0;      // bumped for each chime
volatile int blipReq = 0;       // bumped for a short note (volume changed, sound on)
volatile int demoReq = 0;       // bumped for the demo mode chime (a rising arpeggio)
// back to the screen: flash when the thunder's clap is heard (flashReq bumped; flash at flashAt)
volatile int flashReq = 0;
volatile uint32_t flashAt = 0;
volatile float flashNear = 1;
const uint32_t LATENCY_MS = 70;
const float RAIN_GAIN = 0.5f;  // rain against the thunder and chime: a background, not the main thing  // from working out a sample to hearing it (the DMA buffers)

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

// ---- recorded clips (sounds.h): 4-bit IMA ADPCM at CLIP_RATE, played back at any speed ----------
static const int16_t ADPCM_STEPS[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80,
    88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544,
    598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749,
    3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487,
    12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
static const int8_t ADPCM_INDEX[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

struct Player {
  const Clip *c = nullptr;
  bool loop = false, on = false;
  uint32_t pos = 0, frac = 0;  // in clip samples, and a 16-bit fraction of one
  uint32_t step = 0;           // per output sample, 16.16 fixed point
  int32_t k = -1;              // the clip sample s1 holds (s0 is the one before)
  int32_t pred = 0;
  int idx = 0;
  float s0 = 0, s1 = 0, gain = 0, near = 1;
  int wait = 0;                // output samples before it starts
  bool flashed = true;         // thunder: the screen has been told about the clap

  void rewind() {
    pred = c->pred0;
    idx = c->idx0;
    k = -1;
    s1 = pred / 32768.0f;
  }
  void start(const Clip *clip, float speed, bool looping) {
    c = clip;
    loop = looping;
    step = (uint32_t)(speed * CLIP_RATE / RATE * 65536);
    pos = frac = 0;
    rewind();
    s0 = s1;
    on = true;
  }
  inline float next() {  // one decoded clip sample
    k++;
    uint8_t code = (c->data[k >> 1] >> ((k & 1) * 4)) & 15;
    int st = ADPCM_STEPS[idx], d = st >> 3;
    if (code & 4) d += st;
    if (code & 2) d += st >> 1;
    if (code & 1) d += st >> 2;
    pred += (code & 8) ? -d : d;
    pred = pred > 32767 ? 32767 : pred < -32768 ? -32768 : pred;
    idx += ADPCM_INDEX[code & 7];
    idx = idx < 0 ? 0 : idx > 88 ? 88 : idx;
    return pred / 32768.0f;
  }
  inline float tick() {
    if (!on) return 0;
    if (wait > 0) {
      wait--;
      return 0;
    }
    int32_t ip = pos;
    while (k < ip + 1) {
      if (k + 1 >= (int32_t)c->samples) {  // the end
        if (!loop) {
          on = false;
          return 0;
        }
        pos -= c->samples;  // round again (the loop's end runs into its start)
        ip = pos;
        rewind();
        k = -1;
        s0 = s1;
        continue;
      }
      s0 = s1;
      s1 = next();
    }
    float f = frac * (1.0f / 65536);
    frac += step;
    pos += frac >> 16;
    frac &= 0xFFFF;
    return (s0 + (s1 - s0) * f) * gain;
  }
};

void task(void *) {
  static int16_t buf[BLOCK * 2];
  static Res bells[6];
  static Player rainP[N_RAIN], th[2];
  int chimeSeen = chimeReq, thunderSeen = thunderReq, blipSeen = blipReq, bell2 = -1, lastClip = -1;
  static Res blip, blip2;
  // demo chime: C6 E6 G6 C7 rising, then a soft high E7 to finish; each a bell with a quieter partial
  static const float ARP_HZ[5] = {1046.5f, 1318.5f, 1568.0f, 2093.0f, 2637.0f};
  static const float ARP_AT[5] = {0, 0.11f, 0.22f, 0.33f, 0.52f};   // seconds after the start
  static const float ARP_AMP[5] = {0.10f, 0.10f, 0.11f, 0.13f, 0.05f};
  static Res arp[10];
  int demoSeen = demoReq, arpNext = 5;
  uint32_t arpT = 0;  // samples since it started
  float rain = 0, wind = 0, master = 0;  // smoothed levels
  float rainG[N_RAIN] = {0};
  float wLow = 0, wBand = 0, wFreq = 500, wFreqTo = 500, gust = 1, gustTo = 1;  // wind filter
  bool paOn = true;
  uint32_t silentBlocks = 0;
  for (int i = 0; i < N_RAIN; i++) rainP[i].start(&RAIN_LOOPS[i], 1.0f, true);
  for (;;) {
    // per block: follow the targets smoothly (~1.5 s), pick new drift targets, start new sounds
    const float k = 1.0f - expf(-(float)BLOCK / (1.5f * RATE));
    rain += (wantRain - rain) * k;
    wind += (wantWind - wind) * k;
    master += ((quiet ? 0.0f : 1.0f) - master) * k;
    if (rnd() < 0.01f) wFreqTo = 300 + rnd() * 600;
    if (rnd() < 0.02f) gustTo = 0.45f + rnd() * 0.8f;
    // rain: the recordings, light to heavy, each loudest at its own level, blended between
    for (int i = 0; i < N_RAIN; i++) {
      float at = 0.2f + 0.25f * i;
      float g = max(0.0f, 1 - fabsf(rain - at) / 0.25f) * min(1.0f, rain / 0.15f) * (0.45f + 0.55f * rain) *
                RAIN_GAIN;
      rainP[i].gain = g * master;
    }
    if (thunderReq != thunderSeen) {
      thunderSeen = thunderReq;
      bool started = false;
      for (auto &h : th)
        if (!h.on) {
          started = true;
          float near = thunderNear;  // 1: overhead
          // a close strike: one with a crack; further off: one that rumbles. Never the same twice running
          bool wantSharp = near > 0.6f;
          int c = -1;
          for (int tries = 0; tries < 40 && c < 0; tries++) {
            int k = (int)(rnd() * N_THUNDER) % N_THUNDER;
            if (THUNDER[k].sharp == wantSharp && (k != lastClip || tries > 30)) c = k;
          }
          if (c < 0) c = (int)(rnd() * N_THUNDER) % N_THUNDER;  // none of that kind
          lastClip = c;
          h.start(&THUNDER[c], 0.85f + rnd() * 0.3f, false);  // a little slower or faster: deeper or brighter
          h.wait = 0;
          h.gain = 0.45f + 0.55f * near;
          h.near = near;
          h.flashed = false;  // the screen flashes when it reaches its clap
          break;
        }
      if (!started) {  // both busy: flash anyway
        flashNear = thunderNear;
        flashAt = millis();
        flashReq++;
      }
    }
    if (blipReq != blipSeen) {
      blipSeen = blipReq;
      blip.strike(1567.98f, 0.12f, 0.2f);  // G6, short
      blip2.strike(1567.98f * 2.76f, 0.05f, 0.04f);
    }
    if (chimeReq != chimeSeen) {
      chimeSeen = chimeReq;
      bell2 = (int)(0.38f * RATE);
      bells[0].strike(1318.5f, 1.6f, 0.16f);  // E6, with a bell's inharmonic partials
      bells[1].strike(1318.5f * 2.76f, 0.5f, 0.05f);
      bells[2].strike(1318.5f * 5.4f, 0.2f, 0.02f);
    }
    if (demoReq != demoSeen) {
      demoSeen = demoReq;
      arpNext = 0;
      arpT = 0;
    }
    for (auto &a : arp) a.check();
    for (auto &bl : bells) bl.check();
    blip.check();
    blip2.check();
    bool any = master > 0.002f || blip.live || arpNext < 5;
    for (auto &a : arp) any |= a.live;
    for (auto &h : th) any |= h.on;
    any |= bell2 >= 0;
    for (auto &bl : bells) any |= bl.live;

    for (int i = 0; i < BLOCK; i++) {
      float l = 0, r = 0;
      for (auto &p : rainP)
        if (p.gain > 0.001f) l += p.tick();
      for (auto &h : th) l += h.tick() * master;
      // wind: brown-ish noise through a slowly wandering band-pass, rising and falling in gusts
      if (wind > 0.002f && master > 0.002f) {
        wFreq += (wFreqTo - wFreq) * 0.00005f;
        gust += (gustTo - gust) * 0.00003f;
        float f = 2 * sinf(PI * wFreq / RATE);
        float hi = noise() - wLow - 1.2f * wBand;  // state-variable filter, Q about 0.8
        wBand += f * hi;
        wLow += f * wBand;
        l += wBand * wind * gust * 0.5f * master;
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
      l += blip.tick() + blip2.tick();  // heard even when the rest is quiet: it's the answer to a tap
      if (arpNext < 5 && arpT++ >= (uint32_t)(ARP_AT[arpNext] * RATE)) {
        float f = ARP_HZ[arpNext], a = ARP_AMP[arpNext];
        arp[arpNext * 2].strike(f, arpNext == 3 ? 1.4f : 0.9f, a);
        arp[arpNext * 2 + 1].strike(f * 2.0f, 0.25f, a * 0.3f);  // an octave up, brief: a glassy edge
        arpNext++;
      }
      for (auto &a : arp) l += a.tick();
      // soft clip
      l = l > 1 ? 1 : l < -1 ? -1 : l * (1.5f - 0.5f * l * l);
      r = l;  // one speaker
      buf[i * 2] = (int16_t)(l * 30000);
      buf[i * 2 + 1] = (int16_t)(r * 30000);
    }
    // thunder: tell the screen when the clap it has just worked out will be heard
    for (auto &h : th)
      if (h.on && !h.flashed && h.wait == 0 && h.pos >= h.c->peak) {
        h.flashed = true;
        flashNear = h.near;
        flashAt = millis() + LATENCY_MS;
        flashReq++;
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
