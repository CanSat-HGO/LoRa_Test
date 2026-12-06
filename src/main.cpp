#include <Arduino.h>
#include <RadioLib.h>
#include "config.h"
#include "sensor.h"
#include "imu.h"
#include "gps.h"
#include "mic.h"
#include "sdlog.h"

RFM95 radio = new Module(PIN_LORA_CS, PIN_LORA_DIO0, PIN_LORA_RST, RADIOLIB_NC);

static volatile bool irqFlag = false;
static bool rxMode = START_IN_RX_MODE;
// Nur-Gyro-Modus: BNO055 gefunden, aber kein RFM95 -> alles andere
// (Funk, Barometer, GPS, Mikrofon, Buzzer) wird ignoriert.
static bool gyroOnly = false;
static const uint8_t txHeader[] = TX_HEADER_BYTES;

// Zuletzt gemessene Werte (werden in loop() aktualisiert)
static SensorData lastSensor{false, NAN, NAN, NAN, NAN};
static ImuData lastImu;
static MicResult  lastMic{NAN, NAN, NAN};

static void onDio0() { irqFlag = true; }

// CrashReport vom Start, fuer den Befehl 'c'
static char crashText[1024] = "";

// Print-Ziel, das in einen festen Puffer schreibt
class TextBuffer : public Print {
 public:
  TextBuffer(char *buf, size_t cap) : buf_(buf), cap_(cap) { buf_[0] = 0; }
  size_t write(uint8_t c) override {
    if (len_ + 1 >= cap_) return 0;
    buf_[len_++] = (char)c;
    buf_[len_] = 0;
    return 1;
  }
 private:
  char *buf_;
  size_t cap_;
  size_t len_ = 0;
};

static void printHex(const uint8_t *buf, size_t len) {
  for (size_t i = 0; i < len; i++) {
    if (buf[i] < 0x10) Serial.print('0');
    Serial.print(buf[i], HEX);
    Serial.print(' ');
  }
}

static void printAscii(const uint8_t *buf, size_t len) {
  for (size_t i = 0; i < len; i++) {
    Serial.print(isPrintable(buf[i]) ? (char)buf[i] : '.');
  }
}

static void startRx() {
  rxMode = true;
  irqFlag = false;
  int state = radio.startReceive();
  Serial.printf("[RX] Empfangsmodus %s (Code %d)\n",
                state == RADIOLIB_ERR_NONE ? "aktiv" : "FEHLER", state);
}

static void startTxMode() {
  rxMode = false;
  irqFlag = false;
  radio.startReceive();  // zwischen den Messungen auf Befehle hoeren
  Serial.println("[TX] Sendemodus aktiv (hoert zwischendurch auf Befehle)");
}

static void handleSerialCommands() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c == 'r' && !rxMode && !gyroOnly) startRx();
    else if (c == 't' && rxMode && !gyroOnly) startTxMode();
    else if (c == 'l') sdPrintTail(1500);
    else if (c == 'c') Serial.print(crashText);
    else if (c == 'x') imuClearCalibration();
  }
}

// Senden laeuft im Hintergrund: bei SF12 dauert ein volles Paket ~4 s. Mit
// radio.transmit() stuende so lange alles (Mikrofon, SD, GPS). Stattdessen
// startTransmit(); der DIO0-Interrupt meldet "fertig" -> pollTxDone().
static bool txBusy = false;
static uint32_t txStartedAt = 0;
static const uint32_t TX_TIMEOUT_MS = 8000;  // Sicherheitsnetz, falls der Interrupt fehlt

static void onTxDone();  // Ping-Pong: ab jetzt auf Pong warten

// Startet das Senden einer Textzeile (mit Waveshare-Header).
static bool sendLine(const char *text, size_t textLen) {
  if (txBusy) return false;
  uint8_t pkt[sizeof(txHeader) + 160];
  if (textLen > 160) textLen = 160;
  memcpy(pkt, txHeader, sizeof(txHeader));
  memcpy(pkt + sizeof(txHeader), text, textLen);
  size_t len = sizeof(txHeader) + textLen;

  micPause();
  irqFlag = false;
  int state = radio.startTransmit(pkt, len);
  if (state == RADIOLIB_ERR_SPI_WRITE_FAILED) {  // sporadische SPI-Stoerung: einmal wiederholen
    Serial.println("[TX] SPI-Fehler, wiederhole...");
    state = radio.startTransmit(pkt, len);
  }
  if (state == RADIOLIB_ERR_NONE) {
    txBusy = true;
    txStartedAt = millis();
    Serial.printf("[TX] %u Bytes: ", (unsigned)len);
    printAscii(pkt, len);
    Serial.println();
  } else {
    Serial.printf("[TX] Fehler %d\n", state);
    radio.startReceive();
  }
  micResume();
  return state == RADIOLIB_ERR_NONE;
}

