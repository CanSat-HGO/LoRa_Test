#include "imu.h"
#include "config.h"
#include <Wire.h>
#include <EEPROM.h>
#include <Adafruit_BNO055.h>

static Adafruit_BNO055 bno28(55, 0x28, &Wire);
static Adafruit_BNO055 bno29(55, 0x29, &Wire);
static Adafruit_BNO055 *bno = nullptr;

// ---------------------------------------------------------------------------
// Kalibrierung im EEPROM (Adresse 0-7 belegt der QNH-Wert aus sensor.cpp)
// ---------------------------------------------------------------------------
static const int      EE_CAL_ADDR  = 16;
static const uint32_t EE_CAL_MAGIC = 0x424E4F31;  // "BNO1"
struct EeCal { uint32_t magic; adafruit_bno055_offsets_t offsets; };

static bool calSavedThisRun = false;

static bool loadCalibration() {
  EeCal e;
  EEPROM.get(EE_CAL_ADDR, e);
  if (e.magic != EE_CAL_MAGIC) return false;
  bno->setSensorOffsets(e.offsets);  // wechselt intern kurz in den CONFIG-Modus
  return true;
}

static void saveCalibrationIfReady() {
  if (calSavedThisRun || !bno->isFullyCalibrated()) return;
  calSavedThisRun = true;  // hoechstens einmal pro Start -> EEPROM wird geschont
  EeCal e{EE_CAL_MAGIC, {}};
  if (!bno->getSensorOffsets(e.offsets)) return;
  EeCal old;
  EEPROM.get(EE_CAL_ADDR, old);
  if (memcmp(&old, &e, sizeof(e)) == 0) {
    Serial.println("[IMU] voll kalibriert (gespeicherte Kalibrierung ist aktuell)");
    return;
  }
  EEPROM.put(EE_CAL_ADDR, e);
  Serial.println("[IMU] voll kalibriert -> Kalibrierung im EEPROM gespeichert");
}

void imuClearCalibration() {
  EeCal e{};
  EEPROM.put(EE_CAL_ADDR, e);
  calSavedThisRun = false;
  Serial.println("[IMU] gespeicherte Kalibrierung geloescht (gilt ab dem naechsten Start)");
}

static void setupBno();
static uint32_t lastValidMs = 0;  // letzte gueltige Messung (fuer den automatischen Neustart)

bool imuBegin() {
  Wire.begin();  // Teensy 4.1: SDA = 18, SCL = 19 (auch ohne Barometer)
  Wire.setClock(400000);  // 100 Messungen/s brauchen schnelles I2C (BNO055 und BMx280 koennen 400 kHz)
  Wire.beginTransmission(0x28);
  if (Wire.endTransmission() == 0 && bno28.begin(OPERATION_MODE_NDOF)) {
    bno = &bno28;
  } else {
    Wire.beginTransmission(0x29);
    if (Wire.endTransmission() == 0 && bno29.begin(OPERATION_MODE_NDOF)) {
      bno = &bno29;
    }
  }
  if (!bno) return false;
  setupBno();
  lastValidMs = millis();
  return true;
}

// BNO055 nach begin() einrichten (auch nach einem Neustart durch imuRead())
static void setupBno() {
  if (loadCalibration()) Serial.println("[IMU] Kalibrierung aus EEPROM geladen (Magnetometer kurz bewegen)");
  else Serial.println("[IMU] keine gespeicherte Kalibrierung - Sensor einmal kalibrieren");
  // Externer 32-kHz-Quarz: genauere Zeitbasis fuer die Sensorfusion
  bno->setExtCrystalUse(BNO055_EXT_CRYSTAL);
}

// Haengt der BNO055 (liefert nur noch Nullen, z.B. nach hartem Stoss), wird er neu gestartet
static void recoverIfStuck(bool valid) {
  if (valid || lastValidMs == 0) { if (valid) lastValidMs = millis(); return; }
  if (millis() - lastValidMs < IMU_RECOVER_MS) return;
  Serial.println("[IMU] BNO055 liefert keine Daten mehr -> Neustart des Sensors");
  if (bno->begin(OPERATION_MODE_NDOF)) setupBno();
  lastValidMs = millis();  // naechster Versuch fruehestens nach IMU_RECOVER_MS
}

