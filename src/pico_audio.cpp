/* pico_audio.cpp — PWM audio implementation. */
/* (PICO_FRUITJAM: I2S to the Fruit Jam's TLV320DAC3100 instead - the first
 * block below; the PWM code is the #else.) */

#include <Arduino.h>
#ifdef PICO_FRUITJAM
#include <I2S.h>
#include <hardware/clocks.h>
#include <PicoTlv320.hpp>
#else
#include <PWMAudio.h>
#endif
#include "pico_audio.h"
#include "pico_board.h"
#ifdef PICO_XL
#include "xl_board.h"                    /* xl_dbg: the 5 s sound line on the debug UART too */
#endif

#ifdef PICO_FRUITJAM
/* ---- I2S + TLV320DAC3100 (Adafruit Fruit Jam) ----------------------------
 *
 * arduino-pico's I2S class (the same AudioBufferManager ring as PWMAudio,
 * DMA_IRQ_0) sends 16-bit stereo frames - the mono sample in both halves -
 * at the emulator's rate: BCLK = 32 x rate (22050 Hz: 705.6 kHz). The codec
 * has no MCLK; its PLL runs from BCLK, so the codec is configured once BCLK
 * runs. Its driver is PicoMultiTrackAudio's PicoTlv320 (only that: the
 * Impl header below, none of the mixer), on the SDK's I2C, not Wire.
 *
 * At 200 MHz no PIO divider is exact at 22050 Hz (22050 has factors 3 and
 * 7), so BCLK has fractional jitter; -DA8_SAMPLE_RATE=25000 gives an exact
 * divider (125) to compare on the bench.
 *
 * Volume stays in the sample path (the same curve as PWM); the codec sits
 * at fixed levels. Amp on / off = the DAC's soft mute (no pop). Output:
 * headphones while some are plugged in, else the speaker (A8_TLV_OUTPUT
 * forces 1 headphones, 2 speaker, 3 both; serial keys, main.cpp). */
#include <PicoTlv320Impl.hpp>          /* the driver's code: in this one file */
#ifdef A8_HDMI_AUDIO
#include "a8_display.h"                  /* sound over HDMI (a8_display.cpp) */
#endif

#ifndef A8_I2S_BCLK_PIN
#define A8_I2S_BCLK_PIN 26             /* WS = 27 (BCLK + 1) */
#endif
#ifndef A8_I2S_DATA_PIN
#define A8_I2S_DATA_PIN 24             /* DIN to the codec */
#endif
#ifndef A8_TLV_SDA_PIN
#define A8_TLV_SDA_PIN 20              /* I2C0, shared with STEMMA QT and HDMI DDC */
#endif
#ifndef A8_TLV_SCL_PIN
#define A8_TLV_SCL_PIN 21
#endif
#ifndef A8_TLV_RESET_PIN
#define A8_TLV_RESET_PIN 22            /* also the ESP32-C6's EN: resets it too */
#endif
#ifndef A8_TLV_OUTPUT
#define A8_TLV_OUTPUT 0                /* 0 auto (headset detect), 1 HP, 2 speaker, 3 both */
#endif

static I2S g_i2s(OUTPUT);
static PicoTlv320 g_codec;
static bool     g_codec_ok = false;
static bool     g_started    = false;
static int      g_sample_rate = 0;
static bool     g_amp_on = false;      /* unmuted (wanted); kept across suspend */
static int      g_output_mode = A8_TLV_OUTPUT;
// Volume 0..100 %, applied as gain = pct² / 10000 — the same perceptual
// curve PicoCartReader uses, so a given % sounds the same in both.
static volatile int g_volume_pct = 50;    /* default 50 %: full is too loud */
static volatile int g_gain       = 10000;   // pct², 0..10000

/* Health, reported every 5 s (pico_audio_report). */
static volatile uint32_t g_underruns = 0;      /* pushes that found the ring had run dry */
static volatile uint32_t g_stretched = 0;      /* samples played twice (ring under half) */
static volatile int      g_min_queued = 1 << 30;

#ifdef A8_HDMI_AUDIO
/* Sound over HDMI instead (serial key O, or A8_SOUND_HDMI from start-up):
 * the same samples go into this ring instead of the I2S one, and core 1
 * (a8_display.cpp) takes them two at a time into HDMI audio packets at
 * 44100 Hz. The emulator is paced by this ring as by the I2S one. I2S is
 * stopped and the codec muted meanwhile: two outputs would run off two
 * clocks (the crystal, the HDMI pixel clock) and drift apart. */
static const int HDMI_RING_DEFAULT = 512;              /* 23 ms; the packet queue adds 18 */
static int16_t   g_hring_mem[HDMI_RING_DEFAULT];
/* The ring, or a bigger one a game lends (pico_audio_hdmi_ring: the 2600's,
 * whose sound comes a frame - ~368 samples - at a time, near real time, so
 * 512 left it full one moment, dry the next: the TV dropped the sound and
 * the picture, Duo XL 2026-12-16). A power of two. */
static int16_t *volatile g_hring = g_hring_mem;
static volatile int g_hring_n = HDMI_RING_DEFAULT;
#define HDMI_RING g_hring_n
static volatile uint32_t g_hhead = 0, g_htail = 0;     /* core 0 writes, core 1 reads */
static volatile bool g_hdmi = false;
/* Before pico_audio_init: where the sound is to go (Settings > Sound
 * output); the HDMI output carries sound packets all along (a8_display.cpp),
 * so switching never restarts it. */
#ifndef A8_SOUND_HDMI
#define A8_SOUND_HDMI 0                  /* 1: sound over HDMI from start-up */
#endif
static bool g_hdmi_wanted = A8_SOUND_HDMI;

/* Sound output Auto on a board that can't see a TV (the Duo XL PCB: HDMI's
 * hot-plug goes to the ESP32-C3 only): the codec as before (headphones if
 * plugged in, else the speaker) and HDMI too. The codec's I2S paces the
 * emulator as always; the HDMI ring follows it (push_s16_raw): a sample
 * twice now and then while it is under half full, one left out while it is
 * full. Both clocks come from the one crystal, so that is a few samples a
 * second at most. Headphones / Speaker / Both / HDMI stay as they were. */