// Senden fertig? Dann wieder auf Empfang (Befehle von der Bodenstation).
static void pollTxDone() {
  if (!txBusy) return;
  const bool timeout = millis() - txStartedAt > TX_TIMEOUT_MS;
  if (!irqFlag && !timeout) return;
  irqFlag = false;
  txBusy = false;
  micPause();
  radio.finishTransmit();
  radio.startReceive();
  micResume();
  if (timeout) Serial.println("[TX] Zeitueberschreitung beim Senden");
  else onTxDone();
}

// Bestaetigung wird verzoegert gesendet: der Waveshare-Stick braucht nach dem
// eigenen Senden etwas Zeit, bis er wieder empfangsbereit ist.
static const uint32_t ACK_DELAY_MS = 400;
static char pendingAck[40];
static int pendingAckLen = 0;
static uint32_t pendingAckAt = 0;

static void sendPendingAck() {
  if (pendingAckLen == 0 || txBusy || (int32_t)(millis() - pendingAckAt) < 0) return;
  sendLine(pendingAck, pendingAckLen);
  pendingAckLen = 0;
}

// ---------------------------------------------------------------------------
// Ping-Pong: jedes Datenpaket ist ein Ping, die Bodenstation antwortet "PONG,<n>"
// ---------------------------------------------------------------------------
static bool     awaitingPong = false;
static uint32_t pingId = 0;
static uint32_t pingSentAt = 0;
static uint32_t missedPongs = 0;
static uint32_t pongsOk = 0;

// Buzzer = Daueralarm (Pong fehlt) ODER kurzer Quittungston (Pong angekommen)
static bool     buzzerAlarm = false;
static uint32_t beepUntil = 0;

static void updateBuzzer() {
  const bool beep = (int32_t)(beepUntil - millis()) > 0;
  digitalWriteFast(PIN_BUZZER, (buzzerAlarm || beep) ? HIGH : LOW);
}

static void setBuzzer(bool on) { buzzerAlarm = on; updateBuzzer(); }

static void beepShort() {
  if (PONG_BEEP_MS == 0) return;
  beepUntil = millis() + PONG_BEEP_MS;
  updateBuzzer();
}

static void pongMissed(const char *why) {
  missedPongs++;
  Serial.printf("[PONG] fehlt fuer #%lu (%s), %lu in Folge\n",
                (unsigned long)pingId, why, (unsigned long)missedPongs);
  if (missedPongs >= PONG_MAX_MISSES) setBuzzer(true);
}

static void pingSent(uint32_t id, bool ok) {
  if (!PONG_ENABLED) return;
  if (awaitingPong) { awaitingPong = false; pongMissed("kein Pong vor dem naechsten Ping"); }
  pingId = id;
  if (!ok) { pongMissed("Senden fehlgeschlagen"); return; }
  awaitingPong = true;
  pingSentAt = millis();
}

static void onTxDone() {
  if (awaitingPong) pingSentAt = millis();  // Pong-Wartezeit erst ab Sendeende
}

static void checkPongTimeout() {
  if (!PONG_ENABLED || txBusy) return;
  if (awaitingPong && millis() - pingSentAt >= PONG_TIMEOUT_MS) {
    awaitingPong = false;
    pongMissed("Zeitueberschreitung");
  }
}

static void onPong(uint32_t id) {
  if (!awaitingPong || id != pingId) {
    Serial.printf("[PONG] #%lu ignoriert (erwartet #%lu)\n", (unsigned long)id, (unsigned long)pingId);
    return;
  }
  awaitingPong = false;
  pongsOk++;
  if (missedPongs > 0) Serial.printf("[PONG] Verbindung wieder da (#%lu)\n", (unsigned long)id);
  missedPongs = 0;
  setBuzzer(false);
  beepShort();
}