// Quaternion -> Kurs/Roll/Pitch (gleiche Definition wie die Euler-Ausgabe
// des BNO055 im Android-Format, aber ohne dessen Rechenfehler bei starker Neigung).
// Hinweis: Bei Roll = +-90 Grad sind Kurs und Pitch prinzipbedingt nicht eindeutig;
// fuer die Auswertung daher das Quaternion aus der SD-Datei verwenden.
static void quatToEuler(float w, float x, float y, float z, ImuData &d) {
  const float yaw   = atan2f(2.0f * (w * z + x * y), 1.0f - 2.0f * (y * y + z * z));
  float s = 2.0f * (w * y - z * x);
  s = constrain(s, -1.0f, 1.0f);
  const float midY  = asinf(s);
  const float lastX = atan2f(2.0f * (w * x + y * z), 1.0f - 2.0f * (x * x + y * y));

  float heading = -yaw * RAD_TO_DEG;  // Kompass: im Uhrzeigersinn
  if (heading < 0.0f) heading += 360.0f;
  d.headingDeg = heading;
  d.rollDeg    = IMU_ROLL_SIGN * midY * RAD_TO_DEG;
  d.pitchDeg   = IMU_PITCH_SIGN * lastX * RAD_TO_DEG;
}

// ---------------------------------------------------------------------------
// Fallgeschwindigkeit - unabhaengig davon, wie sich der Sensor in der Luft dreht
//
// Hauptmethode (Lage): Anteil der Beschleunigung ohne Erdanziehung entlang des
// Schwerkraftvektors der BNO055-Sensorfusion. Die Fusion fuehrt "unten" ueber das
// Gyroskop auch bei schneller Drehung mit; Fliehkraft bei Drehung um die Hochachse
// wirkt waagerecht und faellt dadurch heraus. Im Test (Drehung 500-1000 Grad/s,
// Fall aufs Kissen) ergab das sauber ~9,8 m/s^2 im freien Fall.
//
// Vergleichsmethode (Betrag): a_unten = g - |a_gemessen| (braucht keine Lage).
// Versagt bei schneller Drehung, weil der Sensor dann Fliehkraft mitmisst
// (1000 Grad/s bei 3 cm Abstand zur Achse ~9 m/s^2) - nur fuer die SD-Datei.
//
// Gegen Drift wird auf 0 gesetzt, wenn der Sensor nicht faellt - Drehung ist dabei egal:
//  - |a| liegt FALL_REST_MS lang bei g (steht, haengt, wird gehalten oder dreht sich)
//    UND die Geschwindigkeit ist ohnehin klein (< FALL_RESET_MAX_V). Bei gleichmaessigem
//    Sinken (z.B. Fallschirm) ist |a| auch ~g, dort wird so nicht sofort genullt.
//  - nach einem harten Aufprall (> FALL_IMPACT_MS2, Sensor uebersteuert ab 4 g)
//  - spaetestens wenn |a| FALL_RESET_FORCE_MS lang bei g liegt (Rest-Drift)
// ---------------------------------------------------------------------------
static const float G_STD = 9.80665f;
static float    fallVel = 0.0f, fallVelMax = 0.0f, fallVelMag = 0.0f;
static float    restAccMag = 0.0f;    // in Ruhe gemessenes |a| (Sensor-Skalenfehler, z.B. 9,45 statt 9,81)
static float    downBias = 0.0f;      // Messfehler der Lage-Methode in Ruhe
static uint32_t lastIntegrateUs = 0, restSinceMs = 0;
static bool     wasAtRest = false;
static bool     impact = false;       // harter Aufprall seit dem letzten Nullen
static bool     hadRest = false;      // erst nach der ersten Ruhephase messen (Startphase des BNO055 ignorieren)

