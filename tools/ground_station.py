#!/usr/bin/env python3
"""Bodenstation: empfaengt die Sensorwerte vom Waveshare USB-TO-LoRa-HF,
speichert sie als CSV und zeigt sie live in Diagrammen an.

Erwartetes Format pro Zeile (vom Teensy, leere Felder = kein Wert):
    Zaehler,ms,Temp_C,Druck_hPa,Feuchte_%,Hoehe_m,Lat,Lon,GPS_Hoehe_m,Sats,Freq_Hz,
    Heading_deg,Roll_deg,Pitch_deg,GyroX_dps,GyroY_dps,GyroZ_dps

Benutzung:
    python3 tools/ground_station.py                      # Port automatisch, Live-Plot
    python3 tools/ground_station.py -p /dev/cu.usbmodemXXXX
    python3 tools/ground_station.py --replay data/flug_2026-11-19_16-30-00.csv
    python3 tools/ground_station.py --replay /Volumes/SD/flug_000.csv   # SD-Karte vom Teensy
    python3 tools/ground_station.py --no-plot            # nur speichern (Terminal)
    python3 tools/ground_station.py --qnh 985            # QNH an den Teensy schicken

--qnh: "relativer Luftdruck (NHN)" vom Wetterbericht in hPa. Wird beim Start per
Funk an den Teensy geschickt (wiederholt, bis er mit ACK bestaetigt) und dort
fuer die Hoehenberechnung verwendet und im EEPROM gespeichert.

Daten landen in data/flug_<datum>_<uhrzeit>.csv. Fenster schliessen oder Ctrl+C beendet.
"""
import argparse
import csv
import datetime
import math
import os
import queue
import sys
import threading
import time

import serial
from serial.tools import list_ports

VALUE_KEYS = ["temp_c", "druck_hpa", "feuchte", "hoehe_m", "lat", "lon", "gps_hoehe_m", "sats", "freq_hz",
              "heading_deg", "roll_deg", "pitch_deg", "gyro_x_dps", "gyro_y_dps", "gyro_z_dps"]
FIELDS = ["empfangen", "zaehler", "ms"] + VALUE_KEYS
WAVESHARE_VID = 0x1A86  # WCH CH343 auf dem Waveshare-Stick
DATA_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "data")


def find_port():
    ports = list(list_ports.comports())
    for p in ports:
        if p.vid == WAVESHARE_VID:
            return p.device
    usb = [p.device for p in ports if "usb" in p.device.lower()]
    return usb[0] if usb else None


def to_float(s):
    try:
        return float(s) if s.strip() else math.nan
    except ValueError:
        return math.nan


def in_range(v, lo, hi):
    return math.isnan(v) or lo <= v <= hi


def parse_line(line):
    """'12,24000,21.53,983.84,,12.4,53.143210,8.214560,15.2,7,440.5' -> dict,
    oder None bei ungueltiger Zeile. Aeltere 6- und 11-Felder-Formate werden akzeptiert."""
    parts = line.strip().split(",")
    if len(parts) not in (6, 11, 17) or not parts[0].isdigit() or not parts[1].isdigit():
        return None
    parts += [""] * (17 - len(parts))
    rec = {"zaehler": int(parts[0]), "ms": int(parts[1])}
    rec.update({k: to_float(v) for k, v in zip(VALUE_KEYS, parts[2:])})
    # Plausibilitaetscheck gegen beschaedigte/zusammengeklebte Zeilen
    checks = [("temp_c", -40, 85), ("druck_hpa", 300, 1100), ("feuchte", 0, 100),
              ("hoehe_m", -1000, 40000), ("lat", -90, 90), ("lon", -180, 180),
              ("gps_hoehe_m", -1000, 50000), ("sats", 0, 60), ("freq_hz", 0, 30000),
              ("heading_deg", 0, 360), ("roll_deg", -180, 180), ("pitch_deg", -180, 180),
              ("gyro_x_dps", -2000, 2000), ("gyro_y_dps", -2000, 2000), ("gyro_z_dps", -2000, 2000)]
    if not all(in_range(rec[k], lo, hi) for k, lo, hi in checks):
        return None
    return rec


def serial_reader(ser, out_q, stop):
    # Der Stick puffert Pakete, die ankamen, als niemand den Port offen hatte.
    # Diese kommen beim Oeffnen gesammelt (und teils zerstueckelt) an -> verwerfen.
    end = time.time() + 1.0
    while time.time() < end:
        ser.read(4096)
    buf = b""
    try:
        while not stop.is_set():
            buf += ser.read(256)
            while b"\n" in buf:
                raw, buf = buf.split(b"\n", 1)
                out_q.put(raw.decode(errors="replace").strip())
    finally:
        ser.close()


