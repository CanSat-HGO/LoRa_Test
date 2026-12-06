#pragma once

// ---------------------------------------------------------------------------
// Pins: Teensy 4.1 <-> RFM95W (Hardware-SPI)
//   RFM95W  -> Teensy
//   3.3V    -> 3.3V   (NICHT 5V/VIN)
//   GND     -> GND
//   SCK     -> 13
//   MISO    -> 12
//   MOSI    -> 11
//   NSS/CS  -> 10
//   RESET   -> 9
//   DIO0/G0 -> 2
// ---------------------------------------------------------------------------
#define PIN_LORA_CS    10
#define PIN_LORA_DIO0  2
#define PIN_LORA_RST   9

// ---------------------------------------------------------------------------
// Funkparameter: muessen EXAKT zum Waveshare USB-TO-LoRa-HF passen
// (Waveshare-Defaults: SF7, BW125, CR4/5)
// ---------------------------------------------------------------------------
// Waveshare: Frequenz = 850 + Kanal (MHz), Kanal 0-80 (AT+TXCH / AT+RXCH).
// Default-Kanal 18 -> 868.0 MHz
#define LORA_FREQ_MHZ   868.0f
#define LORA_BW_KHZ     125.0f
#define LORA_SF         12       // max. Reichweite (SF7 -> SF12: +12,5 dB, ~4x); Stick: AT+SF=12
#define LORA_CR         5        // 5 = 4/5
#define LORA_SYNC_WORD  0x12     // private LoRa (SX1262: 0x1424)
#define LORA_POWER_DBM  14       // DE 868,0-868,6 MHz: max. 25 mW ERP (~14 dBm); RFM95 kann 20 dBm, das ist hier nicht erlaubt
#define LORA_PREAMBLE   8

// ---------------------------------------------------------------------------
// Betriebsart
//   MODE_TX : sendet alle TX_INTERVAL_MS eine Testnachricht
//   MODE_RX : empfaengt und gibt Bytes als Text + Hex aus
//             (zum "Abhoeren" des Waveshare-Sticks, um dessen Paketformat
//              bzw. zusaetzliche Header-Bytes zu sehen)
// Ueber den seriellen Monitor umschaltbar: 't' = TX, 'r' = RX
// ---------------------------------------------------------------------------
#define START_IN_RX_MODE  0
#define TX_INTERVAL_MS    5000   // Volles Paket mit BNO055 bei SF12 dauert etwa 4 s
// ACHTUNG Duty-Cycle: 868,0-868,6 MHz erlaubt 1 % Sendezeit. SF12 alle 5 s sind ~80 %
// -> nur fuer kurze Tests/Fluege. Legal waere bei SF12 ein Paket etwa alle 7 min.

// Funk-Nachricht (CSV, eine Zeile pro Paket, leere Felder = kein Wert):
//   Zaehler,ms,Temp_C,Druck_hPa,Feuchte_%,Hoehe_m,Lat,Lon,GPS_Hoehe_m,Sats,Freq_Hz,
//   Heading_deg,Roll_deg,Pitch_deg,GyroX_dps,GyroY_dps,GyroZ_dps
// Die SD-Karte bekommt mehr Spalten und ~21 Zeilen/s (siehe sdlog.cpp).

