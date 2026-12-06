# LoRa_Test

Teensy 4.1 misst Luftdruck/Temperatur (BMP280), GPS-Position (NEO-6M), die dominante Tonfrequenz
(ICS-43434-Mikrofon + FFT) und Orientierung/Drehrate (BNO055), speichert alles auf der SD-Karte und sendet die Werte per LoRa an einen
**Waveshare USB-TO-LoRa-HF** am Rechner.

```
[BMP280]--I2C--\                                  ~~~ 868 MHz ~~~> [Waveshare USB-TO-LoRa-HF] --USB--> [Mac]
[BNO055]--I2C--+--[Teensy 4.1]--SPI--[RFM95W] ~~~/
[NEO-6M]--UART--[Teensy 4.1]--SPI--[RFM95W] ~~~/
[ICS-43434]-I2S-/      \--SD-Karte (flug_NNN.csv)
```

### Pin-Übersicht

| Pins | Belegt durch |
|---|---|
| 0, 1 | GPS (Serial1) |
| 2, 9, 10, 11, 12, 13 | RFM95W |
| 8, 20, 21 (23 MCLK von der Audio-Library) | Mikrofon (I2S) |
| 18, 19 | BMP280 + BNO055 (I2C, geteilter Bus) |
| 4 | Buzzer (Ping-Pong-Alarm) |

## Verkabelung

| RFM95W | Teensy 4.1 | Hinweis |
|---|---|---|
| 3.3V | 3.3V | **nicht** an 5V/VIN |
| GND | GND | |
| SCK | 13 | |
| MISO | 12 | |
| MOSI | 11 | |
| NSS / CS | 10 | |
| RESET | 9 | |
| DIO0 / G0 | 2 | Interrupt |
| ANT | Antenne | λ/4-Draht ≈ 8,2 cm für 868 MHz – **nie ohne Antenne senden** |

### GY-BME280 / GY-BMP280 (I2C)

| Sensor | Teensy 4.1 |
|---|---|
| VCC / VIN | 3.3V |
| GND | GND |
| SCL | 19 |
| SDA | 18 |

Adresse 0x76 oder 0x77 wird automatisch erkannt, ebenso BME280 (mit Feuchte) vs. BMP280 (ohne).

### BNO055 (I2C, Orientierung und Gyroskop)

Der BNO055 wird neben dem Barometer am selben I2C-Bus betrieben. Er ist optional: Ist er nicht angeschlossen,
bleiben seine CSV-/Funkfelder leer und die Firmware laeuft weiter.

| BNO055-Modul | Teensy 4.1 | Hinweis |
|---|---|---|
| VIN / VCC | 3.3V | I2C-Pegel des Moduls muessen 3,3 V betragen |
| GND | GND | Gemeinsame Masse |
| SDA | 18 (SDA0) | Gemeinsam mit BMP/BME280 |
| SCL | 19 (SCL0) | Gemeinsam mit BMP/BME280 |
| ADR / COM3 | GND (optional) | Low: I2C-Adresse 0x28 (Standard), High: 0x29 |

Die Firmware erkennt beide Adressen. Aufgezeichnet werden Kurs, Roll/Pitch sowie Gyro X/Y/Z in Grad/s.
Die Achsen beziehen sich auf die Orientierung des BNO055-Moduls; vor dem Flug den Sensor kalibrieren.

**Nur-Gyro-Modus:** Ist nur der BNO055 angeschlossen (kein RFM95 gefunden), startet die Firmware nicht neu,
sondern ignoriert Funk, Barometer, GPS, Mikrofon und Buzzer. Sie gibt dann 10× pro Sekunde Kurs, Roll/Pitch,
Gyro X/Y/Z, die Beschleunigung ohne Erdanziehung (X/Y/Z) und deren Gesamtbetrag mit Erdanziehung in m/s² sowie den Kalibrierstatus (S/G/A/M, 0–3) im seriellen Monitor aus und schreibt die Werte auf die SD-Karte,
falls eine steckt.

