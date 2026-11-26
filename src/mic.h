#pragma once
#include <Arduino.h>

struct MicResult {
  float freqHz;   // dominante Frequenz (NAN, wenn zu leise)
  float rms;
  float peak;     // Betrag des staerksten FFT-Bins
};

void micBegin();
// Sammelt Audioblöcke ohne zu blockieren. Gibt true zurueck, sobald genug
// Samples fuer eine FFT da waren und 'out' ein neues Ergebnis enthaelt.
bool micPoll(MicResult &out);

// Schaltet die I2S-Takt-Pins (BCLK 21, LRCLK 20) kurz ab, waehrend mit dem
// RFM95 per SPI kommuniziert wird, damit die Takte nicht auf die SPI-Leitungen
// einstreuen. Audio aus der Pause wird verworfen.
void micPause();
void micResume();