// Befehle von der Bodenstation (Nutzdaten ohne Header), z.B. "QNH=985.0"
static void handleCommand(const char *cmd) {
  if (strncmp(cmd, "PONG,", 5) == 0) {
    onPong(strtoul(cmd + 5, nullptr, 10));
  } else if (strncmp(cmd, "QNH=", 4) == 0) {
    float hpa = atof(cmd + 4);
    if (hpa >= 900.0f && hpa <= 1100.0f) {
      sensorSetSeaLevel(hpa);
      Serial.printf("[CMD] QNH gesetzt: %.2f hPa\n", hpa);
      pendingAckLen = snprintf(pendingAck, sizeof(pendingAck), "ACK,QNH,%.2f\r\n", hpa);
      pendingAckAt = millis() + ACK_DELAY_MS;
    } else {
      Serial.printf("[CMD] QNH ungueltig: %s\n", cmd + 4);
    }
  } else {
    Serial.printf("[CMD] unbekannt: %s\n", cmd);
  }
}

static void doTx() {
  static uint32_t lastTx = 0;
  static uint32_t counter = 0;
  if (txBusy || millis() - lastTx < TX_INTERVAL_MS) return;
  lastTx = millis();

  // Zaehler,ms,Temp,Druck,Feuchte,Hoehe,Lat,Lon,GPS_Hoehe,Sats,Freq,
  // Heading,Roll,Pitch,GyroX,GyroY,GyroZ (leer = kein Wert)
  const SensorData &sd = lastSensor;
  const GpsData gd = gpsGet();
  char f[6][16] = {"", "", "", "", "", ""};
  if (sd.valid) {
    snprintf(f[0], 16, "%.2f", sd.tempC);
    snprintf(f[1], 16, "%.2f", sd.pressureHpa);
    if (!isnan(sd.humidity)) snprintf(f[2], 16, "%.1f", sd.humidity);
    snprintf(f[3], 16, "%.1f", sd.altitudeM);
  }
  char lat[14] = "", lon[14] = "";
  if (gd.fix) {
    snprintf(lat, sizeof(lat), "%.6f", gd.lat);
    snprintf(lon, sizeof(lon), "%.6f", gd.lon);
    if (!isnan(gd.altM)) snprintf(f[4], 16, "%.1f", gd.altM);
  }
  if (!isnan(lastMic.freqHz)) snprintf(f[5], 16, "%.1f", lastMic.freqHz);

  const uint32_t id = counter++;
  char text[160];
  const ImuData &imu = lastImu;
  char imuFields[6][16] = {"", "", "", "", "", ""};
  if (imu.valid) {
    snprintf(imuFields[0], 16, "%.1f", imu.headingDeg);
    snprintf(imuFields[1], 16, "%.1f", imu.rollDeg);
    snprintf(imuFields[2], 16, "%.1f", imu.pitchDeg);
    snprintf(imuFields[3], 16, "%.2f", imu.gyroXDps);
    snprintf(imuFields[4], 16, "%.2f", imu.gyroYDps);
    snprintf(imuFields[5], 16, "%.2f", imu.gyroZDps);
  }
  int textLen = snprintf(text, sizeof(text), "%lu,%lu,%s,%s,%s,%s,%s,%s,%s,%u,%s,%s,%s,%s,%s,%s,%s\r\n",
                         (unsigned long)id, (unsigned long)millis(),
                         f[0], f[1], f[2], f[3], lat, lon, f[4], gd.sats, f[5],
                         imuFields[0], imuFields[1], imuFields[2],
                         imuFields[3], imuFields[4], imuFields[5]);
  pingSent(id, sendLine(text, textLen));
}

static void pollRx(bool verbose) {
  if (txBusy || !irqFlag) return;
  irqFlag = false;

  uint8_t buf[256];
  micPause();
  size_t len = radio.getPacketLength();
  if (len > sizeof(buf) - 1) len = sizeof(buf) - 1;
  int state = radio.readData(buf, len);
  micResume();

  if (state == RADIOLIB_ERR_NONE) {
    if (verbose) {
      Serial.printf("[RX] %u Bytes, RSSI %.1f dBm, SNR %.1f dB\n",
                    (unsigned)len, radio.getRSSI(), radio.getSNR());
      Serial.print("     ASCII: "); printAscii(buf, len); Serial.println();
      Serial.print("     HEX:   "); printHex(buf, len);   Serial.println();
    }
    // Waveshare-Header entfernen, Zeilenende abschneiden, Befehl auswerten
    size_t off = 0;
    if (len >= sizeof(txHeader) && memcmp(buf, txHeader, sizeof(txHeader)) == 0) off = sizeof(txHeader);
    buf[len] = 0;
    char *cmd = (char *)buf + off;
    cmd[strcspn(cmd, "\r\n")] = 0;
    if (*cmd) handleCommand(cmd);
  } else if (state == RADIOLIB_ERR_CRC_MISMATCH) {
    Serial.println("[RX] CRC-Fehler");
  } else {
    Serial.printf("[RX] Fehler %d\n", state);
  }
  micPause();
  radio.startReceive();
  micResume();
}