#ifndef A8_SOUND_AUTO_BOTH
#ifdef PICO_XL
#define A8_SOUND_AUTO_BOTH 1
#else
#define A8_SOUND_AUTO_BOTH 0
#endif
#endif
static volatile bool g_dual = false;                   /* codec + HDMI (Auto, above) */
static uint32_t g_hdup = 0;                            /* the HDMI copy's doubled samples (the report) */
static uint32_t g_hdrop = 0;                           /* ... and left out, its ring full (the report) */
/* Auto with a TV on HDMI (the Duo XL: its EDID answers on DDC - a8_settings
 * pico_audio_set_tv, once a second): the speaker muted, the sound on the TV
 * - before, the speaker played on beside it (bench 2026-12-16); as
 * Pico2Arcade's Auto. Headphones plugged in play on (they were wanted). Its
 * I2S runs on: it paces the emulator. */
static volatile bool g_tv = false;
static bool codec_on(void) {
    return g_amp_on && !(g_dual && g_tv && g_codec.output() == PicoTlv320::OUTPUT_SPEAKER);
}
static void codec_mute_apply(void) {
    if (g_started && !g_hdmi && g_codec.ready()) g_codec.setMute(!codec_on());
}
static void dual_update(void) {
    const bool want = A8_SOUND_AUTO_BOTH && g_started && !g_hdmi && g_output_mode == 0
                      && a8_display_hdmi_audio();
    if (want == g_dual) return;
    if (want) g_hhead = g_htail = 0;
    g_dual = want;
    Serial.printf("[audio] sound: %s%c", want ? "codec + HDMI (auto)" : "codec", 10);
    codec_mute_apply();
}
#define DUAL_UPDATE() dual_update()
extern "C" void pico_audio_set_tv(int tv) {
    if ((tv != 0) == g_tv) return;
    g_tv = tv != 0;
    codec_mute_apply();
    Serial.printf("[audio] %s%c", g_tv ? "a TV on HDMI: the speaker off (Auto)"
                                       : "no TV on HDMI: the speaker on (Auto)", 10);
}
#else
#define DUAL_UPDATE() ((void)0)
static bool codec_on(void) { return g_amp_on; }
extern "C" void pico_audio_set_tv(int tv) { (void)tv; }
#endif

static void i2s_start(int rate) {
    g_i2s.setBCLK(A8_I2S_BCLK_PIN);
    g_i2s.setDATA(A8_I2S_DATA_PIN);
    g_i2s.setBitsPerSample(16);
    // 8 buffers × 128 words = 1024 samples, as PWMAudio (see below).
    g_i2s.setBuffers(8, 128);
    bool ok = g_i2s.begin(rate);
    uint32_t sys = clock_get_hz(clk_sys), bclk = (uint32_t)rate * 32;
    Serial.printf("[audio] I2S %s: %d Hz, BCLK %lu Hz (GPIO %d, WS %d, DIN %d), "
                  "PIO divider %.4f (sys %lu MHz)\n",
                  ok ? "running" : "FAILED", rate, (unsigned long)bclk, A8_I2S_BCLK_PIN,
                  A8_I2S_BCLK_PIN + 1, A8_I2S_DATA_PIN, (double)sys / (2.0 * bclk),
                  (unsigned long)(sys / 1000000));
}

static PicoTlv320::Output wanted_output(void) {
    if (g_output_mode) return (PicoTlv320::Output)g_output_mode;
    PicoTlv320::Headset h = g_codec.headset();
    return (h == PicoTlv320::HEADSET_NONE || h == PicoTlv320::HEADSET_UNKNOWN)
           ? PicoTlv320::OUTPUT_SPEAKER : PicoTlv320::OUTPUT_HEADPHONE;
}

static const char *output_name(int o) {
    static const char *const n[4] = { "none", "headphones", "speaker", "speaker + headphones" };
    return n[o & 3];
}

extern "C" void pico_audio_init(int sample_rate) {
    if (g_started && sample_rate == g_sample_rate) return;
    if (g_started) {                    /* rate change: the codec's clocks too */
        g_codec.powerDown();
        g_i2s.end();
    } else {
        PicoTlv320::busBegin(i2c0, A8_TLV_SDA_PIN, A8_TLV_SCL_PIN);
        g_codec_ok = g_codec.begin(i2c0, PicoTlv320::DEFAULT_ADDRESS, A8_TLV_RESET_PIN);
        Serial.printf("[audio] TLV320DAC3100 at 0x%02x: %s\n", PicoTlv320::DEFAULT_ADDRESS,
                      g_codec_ok ? "found" : "NOT FOUND");
    }
    i2s_start(sample_rate);             /* BCLK first: the codec's PLL locks to it */
    g_sample_rate = sample_rate;
    g_started = true;
    if (!g_codec_ok) return;
    if (!g_codec.configure((uint32_t)sample_rate * 32, (uint32_t)sample_rate)) {
        Serial.println("[audio] codec configure FAILED (no clock solution?)");
        return;
    }
    const PicoTlv320Clocks &c = g_codec.clocks();
    Serial.printf("[audio] codec PLL P %u R %u J %u = %lu Hz, NDAC %u MDAC %u DOSR %u\n",
                  c.p, c.r, c.j, (unsigned long)c.pllHz, c.ndac, c.mdac, c.dosr);
    g_codec.enableHeadsetDetect(true);
    PicoTlv320::Output o = wanted_output();
    g_codec.setOutput(o);
    g_codec.setMute(!codec_on());
    Serial.printf("[audio] output: %s (%s)\n", output_name(o), g_output_mode ? "fixed" : "auto");
#ifdef A8_HDMI_AUDIO
    if (g_hdmi_wanted && a8_display_hdmi_audio()) {   /* HDMI has the sound from the start */
        g_codec.setMute(true);
        g_i2s.end();
        g_hhead = g_htail = 0;
        g_hdmi = true;
        Serial.printf("[audio] sound: HDMI (44100 Hz)%c", 10);
    }
#endif
    DUAL_UPDATE();
}

/* Flash writes: I2S off (its DMA can't ride out interrupts off, as PWM's),
 * the codec muted first so BCLK stopping isn't heard; it keeps its setup,
 * and its PLL locks again once BCLK is back. */
