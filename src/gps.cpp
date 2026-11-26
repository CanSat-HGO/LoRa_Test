#include "gps.h"
#include "config.h"
#include <TinyGPSPlus.h>

static TinyGPSPlus gps;
// Serial1 hat nur 64 Byte Puffer; waehrend radio.transmit() (~100 ms) kommen
// bei 9600 Baud ~100 Byte an -> Puffer vergroessern, sonst gehen Saetze verloren.
static uint8_t rxBuf[1024];

void gpsBegin() {
  GPS_SERIAL.begin(GPS_BAUD);
  GPS_SERIAL.addMemoryForRead(rxBuf, sizeof(rxBuf));
}

void gpsPoll() {
  while (GPS_SERIAL.available()) gps.encode(GPS_SERIAL.read());
}

GpsData gpsGet() {
  GpsData d{};
  d.present = gps.charsProcessed() > 0;
  d.fix = gps.location.isValid() && gps.location.age() < 3000;
  d.lat = gps.location.lat();
  d.lon = gps.location.lng();
  d.altM = gps.altitude.isValid() ? gps.altitude.meters() : NAN;
  d.speedKmh = gps.speed.isValid() ? gps.speed.kmph() : NAN;
  d.sats = gps.satellites.isValid() ? gps.satellites.value() : 0;
  if (gps.date.isValid() && gps.time.isValid() && gps.date.year() > 2000) {
    snprintf(d.utc, sizeof(d.utc), "%04u-%02u-%02uT%02u:%02u:%02uZ",
             gps.date.year(), gps.date.month(), gps.date.day(),
             gps.time.hour(), gps.time.minute(), gps.time.second());
  }
  return d;
}
