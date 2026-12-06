#pragma once
#include <Arduino.h>
#include "sensor.h"
#include "imu.h"
#include "gps.h"
#include "mic.h"

bool sdBegin();               // legt neue Datei flug_NNN.csv an
const char *sdFileName();
void sdLog(const SensorData &s, const ImuData &i, const GpsData &g, const MicResult &m);
void sdFlushIfDue();          // regelmaessig aufrufen
void sdPrintTail(size_t bytes);  // Ende der aktuellen Datei seriell ausgeben