extern "C" void pico_audio_suspend(void) {
    if (!g_started) return;
#ifdef A8_HDMI_AUDIO
    if (g_hdmi) return;                  /* I2S is stopped (HDMI has the sound) */
#endif
    if (g_codec.ready()) {
        g_codec.setMute(true);
        delay(10);                       /* soft-step mute: up to ~128 samples (6 ms) */
    }
    g_i2s.end();
}
extern "C" void pico_audio_resume(void) {
    if (!g_started) return;
#ifdef A8_HDMI_AUDIO
    if (g_hdmi) return;
#endif
    i2s_start(g_sample_rate);
    if (g_codec.ready() && codec_on()) {
        delay(10);                       /* PLL lock (typically 10 ms) */
        g_codec.setMute(false);
    }
}

extern "C" void pico_audio_set_sample_rate(int sample_rate) {
    pico_audio_init(sample_rate);
}

/* As the PWM version below (the stretch while the ring is under half full,
 * and the DC blocker - see there), but each sample goes out as one stereo
 * word (it in both halves), written a block at a time. In RAM: it runs for
 * every sample, and from flash its loop would compete with the emulator's
 * per-scanline code for the XIP cache (config.h, A8_RAM). */
static const int RING_SAMPLES = 8 * 128;               /* setBuffers(8, 128): a word = a frame = a sample */
static int32_t  g_dc_x1 = 0, g_dc_y1 = 0;              /* DC blocker: last in, last out (x256) */
static uint32_t g_stretch_acc = 0;                     /* 16.16: due extra samples */

#ifdef A8_HDMI_AUDIO
/* The same as below, into the HDMI ring (amp off: silence). */
static size_t __not_in_flash_func(push_hdmi)(const int16_t *samples, size_t nsamp) {
    size_t written = 0;
    uint32_t head = g_hhead;
    int queued = (int)(head - g_htail);
    int room = HDMI_RING - queued;
    if (queued < g_min_queued) g_min_queued = queued;
    uint32_t step = queued < HDMI_RING / 2
        ? (uint32_t)(HDMI_RING / 2 - queued) * (65536 / 2) / (HDMI_RING / 2)
        : 0;
    const int32_t gain = g_amp_on ? g_gain : 0;
    while (written < nsamp && room > 0) {
        int32_t x = samples[written];
        g_dc_y1 += ((x - g_dc_x1) << 8) - (g_dc_y1 >> 10);   /* y = x - x1 + (1 - 1/1024) y1 */
        g_dc_x1 = x;
        int32_t s = (g_dc_y1 >> 8) * gain / 10000;
        if (s >  32767) s =  32767;
        if (s < -32768) s = -32768;
        g_hring[head++ & (HDMI_RING - 1)] = (int16_t)s;
        room--;
        written++;
        g_stretch_acc += step;
        if (g_stretch_acc >= 65536) {
            g_stretch_acc -= 65536;
            if (room > 0) { g_hring[head++ & (HDMI_RING - 1)] = (int16_t)s; room--; g_stretched++; }
        }
    }
    __dmb();                             /* the samples before the index (core 1 reads) */
    g_hhead = head;
    return written * 2;
}

/* Core 1 (a8_display.cpp): up to n samples out of the HDMI ring. */
extern "C" size_t __not_in_flash_func(pico_audio_hdmi_take)(int16_t *dst, size_t n) {
    uint32_t tail = g_htail, avail = g_hhead - tail;
    __dmb();
    if (avail < n) return 0;
    for (size_t i = 0; i < n; i++) dst[i] = g_hring[tail++ & (HDMI_RING - 1)];
    g_htail = tail;
    return n;
}

/* A game's own, bigger HDMI ring (n a power of two; the 2600: vcs_host.cpp,
 * in the 8-bit machine's idle RAM). The indexes go on as they were (core 1
 * may be taking meanwhile): what was queued is read from the new buffer -
 * a moment's noise at the game's start, then the ring as before. */
extern "C" void pico_audio_hdmi_ring(int16_t *buf, int n) {
#ifdef A8_HDMI_AUDIO
    if (!buf || n < HDMI_RING_DEFAULT || (n & (n - 1))) return;
    memset(buf, 0, (size_t)n * sizeof(int16_t));
    g_hring = buf;
    __dmb();
    g_hring_n = n;
    __dmb();
#else
    (void)buf; (void)n;
#endif
}

/* Sound to HDMI or back to the Fruit Jam's codec. */
extern "C" void pico_audio_set_hdmi(int on_) {
    const bool on = on_ != 0;
    if (on == g_hdmi || !g_started) return;
    if (on) {
        if (!a8_display_hdmi_audio()) {  /* (the output carries sound: nothing to restart) */
            Serial.printf("[audio] HDMI sound: not in this HDMI mode%c", 10);
            return;
        }
        if (g_codec.ready()) { g_codec.setMute(true); delay(10); }
        g_i2s.end();
        g_hhead = g_htail = 0;
        g_hdmi = true;
    } else {
        g_hdmi = false;                  /* nothing more into the ring: HDMI sends silence */
        i2s_start(g_sample_rate);
        if (g_codec.ready() && codec_on()) { delay(10); g_codec.setMute(false); }
    }
    g_min_queued = 1 << 30;
    g_stretched = 0;
    Serial.printf("[audio] sound: %s%c", g_hdmi ? "HDMI (44100 Hz)" : "Fruit Jam", 10);
    DUAL_UPDATE();
}
extern "C" void pico_audio_toggle_hdmi(void) { pico_audio_set_hdmi(!g_hdmi); }
#endif

