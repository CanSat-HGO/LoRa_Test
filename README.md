# LoRa_Test

Teensy 4.1 misst Luftdruck/Temperatur (BMP280), GPS-Position (NEO-6M) und die dominante Tonfrequenz
(ICS-43434-Mikrofon + FFT), speichert alles auf der SD-Karte und sendet die Werte per LoRa an einen
**Waveshare USB-TO-LoRa-HF** am Rechner.

```
[BMP280]--I2C--\                                  ~~~ 868 MHz ~~~> [Waveshare USB-TO-LoRa-HF] --USB--> [Mac]
[NEO-6M]--UART--[Teensy 4.1]--SPI--[RFM95W] ~~~/
[ICS-43434]-I2S-/      \--SD-Karte (flug_NNN.csv)
```

### Pin-Übersicht

| Pins | Belegt durch |
|---|---|
| 0, 1 | GPS (Serial1) |
| 2, 9, 10, 11, 12, 13 | RFM95W |
| 8, 20, 21 (23 MCLK von der Audio-Library) | Mikrofon (I2S) |
| 18, 19 | BMP280 (I2C) |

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
ms,utc,temp_c,druck_hpa,feuchte,hoehe_m,lat,lon,gps_hoehe_m,sats,gps_kmh,freq_hz,rms,peak
24046,2026-11-26T14:03:05Z,21.53,983.84,,12.4,53.143210,8.214560,15.2,7,0.4,440.5,812.3,51230
```

Leere Felder = kein Wert (kein GPS-Fix, kein Feuchtesensor, zu leise). Es wird jede Sekunde auf die Karte
geschrieben (`SD_FLUSH_MS`), bei Stromausfall geht also höchstens ~1 s verloren.
Anzeigen: `.venv/bin/python tools/ground_station.py --replay /Volumes/<SD>/flug_000.csv`

### Funk-Datenformat

Eine CSV-Zeile pro Funkpaket (alle 2 s, leere Felder = kein Wert):

```
Zaehler,ms,Temp_C,Druck_hPa,Feuchte_%,Hoehe_m,Lat,Lon,GPS_Hoehe_m,Sats,Freq_Hz
12,24000,21.53,983.84,,12.4,53.143210,8.214560,15.2,7,440.5
```

> **Duty-Cycle:** Ein Paket (~70 Byte) braucht bei SF7 ca. 130 ms Sendezeit. Im 868,0–868,6-MHz-Band sind
> 1 % erlaubt → rechnerisch höchstens alle ~13 s ein Paket. `TX_INTERVAL_MS` = 2000 ist für Tests am Tisch
> gedacht; für den Dauerbetrieb Intervall erhöhen bzw. Wettbewerbsvorgaben beachten.

### Höhe und QNH

Höhe = `44330 · (1 − (p / QNH)^0,1903)` (barometrische Höhenformel). QNH ist der **relative Luftdruck (NHN)**
aus dem Wetterbericht – nicht der absolute. 1 hPa Fehler ≈ 8 m.

Der QNH kommt per Funk von der Bodenstation (`--qnh`), wird im EEPROM des Teensy gespeichert und
überlebt Neustarts und Neu-Flashen. Ohne gespeicherten Wert gilt `SEA_LEVEL_HPA` aus `config.h` (1013,25).

Rückkanal Bodenstation → Teensy: Der Teensy hört zwischen seinen Messungen zu.
Befehl `QNH=985.00` → Antwort `ACK,QNH,985.00` (400 ms verzögert, damit der Stick wieder empfangsbereit ist).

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
- `t` – Sendemodus: alle 2 s eine Messwert-Zeile (siehe Funk-Datenformat)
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

- Speichert jede Messung als `data/flug_<datum>_<uhrzeit>.csv` (Spalten: `empfangen,zaehler,ms,temp_c,druck_hpa,feuchte,hoehe_m,lat,lon,gps_hoehe_m,sats,freq_hz`).
- Diagramme: Temperatur, Luftdruck, Höhe (Barometer + GPS), Frequenz; Statuszeile mit Paketzahl, verlorenen Paketen, Teensy-Neustarts, GPS-Position und Luftfeuchte (falls vorhanden).
- `--replay` liest sowohl Bodenstations-Dateien als auch die SD-Karten-Dateien des Teensy.
- Beschädigte Funkzeilen werden per Plausibilitätscheck verworfen; alte, im Stick gepufferte Pakete beim Start ebenfalls.
- `--qnh` wird wiederholt (alle 2,5 s, max. 8×), bis der Teensy mit `ACK` bestätigt.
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
| Spreading Factor | 7 | `AT+SF=7` |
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
