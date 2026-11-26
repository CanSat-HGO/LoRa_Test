#include "sdlog.h"
#include "config.h"
#include <SD.h>

static File logFile;
static char fileName[20] = "";
static bool ok = false;
static uint32_t lastFlush = 0;
static uint32_t rows = 0;

static const char *HEADER =
    "ms,utc,temp_c,druck_hpa,feuchte,hoehe_m,"
    "lat,lon,gps_hoehe_m,sats,gps_kmh,"
    "freq_hz,rms,peak";

bool sdBegin() {
  if (!SD.begin(BUILTIN_SDCARD)) return false;
  for (int i = 0; i < 1000; i++) {  // naechsten freien Dateinamen suchen
    snprintf(fileName, sizeof(fileName), "flug_%03d.csv", i);
    if (!SD.exists(fileName)) break;
  }
  logFile = SD.open(fileName, FILE_WRITE);
  if (!logFile) return false;
  logFile.println(HEADER);
  logFile.flush();
  ok = true;
  return true;
}

const char *sdFileName() { return ok ? fileName : "(keine SD)"; }

// NAN -> leeres Feld
static void putF(float v, int decimals) {
  logFile.print(',');
  if (!isnan(v)) logFile.print(v, decimals);
}

void sdLog(const SensorData &s, const GpsData &g, const MicResult &m) {
  if (!ok) return;
  logFile.print(millis());
  logFile.print(',');
  logFile.print(g.utc);
  putF(s.valid ? s.tempC : NAN, 2);
  putF(s.valid ? s.pressureHpa : NAN, 2);
  putF(s.valid ? s.humidity : NAN, 1);
  putF(s.valid ? s.altitudeM : NAN, 1);
  logFile.print(',');
  if (g.fix) logFile.print(g.lat, 6);
  logFile.print(',');
  if (g.fix) logFile.print(g.lon, 6);
  putF(g.fix ? g.altM : NAN, 1);
  logFile.print(',');
  logFile.print(g.sats);
  putF(g.fix ? g.speedKmh : NAN, 1);
  putF(m.freqHz, 1);
  putF(m.rms, 1);
  putF(m.peak, 0);
  logFile.println();
  rows++;
}

void sdFlushIfDue() {
  // Flush schreibt auf die Karte; bei Stromausfall gehen max. SD_FLUSH_MS verloren
  if (!ok || millis() - lastFlush < SD_FLUSH_MS) return;
  lastFlush = millis();
  logFile.flush();
}

void sdPrintTail(size_t bytes) {
  if (!ok) { Serial.println("[SD] keine Karte"); return; }
  logFile.flush();
  File f = SD.open(fileName, FILE_READ);
  if (!f) { Serial.println("[SD] Datei nicht lesbar"); return; }
  const size_t size = f.size();
  Serial.printf("\n--- %s: %u Bytes, %lu Zeilen, letzte %u Bytes ---\n",
                fileName, (unsigned)size, (unsigned long)rows, (unsigned)min(bytes, size));
  if (size > bytes) {
    f.seek(size - bytes);
    while (f.available() && f.read() != '\n') {}  // bis zum naechsten Zeilenanfang
  }
  while (f.available()) Serial.write(f.read());
  f.close();
  Serial.println("------------------------------");
}