**Fallgeschwindigkeit:** Die Firmware liest den BNO055 100× pro Sekunde und berechnet die Fallgeschwindigkeit
(`Fall … m/s`, positiv = nach unten, `max` = Höchstwert der letzten Bewegung), auch wenn sich der Sensor in der Luft
schnell dreht. Dafür wird die Beschleunigung ohne Erdanziehung auf die Richtung „unten“ projiziert, die die
BNO055-Sensorfusion über das Gyroskop mitführt, und über die Zeit aufaddiert. Im Test (Drehung mit 500–1000 °/s, Fall
aufs Kissen) ergab das sauber ≈ 9,8 m/s² im freien Fall. Zum Vergleich steht auf der SD-Karte `fall_v_betrag_ms`
(a_unten = g − |a|, braucht keine Lage, versagt aber bei schneller Drehung, weil der Sensor Fliehkraft mitmisst).
Auf 0 gesetzt (`Ruhe`) wird, wenn |a| 0,3 s lang bei g liegt – egal ob der Sensor liegt, gehalten wird oder sich
dreht – und die Geschwindigkeit ohnehin klein ist (< 1 m/s); nach einem harten Aufprall (> 2,5 g) oder spätestens
nach 2 s bei g immer. Integrierte Werte driften, gedacht für Fallversuche von einigen Sekunden. Im Nur-Gyro-Modus
landet jede Messung (100/s) auf der SD-Karte (`a_unten_ms2`, `fall_v_ms`, `fall_v_betrag_ms`, `ruhe`). Schwellen in
`config.h` (`FALL_…`).

### GY-GPS6MV2 (u-blox NEO-6M, UART 9600 Baud)

| GPS | Teensy 4.1 | Hinweis |
|---|---|---|
| VCC | 3.3V (oder VIN/5V) | Board hat eigenen Regler; TX-Pegel ist immer 3,3 V |
| GND | GND | |
| TX | 0 (RX1) | über Kreuz |
| RX | 1 (TX1) | |

Antenne zum Himmel, am besten draußen. Erster Fix kann einige Minuten dauern; die LED blinkt bei Fix.

### ICS-43434 I2S-Mikrofon

| Mikrofon | Teensy 4.1 |
|---|---|
| 3V3 | 3.3V (max. 3,6 V!) |
| GND | GND |
| BCLK | 21 |
| WS / LRCL | 20 |
| DOUT | 8 |
| SEL | GND (linker Kanal) |

FFT: 44,1 kHz, 2048 Punkte (Hanning-Fenster) → 21,5 Hz Auflösung, ~21 Ergebnisse/s, Bereich 20–8000 Hz.
Unter `MIC_RMS_THRESHOLD` gilt es als still → keine Frequenz.

> **Störung Mikrofon ↔ Funk (getestet):** Die I2S-Takte (BCLK 2,8 MHz auf Pin 21, MCLK 11,3 MHz auf Pin 23)
> streuen auf dem Steckbrett auf die SPI-Leitungen des RFM95 ein → sporadisch Fehler `-16`
> (SPI-Schreibfehler), etwa jedes zweite Paket. Gegenmaßnahmen in der Firmware:
> - MCLK (Pin 23) wird abgeschaltet – das ICS-43434 braucht ihn nicht.
> - Während jeder SPI-Kommunikation mit dem RFM95 werden BCLK/LRCLK kurz abgeschaltet (`micPause()`/`micResume()`);
>   die ~100 ms Audio pro Sendung werden verworfen.
> - `radio.begin()` wird bis zu 5×, ein Paket mit SPI-Fehler 1× wiederholt.
>
> Ergebnis: 0 Fehler. Für den Flugaufbau trotzdem Mikrofon-Leitungen kurz halten und nicht parallel zu SCK/MOSI/MISO führen.

### SD-Karte

Eingebauter Slot des Teensy 4.1 (FAT32). Pro Start eine neue Datei `flug_000.csv`, `flug_001.csv`, …
mit **einer Zeile pro FFT-Ergebnis (~21/s)** und allen aktuellen Werten:

```
ms,utc,temp_c,druck_hpa,feuchte,hoehe_m,lat,lon,gps_hoehe_m,sats,gps_kmh,freq_hz,rms,peak,heading_deg,roll_deg,pitch_deg,gyro_x_dps,gyro_y_dps,gyro_z_dps,qw,qx,qy,qz,lin_ax_ms2,lin_ay_ms2,lin_az_ms2,acc_ges_ms2,a_unten_ms2,fall_v_ms,fall_v_betrag_ms,ruhe
24046,2026-11-26T14:03:05Z,21.53,983.84,,12.4,53.143210,8.214560,15.2,7,0.4,440.5,812.3,51230,120.0,1.2,-2.4,0.01,-0.05,0.10
```