// ---------------------------------------------------------------------------
// GY-BME280 / GY-BMP280 (I2C)
//   VCC -> 3.3V, GND -> GND, SCL -> 19, SDA -> 18
// ---------------------------------------------------------------------------
// BNO055 (I2C, gemeinsam mit dem Barometer): ADR low = 0x28, high = 0x29
// Externer 32-kHz-Quarz auf der Platine (Adafruit/GY-BNO055 haben einen) -> genauere Fusion.
// Auf 0 setzen, falls das Modul keinen Quarz hat.
#define BNO055_EXT_CRYSTAL  1
// Vorzeichen fuer Roll/Pitch aus dem Quaternion (an die BNO055-Euler-Ausgabe angeglichen)
#define IMU_ROLL_SIGN   (-1)
#define IMU_PITCH_SIGN  (-1)
// BNO055 wird alle IMU_INTERVAL_MS gelesen (100/s, so schnell rechnet die Sensorfusion)
#define IMU_INTERVAL_MS  10
// Liefert der BNO055 so lange keine gueltigen Daten, wird er neu gestartet (dauert ~1 s)
#define IMU_RECOVER_MS   2000
// Fallgeschwindigkeit wird auf 0 gesetzt, wenn |a| FALL_REST_MS lang hoechstens FALL_REST_ACC_TOL
// von g abweicht (Drehung ist egal) UND die Geschwindigkeit kleiner als FALL_RESET_MAX_V ist
// (gleichmaessiges Sinken am Fallschirm wird so nicht genullt). Nach einem Aufprall ueber
// FALL_IMPACT_MS2 wird beim naechsten ruhigen Moment immer genullt, sonst spaetestens nach FALL_RESET_FORCE_MS.
#define FALL_REST_ACC_TOL   0.8f    // m/s^2 (im freien Fall waeren es ~9,8)
#define FALL_REST_MS        300
#define FALL_RESET_MAX_V    1.0f    // m/s
#define FALL_IMPACT_MS2     25.0f   // m/s^2 (~2,5 g; der Sensor misst bis 4 g)
#define FALL_RESET_FORCE_MS 2000    // spaetestens dann wird genullt (Rest-Drift)
#define SENSOR_INTERVAL_MS 100   // Luftdruck/Temperatur 10x pro Sekunde lesen
// Standardwert fuer den Luftdruck auf Meereshoehe (QNH / "relativer Luftdruck NHN").
// Wird ueberschrieben, sobald die Bodenstation per Funk "QNH=<hPa>" schickt;
// der empfangene Wert bleibt im EEPROM gespeichert.
#define SEA_LEVEL_HPA     1013.25f

// Optionale Bytes, die vor jede Nachricht gesetzt werden (z.B. Adress-Header,
// falls der Waveshare-Stick so etwas erwartet). Leer lassen = rohes LoRa.
// Waveshare USB-TO-LoRa-HF (FW 1.2, NETID 0, ADDR 0, Stream-Modus) sendet
// selbst 00 00 00 11 vor die Nutzdaten (per RX-Mitschnitt ermittelt).
#define TX_HEADER_BYTES   {0x00, 0x00, 0x00, 0x11}

// ---------------------------------------------------------------------------
// GY-GPS6MV2 (u-blox NEO-6M, UART)
//   VCC -> 3.3V (oder VIN/5V), GND -> GND
//   GPS TX -> Pin 0 (RX1), GPS RX -> Pin 1 (TX1)
// ---------------------------------------------------------------------------
#define GPS_SERIAL  Serial1
#define GPS_BAUD    9600

// ---------------------------------------------------------------------------
// ICS-43434 I2S-Mikrofon
//   3V3 -> 3.3V, GND -> GND, BCLK -> 21, WS -> 20, DOUT -> 8, SEL -> GND
// FFT: 44100 Hz / 2048 Punkte -> 21,5 Hz Aufloesung, ~21 Ergebnisse pro Sekunde
// ---------------------------------------------------------------------------
#define MIC_SAMPLE_RATE    44100
#define MIC_FFT_SIZE       2048     // Vielfaches von 128
#define MIC_MIN_FREQ_HZ    20.0f
#define MIC_MAX_FREQ_HZ    8000.0f
#define MIC_RMS_THRESHOLD  10.0f    // darunter gilt es als "still" -> keine Frequenz

// ---------------------------------------------------------------------------
// SD-Karte (eingebauter Slot des Teensy 4.1)
// Neue Datei flug_NNN.csv pro Start, eine Zeile pro FFT-Ergebnis (~21/s)
// ---------------------------------------------------------------------------
#define SD_FLUSH_MS  1000   // so oft wird wirklich auf die Karte geschrieben

// ---------------------------------------------------------------------------
// Ping-Pong-Verbindungsueberwachung
// Jedes Datenpaket ist ein "Ping"; die Bodenstation antwortet mit "PONG,<Zaehler>".
// Fehlt der Pong, wird der Buzzer eingeschaltet (bis wieder ein Pong ankommt).
//   Aktiver Buzzer: + -> PIN_BUZZER, - -> GND
//   (bei mehr als ~20 mA ueber einen Transistor schalten)
// ---------------------------------------------------------------------------
#define PONG_ENABLED     0      // 1 = Ping-Pong-Test an (Bodenstation mit --pong starten)
#define PIN_BUZZER       4      // freier Pin; HIGH = Buzzer an
#define PONG_TIMEOUT_MS  2500   // ab Sendeende auf den Pong warten (Pong selbst braucht bei SF12 ~1,2 s Sendezeit)
#define PONG_MAX_MISSES  1      // nach so vielen fehlenden Pongs in Folge: Buzzer an
#define PONG_BEEP_MS     40     // kurzer Quittungston bei jedem Pong (0 = aus)