class Store:
    def __init__(self):
        self.t = []
        self.v = {k: [] for k in VALUE_KEYS}
        self.received = 0
        self.lost = 0
        self.restarts = 0
        self.last_counter = None
        self.t0 = None

    def add(self, rec, ts):
        c = rec.get("zaehler")
        if c is not None:
            if self.last_counter is not None and c > self.last_counter + 1:
                self.lost += c - self.last_counter - 1
            if self.last_counter is not None and c < self.last_counter:
                self.restarts += 1  # Teensy neu gestartet (Zaehler wieder bei 0)
            self.last_counter = c
        self.received += 1
        if self.t0 is None:
            self.t0 = ts
        self.t.append(ts - self.t0)
        for k in VALUE_KEYS:
            self.v[k].append(rec.get(k, math.nan))

    def last(self, key):
        """Letzter gueltiger Wert oder NaN."""
        for x in reversed(self.v[key]):
            if not math.isnan(x):
                return x
        return math.nan


def open_csv():
    os.makedirs(DATA_DIR, exist_ok=True)
    name = datetime.datetime.now().strftime("flug_%Y-%m-%d_%H-%M-%S.csv")
    path = os.path.abspath(os.path.join(DATA_DIR, name))
    f = open(path, "w", newline="")
    w = csv.writer(f)
    w.writerow(FIELDS)
    f.flush()
    return path, f, w


def load_replay(path, store):
    """Liest eine Bodenstations-CSV (Spalte 'empfangen') oder eine SD-Karten-CSV
    vom Teensy (Zeitbasis 'ms', ~21 Zeilen/s)."""
    with open(path, newline="") as f:
        for row in csv.DictReader(f):
            rec = {k: to_float(row.get(k) or "") for k in VALUE_KEYS}
            if "empfangen" in row:
                rec["zaehler"] = int(row["zaehler"])
                ts = datetime.datetime.fromisoformat(row["empfangen"]).timestamp()
            else:
                ts = int(row["ms"]) / 1000.0
            store.add(rec, ts)


