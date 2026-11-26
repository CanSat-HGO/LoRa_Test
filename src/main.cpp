#include <Arduino.h>
#include <RadioLib.h>
#include "config.h"
#include "sensor.h"
#include "gps.h"
#include "mic.h"
#include "sdlog.h"

RFM95 radio = new Module(PIN_LORA_CS, PIN_LORA_DIO0, PIN_LORA_RST, RADIOLIB_NC);

static volatile bool irqFlag = false;
static bool rxMode = START_IN_RX_MODE;
static const uint8_t txHeader[] = TX_HEADER_BYTES;

// Zuletzt gemessene Werte (werden in loop() aktualisiert)
static SensorData lastSensor{false, NAN, NAN, NAN, NAN};
static MicResult  lastMic{NAN, NAN, NAN};

static void onDio0() { irqFlag = true; }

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
    if (c == 'r' && !rxMode) startRx();
    else if (c == 't' && rxMode) startTxMode();
    else if (c == 'l') sdPrintTail(1500);
  }
}

// Sendet eine Textzeile (mit Waveshare-Header) und hoert danach wieder zu.
static bool sendLine(const char *text, size_t textLen) {
  uint8_t pkt[sizeof(txHeader) + 128];
  if (textLen > 128) textLen = 128;
  memcpy(pkt, txHeader, sizeof(txHeader));
  memcpy(pkt + sizeof(txHeader), text, textLen);
  size_t len = sizeof(txHeader) + textLen;

  micPause();
  int state = radio.transmit(pkt, len);
  if (state == RADIOLIB_ERR_SPI_WRITE_FAILED) {  // sporadische SPI-Stoerung: einmal wiederholen
    Serial.println("[TX] SPI-Fehler, wiederhole...");
    state = radio.transmit(pkt, len);
  }
  if (state == RADIOLIB_ERR_NONE) {
    Serial.printf("[TX] %u Bytes: ", (unsigned)len);
    printAscii(pkt, len);
    Serial.print("  | ");
    printHex(pkt, len);
    Serial.println();
  } else {
    Serial.printf("[TX] Fehler %d\n", state);
  }
  // TX-Done-Interrupt verwerfen und zwischen den Messungen empfangsbereit sein
  irqFlag = false;
  radio.startReceive();
  micResume();
  return state == RADIOLIB_ERR_NONE;
}

// Bestaetigung wird verzoegert gesendet: der Waveshare-Stick braucht nach dem
// eigenen Senden etwas Zeit, bis er wieder empfangsbereit ist.
static const uint32_t ACK_DELAY_MS = 400;
static char pendingAck[40];
static int pendingAckLen = 0;
static uint32_t pendingAckAt = 0;

static void sendPendingAck() {
  if (pendingAckLen == 0 || (int32_t)(millis() - pendingAckAt) < 0) return;
  sendLine(pendingAck, pendingAckLen);
  pendingAckLen = 0;
}

// Befehle von der Bodenstation (Nutzdaten ohne Header), z.B. "QNH=985.0"
static void handleCommand(const char *cmd) {
  if (strncmp(cmd, "QNH=", 4) == 0) {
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
  if (millis() - lastTx < TX_INTERVAL_MS) return;
  lastTx = millis();

  // Zaehler,ms,Temp,Druck,Feuchte,Hoehe,Lat,Lon,GPS_Hoehe,Sats,Freq  (leer = kein Wert)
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

  char text[128];
  int textLen = snprintf(text, sizeof(text), "%lu,%lu,%s,%s,%s,%s,%s,%s,%s,%u,%s\r\n",
                         (unsigned long)counter++, (unsigned long)millis(),
                         f[0], f[1], f[2], f[3], lat, lon, f[4], gd.sats, f[5]);
  sendLine(text, textLen);
}

static void pollRx(bool verbose) {
  if (!irqFlag) return;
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
  if (state != RADIOLIB_ERR_NONE) {
    Serial.printf("RFM95 Init fehlgeschlagen, Code %d (Verkabelung pruefen!)\n", state);
    while (true) { delay(1000); }
  }
  radio.setDio0Action(onDio0, RISING);

  if (sensorBegin()) Serial.printf("Sensor gefunden: %s\n", sensorName());
  else Serial.println("WARNUNG: kein BME280/BMP280 gefunden (SDA 18, SCL 19, 3.3V pruefen)");

  gpsBegin();
  micBegin();
  if (sdBegin()) Serial.printf("SD-Karte: schreibe nach %s\n", sdFileName());
  else Serial.println("WARNUNG: SD-Karte nicht gefunden - es wird nichts gespeichert");

  Serial.printf("RFM95 bereit: %.1f MHz, BW %.0f kHz, SF%d, CR4/%d, Sync 0x%02X, %d dBm\n",
                LORA_FREQ_MHZ, LORA_BW_KHZ, LORA_SF, LORA_CR, LORA_SYNC_WORD, LORA_POWER_DBM);
  Serial.printf("QNH fuer Hoehe: %.2f hPa\n", sensorGetSeaLevel());
  Serial.println("Befehle: 't' = senden, 'r' = empfangen, 'l' = Ende der SD-Datei zeigen");

  if (rxMode) startRx(); else startTxMode();
}

void loop() {
  static uint32_t lastSensorRead = 0;
  static uint32_t lastStatus = 0;

  handleSerialCommands();
  gpsPoll();

  if (millis() - lastSensorRead >= SENSOR_INTERVAL_MS) {
    lastSensorRead = millis();
    lastSensor = sensorRead();
  }

  // Jedes FFT-Ergebnis (~21/s) mit allen aktuellen Werten auf die SD-Karte
  MicResult m;
  if (micPoll(m)) {
    lastMic = m;
    sdLog(lastSensor, gpsGet(), m);
  }
  sdFlushIfDue();

  if (millis() - lastStatus >= 5000) {  // kurzer Status im seriellen Monitor
    lastStatus = millis();
    GpsData g = gpsGet();
    Serial.printf("[STATUS] GPS: %s, %u Sats%s | Mic: RMS %.1f, %s | SD: %s\n",
                  !g.present ? "keine Daten (Verkabelung?)" : (g.fix ? "Fix" : "kein Fix"),
                  g.sats, g.utc[0] ? (String(", ") + g.utc).c_str() : "",
                  lastMic.rms, isnan(lastMic.freqHz) ? "still" : (String(lastMic.freqHz, 1) + " Hz").c_str(),
                  sdFileName());
  }

  pollRx(rxMode);
  sendPendingAck();
  if (!rxMode) doTx();
}
