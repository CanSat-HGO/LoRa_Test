#pragma once
#include <Arduino.h>

struct GpsData {
  bool   present;    // ueberhaupt NMEA-Daten vom Modul empfangen
  bool   fix;        // gueltige Position
  double lat, lon;   // Grad
  float  altM;       // Hoehe ueber NN laut GPS
  float  speedKmh;
  uint8_t sats;
  char   utc[32];    // "2026-11-26T14:03:05Z" oder "" ohne Zeit
};

void gpsBegin();
void gpsPoll();      // so oft wie moeglich aufrufen (liest Serial1)
GpsData gpsGet();