/* (pico_audio_push_s16 is at the end: it mixes the beep in, then this) */
static size_t __not_in_flash_func(push_s16_raw)(const void *data, size_t bytes) {
    if (!g_started || bytes < 2) return 0;
#ifdef A8_HDMI_AUDIO
    if (g_hdmi) return push_hdmi((const int16_t *)data, bytes / 2);
#endif
    if (g_i2s.getUnderflow()) g_underruns++;           /* the DMA found no buffer: silence played */
    const int16_t *samples = (const int16_t *)data;
    size_t nsamp = bytes / 2, written = 0;
    int room = g_i2s.availableForWrite() / 4;
    int queued = RING_SAMPLES - room;
    if (queued < g_min_queued) g_min_queued = queued;
    uint32_t step = queued < RING_SAMPLES / 2
        ? (uint32_t)(RING_SAMPLES / 2 - (queued < 0 ? 0 : queued)) * (65536 / 2) / (RING_SAMPLES / 2)
        : 0;
    uint32_t block[64];
    int nb = 0;
#ifdef A8_HDMI_AUDIO
    /* Auto on the XL: the same samples into the HDMI ring too (g_dual) */
    const bool dual = g_dual;
    uint32_t hhead = g_hhead;
    int hroom = 0;
    /* (One sample twice only when the ring runs low - under a quarter - and
     * once per push at most, as Pico2Arcade's pico_audio_push. Was: twice
     * now and then whenever under half full, more the emptier; the list's
     * music comes in bursts from the input polling, so the ring was under
     * half most of the time and samples were doubled all along - the menu
     * music over HDMI not clean, the speaker fine, 2026-12-16.) */
    bool hdup = false;
    if (dual) {
        int hq = (int)(hhead - g_htail);
        if (hq < 0) hq = 0;
        if (hq > HDMI_RING) hq = HDMI_RING;
        hroom = HDMI_RING - hq;
        hdup = hq < HDMI_RING / 4;
    }
    const bool hmute = !g_amp_on;
#endif
    while (written < nsamp && room > 0) {
        int32_t x = samples[written];
        g_dc_y1 += ((x - g_dc_x1) << 8) - (g_dc_y1 >> 10);   /* y = x - x1 + (1 - 1/1024) y1 */
        g_dc_x1 = x;
        int32_t s = (g_dc_y1 >> 8) * g_gain / 10000;
        if (s >  32767) s =  32767;
        if (s < -32768) s = -32768;
#ifdef A8_HDMI_AUDIO
        if (dual && hroom <= 0) g_hdrop++;               /* (full: this one left out) */
        if (dual && hroom > 0) {
            const int16_t hs = hmute ? 0 : (int16_t)s;
            g_hring[hhead++ & (HDMI_RING - 1)] = hs;
            hroom--;
            if (hdup && hroom > 0) { g_hring[hhead++ & (HDMI_RING - 1)] = hs; hroom--; hdup = false; g_hdup++; }
        }
#endif
        uint32_t w = (uint16_t)s | ((uint32_t)(uint16_t)s << 16);
        block[nb++] = w;
        room--;
        written++;
        g_stretch_acc += step;
        if (g_stretch_acc >= 65536) {
            g_stretch_acc -= 65536;
            if (room > 0) { block[nb++] = w; room--; g_stretched++; }
        }
        if (nb >= 63) { g_i2s.write((const uint8_t *)block, nb * 4); nb = 0; }
    }
    if (nb) g_i2s.write((const uint8_t *)block, nb * 4);
#ifdef A8_HDMI_AUDIO
    if (dual) {
        __dmb();                         /* the samples before the index (core 1 reads) */
        g_hhead = hhead;
    }
#endif
    return written * 2;
}

extern "C" void pico_audio_amp_on(void) {
    g_amp_on = true;
    /* the health counts start here: before it (the machine starting, a
     * pause) the ring ran dry on purpose */
    g_i2s.getUnderflow();
    g_underruns = 0;
    g_stretched = 0;
    g_min_queued = 1 << 30;
    if (g_codec.ready()) g_codec.setMute(!codec_on());
}
extern "C" void pico_audio_amp_off(void) {
    g_amp_on = false;
    if (g_codec.ready()) g_codec.setMute(true);
}

/* Main loop: follow the headphone jack (I2C, so not more than 4 times a
 * second; about 0.1 ms each). */
extern "C" void pico_audio_poll(void) {
    static uint32_t last = 0;
    uint32_t now = millis();
    if (!g_codec.ready() || g_output_mode || now - last < 250) return;
#ifdef A8_HDMI_AUDIO
    if (g_hdmi) return;                  /* the codec is muted meanwhile */
#endif
    last = now;
    PicoTlv320::Headset h = g_codec.headset();
    if (h == PicoTlv320::HEADSET_UNKNOWN) return;
    PicoTlv320::Output o = h == PicoTlv320::HEADSET_NONE ? PicoTlv320::OUTPUT_SPEAKER
                                                         : PicoTlv320::OUTPUT_HEADPHONE;
    if (o != g_codec.output()) {
        g_codec.setOutput(o);
        Serial.printf("[audio] output -> %s\n", output_name(o));
#ifdef A8_HDMI_AUDIO
        codec_mute_apply();              /* (headphones out with a TV on HDMI: the speaker stays off) */
#endif
    }
}

extern "C" void pico_audio_set_output(int mode) {
    g_output_mode = mode & 3;
    if (!g_codec.ready()) return;
    PicoTlv320::Output o = wanted_output();
    g_codec.setOutput(o);
    Serial.printf("[audio] output: %s (%s)\n", output_name(o), g_output_mode ? "fixed" : "auto");
    DUAL_UPDATE();
}

/* Settings > Sound output (a8_settings.cpp): 0 - 3 the codec's outputs as
 * pico_audio_set_output, 4 HDMI. Before pico_audio_init (the menu, no
 * sound yet) it is kept for it. */
extern "C" void pico_audio_set_sound_output(int o) {
#ifdef A8_HDMI_AUDIO
    if (o < 0 || o > 4) o = 0;
#else
    if (o < 0 || o > 3) o = 0;
#endif
    if (o < 4 && o != g_output_mode) pico_audio_set_output(o);
#ifdef A8_HDMI_AUDIO
    if (g_started) pico_audio_set_hdmi(o == 4);
    else if (o != 4 || a8_display_hdmi_audio()) g_hdmi_wanted = o == 4;   /* (no room: stays) */
#endif
}
extern "C" int pico_audio_get_sound_output(void) {
#ifdef A8_HDMI_AUDIO
    if (g_started ? g_hdmi : g_hdmi_wanted) return 4;
#endif
    return g_output_mode;
}


/* The serial monitor's sound keys (a8_input.cpp passes on the keys it
 * doesn't use): + / - volume, A H S B output (auto, headphones, speaker,
 * both), I the report now. */
extern "C" void pico_audio_key(int c) {
    switch (c) {
    case '+': case '=': pico_audio_set_volume_pct(g_volume_pct + 10); break;
    case '-': case '_': pico_audio_set_volume_pct(g_volume_pct - 10); break;
    case 'A': pico_audio_set_output(0); return;
    case 'H': pico_audio_set_output(1); return;
    case 'S': pico_audio_set_output(2); return;
    case 'B': pico_audio_set_output(3); return;
    case 'I': pico_audio_report(); return;
    default: return;
    }
    Serial.printf("[audio] volume %d %%%c", g_volume_pct, 10);
}

