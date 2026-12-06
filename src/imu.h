#pragma once
#include <Arduino.h>

struct ImuData {
  bool valid = false;
  float headingDeg = NAN;   // 0..360, im Uhrzeigersinn (Kompass)
  float rollDeg = NAN;      // -90..90
  float pitchDeg = NAN;     // -180..180
  float gyroXDps = NAN, gyroYDps = NAN, gyroZDps = NAN;
  float qw = NAN, qx = NAN, qy = NAN, qz = NAN;  // Orientierung als Quaternion (ohne Gimbal Lock)
  float linXMs2 = NAN, linYMs2 = NAN, linZMs2 = NAN;  // Beschleunigung OHNE Erdanziehung (m/s^2)
  float accTotalMs2 = NAN;  // Betrag der Gesamtbeschleunigung MIT Erdanziehung (Ruhe ~9,81)
  // Fallmessung (unabhaengig davon, wie sich der Sensor dreht, siehe imu.cpp)
  float accDownMs2 = NAN;   // Beschleunigung nach unten (ueber die Lage, freier Fall ~9,81)
  float fallVelMs = NAN;    // Fallgeschwindigkeit, positiv = nach unten
  float fallVelMagMs = NAN; // dieselbe Groesse ueber g - |a| (Vergleich, versagt bei schneller Drehung)
  float fallVelMaxMs = NAN; // groesste Fallgeschwindigkeit seit der letzten Ruhephase
  bool  atRest = false;     // Sensor liegt still -> Geschwindigkeit wird auf 0 gesetzt
};

// Sucht den BNO055 (0x28/0x29), schaltet ggf. den externen Quarz ein und
// laedt eine im EEPROM gespeicherte Kalibrierung.
bool imuBegin();

// Liest die Werte (alle IMU_INTERVAL_MS aufrufen, die Fallgeschwindigkeit wird integriert). Speichert die Kalibrierung einmal pro Start im EEPROM,
// sobald der Sensor voll kalibriert ist (S3 G3 A3 M3).
ImuData imuRead();

// Kalibrierstatus 0 (unkalibriert) bis 3 (voll kalibriert)
void imuCalibration(uint8_t &sys, uint8_t &gyro, uint8_t &accel, uint8_t &mag);

// Gespeicherte Kalibrierung loeschen (Befehl 'x')
void imuClearCalibration();