void setup() {
  Serial.begin(115200);
  while (!Serial && millis() < 3000) {}

  // Ursache des letzten Absturzes/Resets merken und ausgeben
  // (CrashReport ist nur einmal lesbar; mit 'c' spaeter erneut anzeigen)
  if (CrashReport) {
    TextBuffer tb(crashText, sizeof(crashText));
    tb.print(CrashReport);
  } else {
    strcpy(crashText, "Kein CrashReport vom letzten Lauf\n");
  }
  Serial.print(crashText);

  // BNO055 zuerst pruefen: davon haengt ab, ob ein fehlender RFM95 ein Fehler ist
  const bool imuOk = imuBegin();

  // Mehrere Versuche: mit eingebundener Audio-Library schlug der erste
  // radio.begin() je nach Build sporadisch mit -16 (SPI-Schreibfehler) fehl.
  int state = RADIOLIB_ERR_UNKNOWN;
  for (int attempt = 1; attempt <= 5; attempt++) {
    state = radio.begin(LORA_FREQ_MHZ, LORA_BW_KHZ, LORA_SF, LORA_CR,
                        LORA_SYNC_WORD, LORA_POWER_DBM, LORA_PREAMBLE);
    if (state == RADIOLIB_ERR_NONE) break;
    Serial.printf("RFM95 Init Versuch %d fehlgeschlagen (Code %d), neuer Versuch...\n", attempt, state);
    delay(200);
  }
  if (state != RADIOLIB_ERR_NONE && imuOk) {
    // Nur der Gyro ist angeschlossen: Rest des Programms ueberspringen
    gyroOnly = true;
    Serial.printf("INFO: kein RFM95 (Code %d), aber BNO055 gefunden -> NUR-GYRO-MODUS\n", state);
    Serial.println("      Funk, Barometer, GPS, Mikrofon und Buzzer werden ignoriert.");
    if (sdBegin()) Serial.printf("SD-Karte: schreibe nach %s\n", sdFileName());
    else Serial.println("INFO: keine SD-Karte - Werte nur im seriellen Monitor");
    Serial.println("Befehle: 'l' = Ende der SD-Datei zeigen, 'c' = CrashReport, 'x' = BNO055-Kalibrierung loeschen");
    return;
  }
  if (state != RADIOLIB_ERR_NONE) {
    // Nicht stumm haengen bleiben: Meldung wiederholen (falls der serielle
    // Monitor erst spaeter geoeffnet wird) und nach 30 s neu starten.
    for (int i = 30; i > 0; i -= 2) {
      Serial.printf("RFM95 Init fehlgeschlagen, Code %d (Verkabelung pruefen!) - Neustart in %d s\n", state, i);
      delay(2000);
    }
    Serial.flush();
    SCB_AIRCR = 0x05FA0004;  // Software-Reset
    while (true) {}
  }
  radio.setDio0Action(onDio0, RISING);

  pinMode(PIN_BUZZER, OUTPUT);
  setBuzzer(false);

  if (sensorBegin()) Serial.printf("Sensor gefunden: %s\n", sensorName());
  else Serial.println("INFO: kein BME280/BMP280 gefunden (wird uebersprungen)");
  if (imuOk) Serial.println("Sensor gefunden: BNO055 (I2C)");
  else Serial.println("INFO: kein BNO055 gefunden (wird uebersprungen)");

  gpsBegin();
  micBegin();
  if (sdBegin()) Serial.printf("SD-Karte: schreibe nach %s\n", sdFileName());
  else Serial.println("WARNUNG: SD-Karte nicht gefunden - es wird nichts gespeichert");

  Serial.printf("RFM95 bereit: %.1f MHz, BW %.0f kHz, SF%d, CR4/%d, Sync 0x%02X, %d dBm\n",
                LORA_FREQ_MHZ, LORA_BW_KHZ, LORA_SF, LORA_CR, LORA_SYNC_WORD, LORA_POWER_DBM);
  Serial.printf("QNH fuer Hoehe: %.2f hPa\n", sensorGetSeaLevel());
  Serial.println("Befehle: 't' = senden, 'r' = empfangen, 'l' = Ende der SD-Datei zeigen, 'c' = CrashReport, 'x' = BNO055-Kalibrierung loeschen");

  if (rxMode) startRx(); else startTxMode();
}