static void updateFall(ImuData &d, const imu::Vector<3> &lin, const imu::Vector<3> &grav) {
  const float gLen = sqrtf(grav.x() * grav.x() + grav.y() * grav.y() + grav.z() * grav.z());
  if (gLen < 1.0f || d.accTotalMs2 <= 0.0f) return;  // BNO055 liefert nach dem Start kurz Nullen

  const uint32_t nowUs = micros();
  float dt = lastIntegrateUs ? (nowUs - lastIntegrateUs) * 1e-6f : 0.0f;
  lastIntegrateUs = nowUs;
  if (dt > 0.1f) dt = 0.0f;  // nach einer Pause nicht ueber die Luecke integrieren

  // Beschleunigung nach unten
  // Lage: Schwerkraftvektor zeigt (wie der Sensor ihn misst) nach oben -> Minus = nach unten
  const float accDown = -(lin.x() * grav.x() + lin.y() * grav.y() + lin.z() * grav.z()) / gLen;
  if (restAccMag <= 0.0f) restAccMag = d.accTotalMs2;
  const float accMag = d.accTotalMs2 * (G_STD / restAccMag);  // Skalenfehler herausgerechnet
  const float accDownMag = G_STD - accMag;

  // Faellt er nicht? (nur ueber |a|, Drehung ist egal)
  if (accMag > FALL_IMPACT_MS2) impact = true;
  const bool quiet = fabsf(accMag - G_STD) < FALL_REST_ACC_TOL;
  if (!quiet) restSinceMs = millis();
  const uint32_t quietMs = millis() - restSinceMs;
  const bool atRest = quietMs >= FALL_RESET_FORCE_MS ||
                      (quietMs >= FALL_REST_MS && (fabsf(fallVel) < FALL_RESET_MAX_V || impact || !hadRest));

  if (atRest) {
    hadRest = true;
    impact = false;
    restAccMag += 0.02f * (d.accTotalMs2 - restAccMag);  // langsam nachfuehren
    downBias   += 0.02f * (accDown - downBias);
  }
  if (atRest || !hadRest) {
    fallVel = fallVelMag = fallVelMax = 0.0f;
  } else {
    if (wasAtRest) fallVelMax = 0.0f;  // neue Bewegung -> neuer Hoechstwert
    fallVel    += (accDown - downBias) * dt;
    fallVelMag += accDownMag * dt;
    if (fallVel > fallVelMax) fallVelMax = fallVel;
  }
  wasAtRest = atRest;

  d.accDownMs2   = accDown - downBias;
  d.fallVelMs    = fallVel;
  d.fallVelMaxMs = fallVelMax;
  d.fallVelMagMs = fallVelMag;
  d.atRest       = atRest;
}

ImuData imuRead() {
  ImuData d;
  if (!bno) return d;

  const imu::Quaternion q = bno->getQuat();
  const imu::Vector<3> gyro = bno->getVector(Adafruit_BNO055::VECTOR_GYROSCOPE);
  d.qw = q.w(); d.qx = q.x(); d.qy = q.y(); d.qz = q.z();
  // Direkt nach dem Start liefert der BNO055 kurz ein Null-Quaternion
  if (fabsf(d.qw) + fabsf(d.qx) + fabsf(d.qy) + fabsf(d.qz) < 0.5f) { recoverIfStuck(false); return d; }
  recoverIfStuck(true);
  quatToEuler(d.qw, d.qx, d.qy, d.qz, d);
  d.gyroXDps = gyro.x();  // Lib liefert bereits Grad/s
  d.gyroYDps = gyro.y();
  d.gyroZDps = gyro.z();
  const imu::Vector<3> lin = bno->getVector(Adafruit_BNO055::VECTOR_LINEARACCEL);  // m/s^2
  const imu::Vector<3> acc = bno->getVector(Adafruit_BNO055::VECTOR_ACCELEROMETER); // m/s^2
  d.linXMs2 = lin.x();
  d.linYMs2 = lin.y();
  d.linZMs2 = lin.z();
  d.accTotalMs2 = sqrtf(acc.x() * acc.x() + acc.y() * acc.y() + acc.z() * acc.z());
  const imu::Vector<3> grav = bno->getVector(Adafruit_BNO055::VECTOR_GRAVITY);      // m/s^2
  d.valid = true;
  updateFall(d, lin, grav);

#ifdef IMU_DEBUG_COMPARE
  const imu::Vector<3> e = bno->getVector(Adafruit_BNO055::VECTOR_EULER);
  Serial.printf("[CMP] BNO-Euler H %6.1f R %6.1f P %6.1f | Quat-Euler H %6.1f R %6.1f P %6.1f\n",
                e.x(), e.y(), e.z(), d.headingDeg, d.rollDeg, d.pitchDeg);
#endif

  // Kalibrierung nur in Ruhe speichern (dabei ist der BNO055 kurz im CONFIG-Modus)
  if (d.atRest) saveCalibrationIfReady();
  return d;
}

void imuCalibration(uint8_t &sys, uint8_t &gyro, uint8_t &accel, uint8_t &mag) {
  sys = gyro = accel = mag = 0;
  if (bno) bno->getCalibration(&sys, &gyro, &accel, &mag);
}