/* Every 5 s from main.cpp: what the ring went through since the last one. */
extern "C" void pico_audio_report(void) {
    int minq = g_min_queued;
    uint32_t under = g_underruns, str = g_stretched;
    g_min_queued = 1 << 30;
    g_underruns = 0;
    g_stretched = 0;
#ifdef A8_HDMI_AUDIO
    if (g_hdmi) {
        static uint32_t last_gaps = 0;
        uint32_t gaps = a8_display_hdmi_audio_gaps();
        Serial.printf("[audio] HDMI 44100 Hz, ring low %d of %d samples, %lu stretched, "
                      "%lu gaps (silence packets), volume %d %%%s%c",
                      minq > HDMI_RING ? -1 : minq, HDMI_RING, (unsigned long)str,
                      (unsigned long)(gaps - last_gaps), g_volume_pct, g_amp_on ? "" : " (muted)", 10);
        last_gaps = gaps;
        return;
    }
    char both[144] = "";
    if (g_dual) {                        /* Auto on the XL: the HDMI copy too */
        static uint32_t last_gaps2 = 0;
        const uint32_t gaps = a8_display_hdmi_audio_gaps();
        uint32_t fmax = 0, fdry = 0;
        a8_display_hdmi_audio_stats(&fmax, &fdry);
        snprintf(both, sizeof(both), " + HDMI (ring %d, %lu doubled, %lu dropped, %lu gaps; feed max %lu us, %lu dry)",
                 (int)(g_hhead - g_htail), (unsigned long)g_hdup, (unsigned long)g_hdrop,
                 (unsigned long)(gaps - last_gaps2), (unsigned long)fmax, (unsigned long)fdry);
        last_gaps2 = gaps;
        g_hdup = 0;
        g_hdrop = 0;
    }
#else
    const char *both = "";
#endif
    char line[320];
    snprintf(line, sizeof(line), "[audio] %d Hz, ring low %d of %d samples, %lu stretched, %lu under-runs, "
             "volume %d %%, %s%s%s\n",
             g_sample_rate, minq > RING_SAMPLES ? -1 : minq, RING_SAMPLES,
             (unsigned long)str, (unsigned long)under, g_volume_pct,
             output_name(g_codec.output()), both, codec_on() ? "" : g_amp_on ? " (muted: a TV on HDMI)" : " (muted)");
    Serial.write(line, strlen(line));
#ifdef PICO_XL
    xl_dbg("%s\r", line);          /* (the debug UART too: an HDMI drop-out read beside the HDMI lines) */
#endif
}

#else   /* PWM */

#ifdef PICO_BOARD_TABLE
/* Pins from the runtime table (pico_board.h) — the PWMAudio object is created
 * on first init, once the table is loaded. amp = -1: no enable pin. */
#define AUDIO_PIN  g_pins.audio
#define AMP_EN_PIN g_pins.amp
static PWMAudio *g_audio_p = nullptr;
#define g_audio (*g_audio_p)
#else
/* Wiring — same pads as the PicoCartReader VCS emulator so we can share
 * hardware. GP22 = PWM audio out, GP4 = PAM8302 amp enable (active HIGH). */
static const int AUDIO_PIN = 22;
static const int AMP_EN_PIN = 4;

/* PWMAudio wants pin at construction. Create in mono mode. */
static PWMAudio g_audio(AUDIO_PIN, /*stereo=*/false);
#endif

static bool     g_started    = false;
static int      g_sample_rate = 0;
// Volume 0..100 %, applied as gain = pct² / 10000 — the same perceptual
// curve PicoCartReader uses, so a given % sounds the same in both.
static volatile int g_volume_pct = 50;    /* default 50 %: full is too loud */
static volatile int g_gain       = 10000;   // pct², 0..10000

extern "C" void pico_audio_init(int sample_rate) {
    if (g_started && sample_rate == g_sample_rate) return;

    if (!g_started) {
#ifdef PICO_BOARD_TABLE
        if (AUDIO_PIN < 0) return;                 /* no audio wired */
        Serial.printf("[audio] PWMAudio on GPIO %d\n", AUDIO_PIN);
        g_audio_p = new PWMAudio(AUDIO_PIN, /*stereo=*/false);
#endif
        // 8 buffers × 128 words = 1024 samples. ~46ms of latency at 22kHz;
        // small enough that game→audio lag stays imperceptible, large enough
        // that we survive a few missed refills. Small buffers: the two the
        // DMA holds are only 256 samples, so the ring's level (the stretch,
        // pico_audio_push_s16) is known finely.
        g_audio.setBuffers(8, 128);
        Serial.printf("[audio] begin %d Hz\n", sample_rate);
        bool ok = g_audio.begin(sample_rate);
        Serial.printf("[audio] begin %s\n", ok ? "ok" : "FAILED");
        if (AMP_EN_PIN >= 0) {
            pinMode(AMP_EN_PIN, OUTPUT);
            digitalWrite(AMP_EN_PIN, LOW);    // amp OFF until game starts
        }
        g_started = true;
    } else {
        // Sample-rate switch mid-session (game change).
        g_audio.end();
        g_audio.begin(sample_rate);
    }
    g_sample_rate = sample_rate;
}

/* Flash writes turn interrupts off for tens of ms — longer than one DMA
 * buffer — and the ping-pong DMA's re-arm IRQ gets missed: the two channels
 * end up out of step for good (constant clicking, and the runaway DMA slows
 * everything down). So audio is stopped cleanly around every flash write and
 * restarted afterwards. Call with the other core idled (it pushes samples). */
extern "C" void pico_audio_suspend(void) {
    if (g_started) g_audio.end();
}
extern "C" void pico_audio_resume(void) {
    if (g_started) g_audio.begin(g_sample_rate);
}

extern "C" void pico_audio_set_sample_rate(int sample_rate) {
    pico_audio_init(sample_rate);
}