def make_plot(store, title):
    import matplotlib.pyplot as plt

    fig, axes = plt.subplots(4, 1, sharex=True, figsize=(10, 9))
    fig.canvas.manager.set_window_title(title)
    # (Achse, Beschriftung, [(Werte-Schluessel, Farbe, Legende), ...])
    specs = [("Temperatur [°C]", [("temp_c", "tab:red", None)]),
             ("Luftdruck [hPa]", [("druck_hpa", "tab:blue", None)]),
             ("Höhe [m]", [("hoehe_m", "tab:green", "Barometer"), ("gps_hoehe_m", "tab:orange", "GPS")]),
             ("Frequenz [Hz]", [("freq_hz", "tab:purple", None)])]
    lines = []
    for ax, (label, series) in zip(axes, specs):
        for key, color, legend in series:
            (ln,) = ax.plot([], [], color=color, marker=".", markersize=3, linewidth=1, label=legend)
            lines.append((ax, ln, key))
        if any(lg for _, _, lg in series):
            ax.legend(loc="upper left", fontsize=8)
        ax.set_ylabel(label)
        ax.grid(True, alpha=0.3)
        ax.ticklabel_format(axis="y", useOffset=False, style="plain")
    axes[-1].set_xlabel("Zeit seit Aufnahmestart [s]")
    status = fig.text(0.01, 0.995, "", va="top", fontsize=9, family="monospace")
    fig.tight_layout(rect=(0, 0, 1, 0.95))

    def fmt(key, spec):
        v = store.last(key)
        return "–" if math.isnan(v) else format(v, spec)

    def redraw():
        for ax, ln, key in lines:
            ln.set_data(store.t, store.v[key])
        for ax in axes:
            ax.relim()
            ax.autoscale_view()
        hum = store.last("feuchte")
        hum_txt = "" if math.isnan(hum) else f"  rF {hum:.1f} %"
        status.set_text(
            f"Pakete: {store.received}  verloren: {store.lost}  Neustarts: {store.restarts}\n"
            f"T {fmt('temp_c', '.2f')} °C  p {fmt('druck_hpa', '.2f')} hPa  "
            f"h {fmt('hoehe_m', '.1f')} m{hum_txt}  |  "
            f"GPS {fmt('lat', '.6f')}, {fmt('lon', '.6f')}  Sats {fmt('sats', '.0f')}  |  "
            f"f {fmt('freq_hz', '.1f')} Hz")
        fig.canvas.draw_idle()

    return plt, fig, redraw


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-p", "--port", help="serieller Port des Waveshare-Sticks")
    ap.add_argument("-b", "--baud", type=int, default=115200)
    ap.add_argument("--replay", help="gespeicherte CSV-Datei anzeigen statt live empfangen")
    ap.add_argument("--no-plot", action="store_true", help="nur speichern und im Terminal ausgeben")
    ap.add_argument("--pong", action="store_true", help="Ping-Pong-Test: jedes Paket mit PONG beantworten")
    ap.add_argument("--qnh", type=float, help="Luftdruck auf Meereshoehe (hPa), wird an den Teensy geschickt")
    args = ap.parse_args()

    store = Store()

    if args.replay:
        load_replay(args.replay, store)
        plt, fig, redraw = make_plot(store, os.path.basename(args.replay))
        redraw()
        plt.show()
        return

    port = args.port or find_port()
    if not port:
        sys.exit("Waveshare-Stick nicht gefunden. Eingesteckt? Mit -p den Port angeben.")

    csv_path, csv_file, writer = open_csv()
    print(f"Empfange von {port} @ {args.baud} Baud")
    print(f"Speichere nach {csv_path}")

    if args.qnh is not None and not 900 <= args.qnh <= 1100:
        sys.exit("--qnh muss zwischen 900 und 1100 hPa liegen")

    ser = serial.Serial(port, args.baud, timeout=0.2)
    ser.reset_input_buffer()  # alte, gepufferte Pakete verwerfen
    q = queue.Queue()
    stop = threading.Event()
    threading.Thread(target=serial_reader, args=(ser, q, stop), daemon=True).start()

    # QNH senden und wiederholen, bis der Teensy bestaetigt
    qnh = {"pending": args.qnh is not None, "tries": 0, "next": 0.0}
    QNH_MAX_TRIES, QNH_RETRY_S = 8, 6.0  # SF12: ~1,2 s Sendezeit je Befehl

    def send_qnh():
        if not qnh["pending"] or time.time() < qnh["next"]:
            return
        if qnh["tries"] >= QNH_MAX_TRIES:
            print(f"[QNH] keine Bestaetigung nach {QNH_MAX_TRIES} Versuchen - Teensy an?", flush=True)
            qnh["pending"] = False
            return
        qnh["tries"] += 1
        qnh["next"] = time.time() + QNH_RETRY_S
        ser.write(f"QNH={args.qnh:.2f}\r\n".encode())
        print(f"[QNH] sende {args.qnh:.2f} hPa (Versuch {qnh['tries']})", flush=True)

    def drain():
        while True:
            try:
                line = q.get_nowait()
            except queue.Empty:
                return
            if line.startswith("ACK,QNH,"):
                qnh["pending"] = False
                print(f"[QNH] Teensy bestaetigt: {line.split(',')[2]} hPa", flush=True)
                continue
            rec = parse_line(line)
            if rec is None:
                if line:
                    print(f"[verworfen] {line}", flush=True)
                continue
            if args.pong:  # Ping-Pong-Test: sofort antworten, sonst schaltet der Teensy den Buzzer ein
                ser.write(f"PONG,{rec['zaehler']}\r\n".encode())
            now = datetime.datetime.now()
            store.add(rec, now.timestamp())
            writer.writerow([now.isoformat(timespec="milliseconds"), rec["zaehler"], rec["ms"],
                             *("" if math.isnan(rec[k]) else rec[k] for k in VALUE_KEYS)])
            csv_file.flush()

            def f(key, spec, unit):
                v = rec[key]
                return "    –    " if math.isnan(v) else f"{v:{spec}}{unit}"
            gps = (f"{rec['lat']:.6f},{rec['lon']:.6f}" if not math.isnan(rec["lat"])
                   else f"kein Fix ({rec['sats']:.0f} Sats)" if not math.isnan(rec["sats"]) else "–")
            print(f"#{rec['zaehler']:>5}  {f('temp_c', '6.2f', ' °C')}  {f('druck_hpa', '8.2f', ' hPa')}"
                  f"  {f('hoehe_m', '7.1f', ' m')}  GPS {gps}  {f('freq_hz', '7.1f', ' Hz')}"
                  f"  IMU H/R/P {f('heading_deg', '6.1f', '°')}/{f('roll_deg', '6.1f', '°')}/{f('pitch_deg', '6.1f', '°')}"
                  f"  Gyro {f('gyro_x_dps', '6.1f', '')}/{f('gyro_y_dps', '6.1f', '')}/{f('gyro_z_dps', '6.1f', ' °/s')}", flush=True)

    try:
        if args.no_plot:
            while True:
                send_qnh()
                drain()
                time.sleep(0.1)
        else:
            plt, fig, redraw = make_plot(store, "LoRa Bodenstation")
            plt.ion()
            plt.show(block=False)
            while plt.fignum_exists(fig.number):
                send_qnh()
                drain()
                redraw()
                plt.pause(0.25)
    except KeyboardInterrupt:
        pass
    finally:
        stop.set()
        time.sleep(0.3)
        ser.close()
        csv_file.close()
        print(f"\n{store.received} Pakete gespeichert in {csv_path}")


if __name__ == "__main__":
    main()