Leere Felder = kein Wert (Sensor nicht angeschlossen, kein GPS-Fix oder zu leise). Es wird jede Sekunde auf die Karte
geschrieben (`SD_FLUSH_MS`), bei Stromausfall geht also höchstens ~1 s verloren.
Anzeigen: `.venv/bin/python tools/ground_station.py --replay /Volumes/<SD>/flug_000.csv`

### Funk-Datenformat

Eine CSV-Zeile pro Funkpaket (alle 5 s, leere Felder = kein Wert):

```
Zaehler,ms,Temp_C,Druck_hPa,Feuchte_%,Hoehe_m,Lat,Lon,GPS_Hoehe_m,Sats,Freq_Hz,Heading_deg,Roll_deg,Pitch_deg,GyroX_dps,GyroY_dps,GyroZ_dps
12,24000,21.53,983.84,,12.4,53.143210,8.214560,15.2,7,440.5,120.0,1.2,-2.4,0.01,-0.05,0.10
```

### Reichweite: SF12

Eingestellt ist die **maximale Reichweite**: SF12, BW 125 kHz, CR 4/5, 14 dBm (auf beiden Seiten).
Gegenüber SF7 sind das +12,5 dB, also etwa 4× Reichweite. Ein volles Paket mit BNO055-Werten (rund 100 Byte)
braucht **etwa 4 s** Sendezeit.
Der Teensy sendet deshalb im Hintergrund (`startTransmit` + DIO0-Interrupt), Mikrofon, SD und GPS laufen weiter.

> **Duty-Cycle:** Im 868,0–868,6-MHz-Band sind 1 % Sendezeit und 25 mW ERP (~14 dBm) erlaubt.
> SF12 alle 5 s sind mit den BNO055-Werten **bis etwa 80 %** → nur für kurze Tests und Flüge
> (ggf. mit Genehmigung/Wettbewerbsregeln). Legal wäre bei SF12 ein Paket etwa alle 7 min
> (`LORA_SF`, `TX_INTERVAL_MS` in `config.h`).
> Mehr als 14 dBm ist hier nicht erlaubt; der 20-dBm-Modus des RFM95 ist außerdem nur für 1 % Sendezeit ausgelegt.

Stick passend einstellen (Bodenstation vorher beenden, `+++` schaltet in den AT-Modus **und wieder zurück**):
`+++` → `AT+SF=12` → `AT+PWR=14` → `AT+ALLP?` (erste Zahl = SF, vierte = Leistung) → `AT+EXIT`.

Weitere Reichweite bringen vor allem: beide Antennen **senkrecht** und möglichst **hoch** (Stick über USB-Verlängerung),
und am Teensy eine richtige 868-MHz-Antenne oder 2–4 Gegengewicht-Drähte (8,2 cm) an GND.

### Höhe und QNH

Höhe = `44330 · (1 − (p / QNH)^0,1903)` (barometrische Höhenformel). QNH ist der **relative Luftdruck (NHN)**
aus dem Wetterbericht – nicht der absolute. 1 hPa Fehler ≈ 8 m.

Der QNH kommt per Funk von der Bodenstation (`--qnh`), wird im EEPROM des Teensy gespeichert und
überlebt Neustarts und Neu-Flashen. Ohne gespeicherten Wert gilt `SEA_LEVEL_HPA` aus `config.h` (1013,25).

Rückkanal Bodenstation → Teensy: Der Teensy hört zwischen seinen Messungen zu.
Befehl `QNH=985.00` → Antwort `ACK,QNH,985.00` (400 ms verzögert, damit der Stick wieder empfangsbereit ist).
Bei SF12 dauert ein Befehl ~1,2 s; währenddessen kann der Stick ein Teensy-Paket verpassen. Daher wird nur alle 6 s
wiederholt, das ACK kommt oft erst nach 2–3 Versuchen.

### Ping-Pong und Buzzer (Test, standardmäßig aus)

Einschalten: `PONG_ENABLED 1` in `config.h` und Bodenstation mit `--pong` starten. Im Flug aus lassen: jeder Pong
belegt bei SF12 ~1,2 s den Kanal und kann ein Teensy-Paket überdecken.

