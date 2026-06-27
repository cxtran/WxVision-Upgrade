#pragma once
#include "config.h"
#include "ir_codes.h"
#include <IRrecv.h>
#include <IRremoteESP8266.h>
#include <Arduino.h>

struct AirSensorData {
    bool valid;
    float temperatureC;
    float humidity;
    float pressureHpa;
    int co2Ppm;   // SCD40 true CO2 or ENS160 eCO2
    int tvocPpb;  // ENS160 only; -1 when unavailable
    int aqi;      // ENS160 AQI or derived indoor index
    int eco2Ppm;  // ENS160 eCO2; mirrors co2Ppm in ENS160 mode
    const char *sensorSource;
};

struct IndoorSensorData {
    bool valid;
    bool hasTemp;
    bool hasHumidity;
    bool hasPressure;
    bool hasCO2;
    bool hasECO2;
    bool hasTVOC;
    bool hasAQI;
    float temperatureC;
    float humidity;
    float pressureHpa;
    int co2Ppm;
    int eco2Ppm;
    int tvocPpb;
    int aqi;
    const char *sourceName;
};

extern float aht20_temp;
extern float aht20_hum;
extern float bmp280_temp;
extern float bmp280_pressure;
extern bool airSensorReady;
extern bool aht20Ready;
extern bool bmp280Ready;
extern bool scd40Present;
extern bool ens160Present;
extern bool aht20Present;
extern bool bmp280Present;
extern unsigned long airSensorInitMs;
extern unsigned long airSensorLastSuccessMs;
extern unsigned long aht20LastSuccessMs;
extern int16_t airSensorLastError;
extern uint32_t airSensorReadFailures;

extern bool newAirQualityData;
extern bool newAHT20_BMP280Data;
extern IRrecv irrecv;
extern decode_results results;

void setupIRSensor();

void readIRSensor();

void setupBrightnessSensor();

//void readBrightnessSensor();

float readBrightnessSensor();
float getCalibratedLux(float rawLux);
float getLastCalibratedLux();
float getLastRawLux();

void setDisplayBrightnessFromLux(float lux);

IRCodes::WxKey getIRCodeNonBlocking();
// Debounced IR read: suppresses rapid repeats of the same code.
// Used for general navigation so that only value adjustments (which call
// getIRCodeNonBlocking directly) remain highly responsive.
IRCodes::WxKey getIRCodeDebounced(uint16_t debounceMs = 200);
void clearPendingIRInput();
bool enqueueVirtualIRKey(IRCodes::WxKey key);
bool enqueueVirtualIRCode(uint32_t code);
IRCodes::WxKey mapLegacyCodeToKey(uint32_t legacy);
bool startUniversalRemoteLearning();
bool clearUniversalRemoteLearning();


void setupSensors();
void readAirSensor();
void readAuxEnvSensors();

const AirSensorData &getAirSensorData();
IndoorSensorData getIndoorSensorData();
bool airSensorDataIsFresh(unsigned long staleAfterMs = 90000UL);
bool airSensorIsWarmingUp(unsigned long warmupMs = 90000UL);
bool aht20DataIsFresh(unsigned long staleAfterMs = 90000UL);
float currentIndoorTemperatureC();
float currentIndoorHumidityPercent();
float currentIndoorTemperatureSensorC();
float currentIndoorHumiditySensorPercent();
bool indoorTempHumidityUsingFallback();
int currentAirCo2Ppm();
int currentAirEco2Ppm();
int currentAirTvocPpb();
int currentAirQualityIndex();
bool airSensorUsesEstimatedCo2();
const char *airSensorCo2Label();
const char *activeAirSensorShortName();
const char *activeAirSensorLongName();
const char *currentIndoorTemperatureSourceLabel();
const char *currentIndoorHumiditySourceLabel();
bool hasAnyInternalSensors();
bool hasIndoorEnvironmentSensors();
bool hasIndoorAirQualitySensors();
bool hasIndoorTemperatureSensor();
bool hasIndoorHumiditySensor();
bool hasIndoorPressureSensor();
bool hasIndoorCo2Sensor();
bool internalSensorFailureActive();

  
