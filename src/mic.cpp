// ICS-43434 I2S-Mikrofon + FFT (Teensy Audio Library)
// Verkabelung: 3V3 -> 3.3V, GND -> GND, BCLK -> 21, WS/LRCL -> 20,
//              DOUT -> 8, SEL -> GND (linker Kanal)
#include "mic.h"
#include "config.h"
#include <Audio.h>
#include <math.h>

// Erst in micBegin() anlegen: AudioInputI2S startet I2S + DMA schon im
// Konstruktor. Als globale Objekte liefe das vor radio.begin() und das
// RFM95 meldete dann beim Start einen SPI-Fehler (-16).
static AudioInputI2S    *i2s1 = nullptr;
static AudioRecordQueue *queue1 = nullptr;
static AudioConnection  *patchCord1 = nullptr;

static int32_t rawAudio[MIC_FFT_SIZE];
static float realPart[MIC_FFT_SIZE];
static float imagPart[MIC_FFT_SIZE];
static float windowValues[MIC_FFT_SIZE];
static size_t samplesCollected = 0;
static bool paused = false;
static uint32_t savedPin20, savedPin21;
static int discardBlocks = 0;

void micPause() {
  if (!queue1 || paused) return;
  paused = true;
  savedPin20 = CORE_PIN20_CONFIG;
  savedPin21 = CORE_PIN21_CONFIG;
  pinMode(20, OUTPUT); digitalWriteFast(20, LOW);
  pinMode(21, OUTPUT); digitalWriteFast(21, LOW);
}

void micResume() {
  if (!paused) return;
  CORE_PIN20_CONFIG = savedPin20;  // zurueck auf I2S-Funktion
  CORE_PIN21_CONFIG = savedPin21;
  paused = false;
  // Bloecke aus der Pause (Stille) und den Anfang danach verwerfen
  samplesCollected = 0;
  discardBlocks = queue1->available() + 6;  // ~17 ms Einschwingen des Mikrofons
}

void micBegin() {
  for (size_t i = 0; i < MIC_FFT_SIZE; ++i)
    windowValues[i] = 0.5f * (1.0f - cosf(2.0f * PI * i / (MIC_FFT_SIZE - 1)));  // Hanning
  AudioMemory(60);
  i2s1 = new AudioInputI2S();
  queue1 = new AudioRecordQueue();
  patchCord1 = new AudioConnection(*i2s1, 0, *queue1, 0);
  queue1->begin();
  // Die Audio-Library gibt auf Pin 23 einen 11,3-MHz-Master-Clock (MCLK) aus.
  // Das ICS-43434 braucht ihn nicht, er streut aber auf die SPI-Leitungen des
  // RFM95 ein (-> sporadisch Fehler -16 beim Senden). Pin wieder abschalten.
  pinMode(23, INPUT_DISABLE);
}

static float calculateRms() {
  double sum = 0.0;
  for (size_t i = 0; i < MIC_FFT_SIZE; ++i) sum += (double)rawAudio[i] * rawAudio[i];
  return sqrtf((float)(sum / MIC_FFT_SIZE));
}

static void prepareSamples() {
  double mean = 0.0;
  for (size_t i = 0; i < MIC_FFT_SIZE; ++i) mean += rawAudio[i];
  mean /= MIC_FFT_SIZE;
  for (size_t i = 0; i < MIC_FFT_SIZE; ++i) {
    realPart[i] = ((float)rawAudio[i] - (float)mean) * windowValues[i];
    imagPart[i] = 0.0f;
  }
}

static void calculateFft() {
  for (size_t i = 1, rev = 0; i < MIC_FFT_SIZE; ++i) {  // Bit-Reversal
    size_t bit = MIC_FFT_SIZE >> 1;
    for (; rev & bit; bit >>= 1) rev ^= bit;
    rev ^= bit;
    if (i < rev) {
      float t = realPart[i]; realPart[i] = realPart[rev]; realPart[rev] = t;
      t = imagPart[i]; imagPart[i] = imagPart[rev]; imagPart[rev] = t;
    }
  }
  for (size_t len = 2; len <= MIC_FFT_SIZE; len <<= 1) {
    const float angle = -2.0f * PI / (float)len;
    const float s = sinf(angle), c = cosf(angle);
    for (size_t start = 0; start < MIC_FFT_SIZE; start += len) {
      float cc = 1.0f, cs = 0.0f;
      const size_t half = len >> 1;
      for (size_t k = 0; k < half; ++k) {
        const size_t e = start + k, o = e + half;
        const float mr = cc * realPart[o] - cs * imagPart[o];
        const float mi = cc * imagPart[o] + cs * realPart[o];
        realPart[o] = realPart[e] - mr;  imagPart[o] = imagPart[e] - mi;
        realPart[e] += mr;               imagPart[e] += mi;
        const float nc = cc * c - cs * s;
        cs = cc * s + cs * c;
        cc = nc;
      }
    }
  }
}

static void dominantFrequency(float rms, MicResult &out) {
  const size_t firstBin = (size_t)ceilf(MIC_MIN_FREQ_HZ * MIC_FFT_SIZE / MIC_SAMPLE_RATE);
  const size_t lastBin  = (size_t)floorf(MIC_MAX_FREQ_HZ * MIC_FFT_SIZE / MIC_SAMPLE_RATE);
  size_t peakBin = firstBin;
  float peakMag = 0.0f;
  for (size_t b = firstBin; b <= lastBin; ++b) {
    const float m = sqrtf(realPart[b] * realPart[b] + imagPart[b] * imagPart[b]);
    if (m > peakMag) { peakMag = m; peakBin = b; }
  }
  out.rms = rms;
  out.peak = peakMag;
  out.freqHz = rms < MIC_RMS_THRESHOLD ? NAN : (float)peakBin * MIC_SAMPLE_RATE / MIC_FFT_SIZE;
}

bool micPoll(MicResult &out) {
  if (!queue1) return false;
  while (queue1->available() > 0) {
    int16_t *buf = queue1->readBuffer();
    if (discardBlocks > 0) { discardBlocks--; queue1->freeBuffer(); continue; }
    for (size_t i = 0; i < 128 && samplesCollected < MIC_FFT_SIZE; i++)
      rawAudio[samplesCollected++] = buf[i];
    queue1->freeBuffer();
    if (samplesCollected >= MIC_FFT_SIZE) {
      samplesCollected = 0;
      const float rms = calculateRms();
      prepareSamples();
      calculateFft();
      dominantFrequency(rms, out);
      return true;
    }
  }
  return false;
}