Jedes Datenpaket ist ein **Ping**. Die Bodenstation (`web_station.py` und `ground_station.py`) antwortet sofort mit
`PONG,<Zähler>`. Kommt innerhalb von `PONG_TIMEOUT_MS` (2,5 s ab Sendeende) kein passender Pong, ist das ein
Fehlschlag. Bei jedem Pong piept der Buzzer kurz (`PONG_BEEP_MS`).
Nach `PONG_MAX_MISSES` Fehlschlägen in Folge (Standard 1) wird `PIN_BUZZER` (Pin 4) **HIGH** gesetzt. Er bleibt
an, bis wieder ein Pong ankommt. Ein fehlgeschlagenes Senden zählt auch als fehlender Pong.

| Buzzer (aktiv, 3,3 V) | Teensy 4.1 |
|---|---|
| + | 4 |
| − | GND |

Braucht der Buzzer mehr als ~20 mA, über einen Transistor schalten. Ein passiver Buzzer (ohne eigenen
Oszillator) piept bei Gleichspannung nicht. Im seriellen Monitor erscheint `[PONG] fehlt ...` bzw.
`[PONG] Verbindung wieder da`, die Statuszeile zeigt `Pong: … ok, … fehlen`. Im Empfangsmodus (`r`) ist die
Überwachung aus.

Der nackte RFM95W hat 2,0 mm Pad-Raster → Adapterplatine oder Drähte direkt anlöten.

## Firmware (PlatformIO)

```bash
pio run -t upload        # bauen + flashen
pio device monitor       # serieller Monitor (115200)
```

Alle Pins und Funkparameter stehen in [`include/config.h`](include/config.h).

Alle 5 s erscheint eine Statuszeile, z. B.
`[STATUS] GPS: Fix, 7 Sats, 2026-11-26T14:03:05Z | Mic: RMS 812.3, 440.5 Hz | SD: flug_003.csv`

Im seriellen Monitor umschalten:
- `t` – Sendemodus: alle 5 s eine Messwert-Zeile (siehe Funk-Datenformat)
- `r` – Empfangsmodus: zeigt empfangene Pakete als Text + Hex inkl. RSSI/SNR

## Waveshare-Stick (Mac)

Einmalig einrichten:

```bash
python3 -m venv .venv
.venv/bin/pip install -r tools/requirements.txt
```

### Web-Bodenstation (empfohlen)

```bash
.venv/bin/python tools/web_station.py            # Live mit Stick → http://localhost:8080
.venv/bin/python tools/web_station.py --lan      # zusätzlich für Handys/Tablets im selben WLAN
.venv/bin/python tools/web_station.py --demo     # simulierter Flug, ohne Hardware
.venv/bin/python tools/web_station.py --replay data/flug_….csv --speed 5   # Aufnahme oder SD-Datei abspielen
```

Multiview im Browser (alles auf einem Bildschirm, jedes Panel per ⤢ vergrößerbar, Esc schließt):

- **Karte** (OpenStreetMap/Satellit) mit Flugspur, Start- und aktueller Position, „folgen“, Link zu Google Maps.
  **📍 Mein Standort** zeigt Entfernung und Richtung vom eigenen Handy/Laptop zur CanSat – für die Bergung.
- **Diagramme:** Höhe (Barometer + GPS), Steig-/Sinkrate, Temperatur, Luftdruck, Mikrofon-Frequenz;
  Zeitfenster 1/5/15 min/alles, Mauszeiger zeigt Werte.
- **Kennzahlen:** Höhe, Steigrate + Flugphase, Max. Höhe, Temperatur, Druck, GPS-Fix/Satelliten,
  Distanz vom Start, Frequenz, Empfangsquote.
- **Verbindung:** Status (OK / verzögert / verloren), Alter des letzten Pakets, Paketabstand, verlorene Pakete,
  Pakete/min, verworfene Zeilen, Teensy-Neustarts.
- **QNH senden** direkt aus der Kopfzeile (mit Bestätigung vom Teensy). Danach bzw. per **„Start = jetzt“**
  wird der Bezugspunkt für „über Start“ und Max. Höhe neu gesetzt.
- **Funk-Log** mit allen Rohzeilen, Bestätigungen und Fehlern; **CSV-Download** der laufenden Aufnahme.
- Speichert wie `ground_station.py` nach `data/flug_<datum>_<uhrzeit>.csv`; verbindet sich nach
  Abziehen des Sticks automatisch neu.

Nur Python-Standardbibliothek + pyserial. Karte und Leaflet kommen aus dem Internet – ohne Netz zeigt
das Kartenpanel die Flugspur als einfache Skizze (Meter relativ zum Start), alle Diagramme laufen offline.