extern "C" size_t pico_audio_push(const void *data, size_t bytes) {
    if (!g_started || bytes < 2) return 0;
    // Galagino writes UNSIGNED 16-bit samples centered on 0x8000
    // (see galagino.cpp: snd_buffer[i] = 0x8000 + v). We convert
    // to signed by subtracting the DC bias, then apply volume.
    const uint16_t *samples = (const uint16_t *)data;
    size_t nsamp = bytes / 2;
    size_t written = 0;

    if (g_audio.availableForWrite() < 2) return 0;

    for (size_t i = 0; i < nsamp; i++) {
        int32_t centered = (int32_t)samples[i] - 32768;    // now -32768..32767
        int32_t s        = centered * g_gain / 10000;
        if (s >  32767) s =  32767;
        if (s < -32768) s = -32768;
        if (g_audio.availableForWrite() < 2) break;
        g_audio.write((int16_t)s);
        written++;
    }
    return written * 2;   // bytes actually written
}

/* The emulator is paced by this ring (it waits for room). When it runs
 * slower than real time - a heavy stretch, like Miner 2049er's level start -
 * the ring drains and the DMA plays its silence buffer: a jump to the middle
 * level and back, a click, several a second. So while the ring is under half
 * full the sound is stretched: now and then a sample is played twice, more
 * often the emptier the ring (up to one in two), so it sounds a little
 * slower, as the machine would, instead of breaking up; it settles at about
 * the emulator's shortfall and stops once the ring fills again. And a DC
 * blocker (~3.4 Hz) keeps the output centred on that silence level, so an
 * underrun that still happens is a gap rather than a pop. */
static const int RING_SAMPLES = 8 * 128;               /* setBuffers(8, 128), mono: a word each */
static int32_t  g_dc_x1 = 0, g_dc_y1 = 0;              /* DC blocker: last in, last out (x256) */
static uint32_t g_stretch_acc = 0;                     /* 16.16: due extra samples */

/* (pico_audio_push_s16 is at the end: it mixes the beep in, then this) */
static size_t push_s16_raw(const void *data, size_t bytes) {
    if (!g_started || bytes < 2) return 0;
    const int16_t *samples = (const int16_t *)data;
    size_t nsamp = bytes / 2, written = 0;
    int queued = RING_SAMPLES - g_audio.availableForWrite() / 4;
    uint32_t step = queued < RING_SAMPLES / 2
        ? (uint32_t)(RING_SAMPLES / 2 - (queued < 0 ? 0 : queued)) * (65536 / 2) / (RING_SAMPLES / 2)
        : 0;
    while (written < nsamp && g_audio.availableForWrite() >= 4) {
        int32_t x = samples[written];
        g_dc_y1 += ((x - g_dc_x1) << 8) - (g_dc_y1 >> 10);   /* y = x - x1 + (1 - 1/1024) y1 */
        g_dc_x1 = x;
        int32_t s = (g_dc_y1 >> 8) * g_gain / 10000;
        if (s >  32767) s =  32767;
        if (s < -32768) s = -32768;
        g_audio.write((int16_t)s);
        written++;
        g_stretch_acc += step;
        if (g_stretch_acc >= 65536) {
            g_stretch_acc -= 65536;
            if (g_audio.availableForWrite() >= 4) g_audio.write((int16_t)s);
        }
    }
    return written * 2;
}

#endif  /* PWM */

extern "C" void pico_audio_set_volume_pct(int pct) {
    if (pct < 0)   pct = 0;
    if (pct > 100) pct = 100;
    g_volume_pct = pct;
    g_gain       = pct * pct;
}

extern "C" int pico_audio_get_volume_pct(void) {
    return g_volume_pct;
}

// Legacy 0..16 API, mapped onto the % scale.
extern "C" void pico_audio_set_volume(uint8_t vol) {
    if (vol > 16) vol = 16;
    pico_audio_set_volume_pct(vol * 100 / 16);
}

extern "C" uint8_t pico_audio_get_volume(void) {
    return (uint8_t)((g_volume_pct * 16 + 50) / 100);
}

#ifndef PICO_FRUITJAM
extern "C" void pico_audio_amp_on(void) {
    if (AMP_EN_PIN >= 0) digitalWrite(AMP_EN_PIN, HIGH);
}
extern "C" void pico_audio_amp_off(void) {
    if (AMP_EN_PIN >= 0) digitalWrite(AMP_EN_PIN, LOW);
}
#endif

/* ---- the beep (every board) ----------------------------------------------
 * A short tone, a triangle wave fading out, mixed into whatever is pushed:
 * a move in a menu (pico_audio_menu_beep), and a move on the on-screen
 * keyboard in a game (pico_audio_beep) - where the game's sound, or the
 * paused game's silent frames, carry it. Before the volume: it follows it.
 * The beep moves on only by the samples the ring took (the rest come again). */
static const int BEEP_HZ = 1200, BEEP_MS = 40, BEEP_LEVEL = 9000;
static volatile uint32_t g_beep_left = 0;
static uint32_t g_beep_len = 1, g_beep_phase = 0, g_beep_step = 0;

extern "C" void pico_audio_beep(void) {
    const uint32_t rate = g_sample_rate > 0 ? (uint32_t)g_sample_rate : 22050u;
    g_beep_step = (uint32_t)(((uint64_t)BEEP_HZ << 32) / rate);
    g_beep_len = rate * BEEP_MS / 1000;
    g_beep_phase = 0;
    g_beep_left = g_beep_len;
}