// Nur-Gyro-Modus: BNO055 lesen, seriell ausgeben, ggf. auf SD schreiben
static void loopGyroOnly() {
  static uint32_t lastRead = 0;
  static const SensorData noSensor{false, NAN, NAN, NAN, NAN};
  static const MicResult noMic{NAN, NAN, NAN};
  static const GpsData noGps{};

  static uint32_t lastPrint = 0;

  handleSerialCommands();
  if (millis() - lastRead < IMU_INTERVAL_MS) { sdFlushIfDue(); return; }
  lastRead = millis();
  lastImu = imuRead();
  sdLog(noSensor, lastImu, noGps, noMic);  // jede Messung (100/s) auf die SD-Karte

  if (millis() - lastPrint >= SENSOR_INTERVAL_MS) {  // Anzeige 10x pro Sekunde
    lastPrint = millis();
    uint8_t cs, cg, ca, cm;
    imuCalibration(cs, cg, ca, cm);
    // Acc = Beschleunigung ohne Erdanziehung (in Ruhe ~0), |a| = Gesamtbetrag mit Erdanziehung (in Ruhe ~9,81)
    Serial.printf("[GYRO] Heading %6.1f  Roll %6.1f  Pitch %6.1f | Gyro %7.2f %7.2f %7.2f dps"
                  " | Acc %6.2f %6.2f %6.2f m/s2, |a| %5.2f m/s2"
                  " | Fall %5.2f m/s (max %5.2f)%s | Kal S%u G%u A%u M%u\n",
                  lastImu.headingDeg, lastImu.rollDeg, lastImu.pitchDeg,
                  lastImu.gyroXDps, lastImu.gyroYDps, lastImu.gyroZDps,
                  lastImu.linXMs2, lastImu.linYMs2, lastImu.linZMs2, lastImu.accTotalMs2,
                  lastImu.fallVelMs, lastImu.fallVelMaxMs, lastImu.atRest ? " Ruhe" : "",
                  cs, cg, ca, cm);
  }
  sdFlushIfDue();
}

void loop() {
  static uint32_t lastSensorRead = 0;
  static uint32_t lastImuRead = 0;
  static uint32_t lastStatus = 0;

  if (gyroOnly) { loopGyroOnly(); return; }

  handleSerialCommands();
  gpsPoll();

  if (millis() - lastSensorRead >= SENSOR_INTERVAL_MS) {
    lastSensorRead = millis();
    lastSensor = sensorRead();
  }
  if (millis() - lastImuRead >= IMU_INTERVAL_MS) {  // haeufiger, damit die Fallgeschwindigkeit genau wird
    lastImuRead = millis();
    lastImu = imuRead();
  }

  // Jedes FFT-Ergebnis (~21/s) mit allen aktuellen Werten auf die SD-Karte
  MicResult m;
  if (micPoll(m)) {
    lastMic = m;
    sdLog(lastSensor, lastImu, gpsGet(), m);
  }
  sdFlushIfDue();

  if (millis() - lastStatus >= 5000) {  // kurzer Status im seriellen Monitor
    lastStatus = millis();
    GpsData g = gpsGet();
    Serial.printf("[STATUS] GPS: %s, %u Sats%s | Mic: RMS %.1f, %s | SD: %s | Pong: %lu ok, %lu fehlen%s\n",
                  !g.present ? "keine Daten (Verkabelung?)" : (g.fix ? "Fix" : "kein Fix"),
                  g.sats, g.utc[0] ? (String(", ") + g.utc).c_str() : "",
                  lastMic.rms, isnan(lastMic.freqHz) ? "still" : (String(lastMic.freqHz, 1) + " Hz").c_str(),
                  sdFileName(), (unsigned long)pongsOk, (unsigned long)missedPongs,
                  !PONG_ENABLED ? " (Ping-Pong aus)" : buzzerAlarm ? " -> BUZZER AN" : "");
  }

  pollTxDone();
  pollRx(rxMode);
  updateBuzzer();  // Quittungston nach PONG_BEEP_MS wieder aus
  sendPendingAck();
  if (!rxMode) {
    checkPongTimeout();
    doTx();
  } else {
    awaitingPong = false;  // im reinen Empfangsmodus gibt es keine Pings
    missedPongs = 0;
    setBuzzer(false);
  }
}