### Bodenstation (Messwerte speichern + Live-Diagramm)

```bash
.venv/bin/python tools/ground_station.py                 # Live-Diagramm, speichert nach data/
.venv/bin/python tools/ground_station.py --no-plot       # nur speichern + Terminalausgabe
.venv/bin/python tools/ground_station.py --qnh 985       # QNH (rel. Luftdruck NHN) an den Teensy schicken
.venv/bin/python tools/ground_station.py --replay data/flug_2026-11-19_16-25-08.csv
```

- Speichert jede Messung als `data/flug_<datum>_<uhrzeit>.csv` (Spalten: `empfangen,zaehler,ms,temp_c,druck_hpa,feuchte,hoehe_m,lat,lon,gps_hoehe_m,sats,freq_hz,heading_deg,roll_deg,pitch_deg,gyro_x_dps,gyro_y_dps,gyro_z_dps`).
- Diagramme: Temperatur, Luftdruck, Höhe (Barometer + GPS), Frequenz; Kennzahlen zeigen zusaetzlich BNO055-Kurs, Roll/Pitch und Gyro X/Y/Z (falls angeschlossen).
- Neue Funk-CSV-Dateien enthalten zusaetzlich `heading_deg,roll_deg,pitch_deg,gyro_x_dps,gyro_y_dps,gyro_z_dps`; aeltere Funkformate bleiben lesbar.
- `--replay` liest sowohl Bodenstations-Dateien als auch die SD-Karten-Dateien des Teensy.
- Beschädigte Funkzeilen werden per Plausibilitätscheck verworfen; alte, im Stick gepufferte Pakete beim Start ebenfalls.
- `--qnh` wird wiederholt (alle 6 s, max. 8×), bis der Teensy mit `ACK` bestätigt.
- Immer nur **ein** Programm gleichzeitig am Stick-Port (sonst teilen sich die Programme die Daten).

### Roh-Monitor / AT-Befehle

```bash
ls /dev/tty.usb*                          # Port finden (sonst Treiber laut Waveshare-Wiki installieren)
.venv/bin/python tools/lora_monitor.py    # Empfangen + AT-Befehle senden
```

Mit `AT` testen, ob der Stick antwortet. Befehlsliste: [Waveshare Wiki – USB-TO-LoRa-xF](https://www.waveshare.com/wiki/USB-TO-LoRa-xF).

## Parameter abgleichen

Beide Seiten müssen identisch sein:

| Parameter | Teensy (`config.h`) | Waveshare-Default |
|---|---|---|
| Frequenz | 868.0 MHz | Kanal 18 (`AT+TXCH`/`AT+RXCH`, Frequenz = 850 + Kanal MHz) |
| Bandbreite | 125 kHz | `AT+BW=0` (125 kHz) |
| Spreading Factor | 12 | `AT+SF=12` |
| Coding Rate | 4/5 | `AT+CR=1` (4/5) |
| Sync Word | 0x12 | funktioniert ✅ |
| Header | `00 00 00 11` | wird vom Stick hinzugefügt/entfernt |

**Getestet (FW 1.2):** Der Stick setzt im Stream-Modus (`AT+MODE=1`, NETID 0, ADDR 0) die 4 Bytes `00 00 00 11` vor die Nutzdaten und erwartet sie auch beim Empfang. Ohne diesen Header verwirft er Pakete vom Teensy. Bei anderer NETID/ADDR ändert sich der Header vermutlich → mit `r` neu mitschneiden.

**AT-Modus:** `+++` (mit CRLF) → Befehle → `AT+EXIT`. `AT+ALLP?` zeigt alle Einstellungen. Den KEY-Taster beim Einstecken nicht gedrückt halten (Firmware-Flash-Modus).

## Fehlersuche

Waveshare gibt an, dass der Stick nur mit eigenen Modulen kompatibel ist – seine Firmware hängt eigene Header-Bytes an.

1. Teensy mit `r` in den Empfangsmodus schalten.
2. Am Stick (`lora_monitor.py`) z. B. `ABC` senden.
3. Teensy-Ausgabe ansehen: erscheint `41 42 43` mit zusätzlichen Bytes davor, sind das die Header.
4. Diese Bytes in `config.h` bei `TX_HEADER_BYTES` eintragen, z. B. `{0x00, 0x01}`, dann mit `t` senden.
5. Kommt gar nichts an: Frequenz, SF, BW und Sync Word prüfen.