#ifdef PICO_FRUITJAM
#define BEEP_RAM(f) __not_in_flash_func(f)    /* (the game's sound path runs from RAM here) */
#else
#define BEEP_RAM(f) f
#endif
extern "C" size_t BEEP_RAM(pico_audio_push_s16)(const void *data, size_t bytes) {
    if (!g_beep_left || bytes < 2) return push_s16_raw(data, bytes);
    static int16_t mix[256];
    const int16_t *in = (const int16_t *)data;
    size_t n = bytes / 2;
    if (n > 256) n = 256;                /* (the caller sends the rest again) */
    uint32_t left = g_beep_left, phase = g_beep_phase;
    for (size_t i = 0; i < n; i++) {
        int32_t v = in[i];
        if (left) {
            int32_t tri = (int32_t)(phase >> 16);                       /* 0 .. 65535 */
            tri = (tri < 32768 ? tri : 65535 - tri) * 2 - 32768;        /* -32768 .. 32766 */
            v += tri * BEEP_LEVEL / 32768 * (int32_t)left / (int32_t)g_beep_len;
            phase += g_beep_step;
            left--;
        }
        mix[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
    size_t done = push_s16_raw(mix, n * 2);
    const uint32_t took = (uint32_t)(done / 2);
    const uint32_t was = g_beep_left;
    g_beep_phase += g_beep_step * (took < was ? took : was);
    g_beep_left = took < was ? was - took : 0;
    return done;
}

/* ---- the menus' sound (every board) ---------------------------------------
 * From the game list's start to a game's: the sound runs (the amp on) and
 * is fed from the menus' input polling (a8_input_menu, every 10 ms or so)
 * as far as the ring has room: a short tone on each move (every board),
 * the menu music (A8_MENU_MUSIC: the Fruit Jam), silence between - so
 * Volume and Sound output are heard as they change. Off once a game is
 * picked (muted: the game unmutes when it runs). */
#ifdef A8_MENU_MUSIC
/* The menus' music (2026-12-17: tones, not a recording). Until then the
 * Game Adapter's menu tune (GameAdapterRGBPico's include/sounds/menu16s8.h
 * - 16 kHz signed 8-bit mono, a 7.8 s loop, 122 KB of flash); now five
 * songs of 7 tone voices each, 5.9 KB (src/menu_music.h, made by
 * tools/build_menu_music.py from tools/medieval_music.bin): each voice a
 * triangle or a 25 % pulse at its volume, a list of notes (Hz, 0 a rest)
 * and their lengths in the song's ticks. Each song plays twice, then the
 * next (the first one picked at random: leaving a game restarts the
 * board). Through the game's own path, so Volume and Sound output are heard
 * as they change; fed from the menus' input polling (a8_input_menu, every
 * 10 ms or so) as far as the ring has room; at half scale (background, as
 * the recording was). */
#include "menu_music.h"

static const int MUSIC_VOICES = 8;           /* (the file's 7; more are left out) */
static const int MUSIC_PLAYS = 2;            /* each song, then the next */
static const int MUSIC_GAP_MS = 2000;        /* silence before the next song: it changed */
static const int MUSIC_SKIP_MS = 1500;       /* ... and after a skip (the click), its name shown */
/* The songs' names (the game list's top bar shows each as it starts) */
static const char *const MUSIC_NAMES[] = { "Tavern Jig", "Moonlit Keep", "Woodland Shrine",
                                           "Eve of Battle", "Halls of the Lost" };
static const int MUSIC_NAMED = (int)(sizeof(MUSIC_NAMES) / sizeof(MUSIC_NAMES[0]));
/* (10 songs, 2026-12-19: played in an order shuffled once a start - every
 * song, then the same order again; leaving a game restarts the board: a
 * new order) */
static uint8_t g_order[32];                  /* the songs in their order */
static int g_order_at = 0;                   /* the one playing, in g_order */
static int music_next_in_order(void) {
    const int n = MENU_MUSIC[5] < 32 ? MENU_MUSIC[5] : 32;
    g_order_at = (g_order_at + 1) % n;
    return g_order[g_order_at];
}
static volatile uint32_t g_song_seq = 0;     /* +1 each song announced */
static volatile int g_song_told = 0;         /* the song announced last */
static void music_announce(int song) { g_song_told = song; g_song_seq++; }

static inline uint16_t mm_u16(uint32_t at) { return (uint16_t)(MENU_MUSIC[at] | MENU_MUSIC[at + 1] << 8); }
static inline uint32_t mm_u32(uint32_t at) { return mm_u16(at) | (uint32_t)mm_u16(at + 2) << 16; }

struct MusicVoice {
    uint32_t events;                         /* its first event (an offset into MENU_MUSIC) */
    uint16_t count, at;                      /* events; the one playing */
    uint8_t wave, vol;
    uint32_t phase, step;                    /* the tone: 2^32 a cycle; 0: a rest */
    uint32_t start, end;                     /* the note: its first sample, one past its last */
    uint32_t ticks;                          /* the ticks up to the note's end */
};
#endif

/* (The tone: the beep above, mixed in by pico_audio_push_s16.) */
struct MenuSound {
#ifdef A8_MENU_MUSIC
    int song, plays, voices;
    uint32_t pos, song_end, tick_ms;         /* samples into the song; its length */
    uint32_t gap;                            /* samples of silence left before the next song */
    int next;                                /* ... that song */
    bool told;                               /* ... already announced (a skip) */
    MusicVoice v[MUSIC_VOICES];
#else
    int unused;
#endif
};
static MenuSound g_ms;
static bool     g_menu = false, g_menu_music = false;
static bool     g_music_off = false;     /* Settings > Menu music: Off (2026-12-19) */
static uint32_t g_menu_rate = 22050;

#ifdef A8_MENU_MUSIC
/* The voice's note `at` (its tone and its samples), from the tick it starts on. */
static void music_note(const MenuSound &m, MusicVoice &v) {
    const uint32_t e = v.events + 3u * v.at;
    const uint16_t hz = mm_u16(e);
    const uint32_t from = v.ticks;
    v.ticks += MENU_MUSIC[e + 2];
    v.start = (uint32_t)((uint64_t)from * m.tick_ms * g_menu_rate / 1000);
    v.end = (uint32_t)((uint64_t)v.ticks * m.tick_ms * g_menu_rate / 1000);   /* (from the ticks: no drift) */
    v.step = hz ? (uint32_t)(((uint64_t)hz << 32) / g_menu_rate) : 0;
}

/* Song `song` from its start. */
static void music_song(MenuSound &m, int song) {
    const int n = MENU_MUSIC[5];
    m.song = (song % n + n) % n;
    m.pos = 0;
    const uint32_t o = mm_u32(8 + 4u * (uint32_t)m.song);
    m.tick_ms = mm_u16(o);
    m.song_end = (uint32_t)((uint64_t)mm_u16(o + 2) * m.tick_ms * g_menu_rate / 1000);
    m.voices = MENU_MUSIC[o + 4] < MUSIC_VOICES ? MENU_MUSIC[o + 4] : MUSIC_VOICES;
    uint32_t p = o + 8;
    for (int i = 0; i < MENU_MUSIC[o + 4]; i++) {
        const uint16_t count = mm_u16(p + 2);
        if (i < MUSIC_VOICES) {
            MusicVoice &v = m.v[i];
            v.wave = MENU_MUSIC[p];
            v.vol = MENU_MUSIC[p + 1];
            v.count = count;
            v.events = p + 4;
            v.at = 0;
            v.ticks = 0;
            v.phase = 0;
            if (count) music_note(m, v);
            else { v.step = 0; v.start = 0; v.end = UINT32_MAX; }
        }
        p += 4 + 3u * count;
    }
}
#endif

/* One sample, and the state one sample on. */
static int16_t menu_sample(MenuSound &m) {
    int32_t v = 0;
#ifdef A8_MENU_MUSIC
    if (!g_menu_music || g_music_off) return 0;
    if (m.gap) {                                             /* between songs */
        if (--m.gap == 0) {
            music_song(m, m.next);
            if (!m.told) music_announce(m.song);
            m.told = false;
        }
        return 0;
    }
    const uint32_t ramp = g_menu_rate / 200;                 /* 5 ms in and out: no clicks */
    for (int i = 0; i < m.voices; i++) {
        MusicVoice &c = m.v[i];
        while (m.pos >= c.end && c.at + 1 < c.count) { c.at++; music_note(m, c); }
        if (!c.step || m.pos >= c.end) continue;
        const uint32_t ph = c.phase;
        c.phase += c.step;
        int32_t w;                                           /* -8192 .. 8191 */
        if (c.wave == 1) w = ph < 0x40000000u ? 8191 : -8192; /* 25 % pulse */
        else {                                               /* triangle */
            const int32_t t = (int32_t)(ph >> 18);           /* 0 .. 16383 */
            w = t < 8192 ? t * 2 - 8192 : (16383 - t) * 2 - 8192;
        }
        int32_t a = c.vol;                                   /* the edges: a ramp */
        const uint32_t in = m.pos - c.start, out = c.end - m.pos;
        if (in < ramp) a = a * (int32_t)in / (int32_t)ramp;
        if (out < ramp) a = a * (int32_t)out / (int32_t)ramp;
        v += w * a;
    }
    v >>= 9;                                                 /* 7 voices at most ~ +-16000: half scale */
    if (++m.pos >= m.song_end) {
        if (++m.plays >= MUSIC_PLAYS) {
            m.plays = 0;
            m.next = music_next_in_order();
            m.told = false;
            m.gap = g_menu_rate * MUSIC_GAP_MS / 1000;
        }
        else music_song(m, m.song);          /* (again at once) */
    }
#endif
    (void)m;
    return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
}

/* From setup: on (the sound's rate: starts the sound) before the game
 * list, off (0) once a game is picked. (And around a game's Game Settings,
 * without the music.) */
extern "C" void pico_audio_menu_sound(int sample_rate, int music) {
    g_menu_music = music != 0;
    if (sample_rate) {
        pico_audio_init(sample_rate);
        g_menu_rate = (uint32_t)sample_rate;
        g_ms = MenuSound();
#ifdef A8_MENU_MUSIC
        {   /* (a song picked at random once: Game Settings in a game comes back here, music off) */
            static int first = -1;
            if (first < 0) {
                const int n = MENU_MUSIC[5] < 32 ? MENU_MUSIC[5] : 32;
                for (int i = 0; i < n; i++) g_order[i] = (uint8_t)i;
                for (int i = n - 1; i > 0; i--) {    /* (Fisher-Yates) */
                    const int j = (int)(rp2040.hwrand32() % (uint32_t)(i + 1));
                    const uint8_t t = g_order[i]; g_order[i] = g_order[j]; g_order[j] = t;
                }
                g_order_at = 0;
                first = g_order[0];
            }
            music_song(g_ms, g_order[g_order_at]);
            if (music && !g_music_off) music_announce(g_ms.song);
        }
#endif
        g_menu = true;
        pico_audio_amp_on();
    } else if (g_menu) {
        g_menu = false;
        pico_audio_amp_off();            /* the game unmutes when it runs */
    }
}

/* The menus' next song, now (the game list: the Joy-Con's click). */
extern "C" void pico_audio_menu_next_song(void) {
#ifdef A8_MENU_MUSIC
    if (!g_menu || !g_menu_music || g_music_off) return;
    /* its name now, the song after a moment's silence (a click in the gap:
     * the one after that) */
    /* (the next in the order; a click in the gap: the one after) */
    g_ms.next = music_next_in_order();
    g_ms.plays = 0;
    g_ms.told = true;
    g_ms.gap = g_menu_rate * MUSIC_SKIP_MS / 1000;
    music_announce(g_ms.next);
#endif
}

/* Settings > Menu music: on / off (the song where it was, its name shown
 * again when it comes back on) */
extern "C" void pico_audio_menu_music_set(int on) {
    const bool off = !on;
    if (off == g_music_off) return;
    g_music_off = off;
#ifdef A8_MENU_MUSIC
    if (on && g_menu && g_menu_music) music_announce(g_ms.gap ? g_ms.next : g_ms.song);
#endif
}

extern "C" uint32_t pico_audio_menu_song_seq(void) {
#ifdef A8_MENU_MUSIC
    return g_song_seq;
#else
    return 0;
#endif
}

extern "C" const char *pico_audio_menu_song_name(void) {
#ifdef A8_MENU_MUSIC
    const int s = g_song_told;
    return s >= 0 && s < MUSIC_NAMED ? MUSIC_NAMES[s] : "Menu music";
#else
    return "";
#endif
}

/* A move in a menu (a8_input_menu). */
extern "C" void pico_audio_menu_beep(void) {
    if (g_menu) pico_audio_beep();       /* (a game's menus: the sound is suspended there) */
}

extern "C" void pico_audio_menu_poll(void) {
    if (!g_menu) return;
#ifdef A8_HDMI_AUDIO
    {                                    /* (the list's sound in the log too: every 5 s) */
        static uint32_t last = 0;
        const uint32_t now = millis();
        if (now - last >= 5000) { if (last) pico_audio_report(); last = now; }
    }
#endif
#ifdef PICO_FRUITJAM
    pico_audio_poll();                   /* the headphone jack, as in a game */
#endif
    int16_t buf[128];
    for (int chunk = 0; chunk < 8; chunk++) {
        MenuSound m = g_ms;
        for (int i = 0; i < 128; i++) buf[i] = menu_sample(m);
        size_t n = pico_audio_push_s16(buf, sizeof(buf)) / 2;
        if (n == 128) { g_ms = m; continue; }
        for (size_t i = 0; i < n; i++) menu_sample(g_ms);          /* past what was taken */
        break;
    }
}
