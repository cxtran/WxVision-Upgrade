#include <Arduino.h>
#include <IRrecv.h>
#include <pins.h>
#include "sensors.h"
#include "display.h"
#include "alarm.h"
#include "menu.h"
#include "ir_codes.h"
#include <Wire.h>
#include "units.h"
#include "system.h"
#include "ir_learn.h"
#include <Adafruit_AHTX0.h>
#include <Adafruit_BMP280.h>
#if USE_SCD40_SENSOR
#include <SensirionI2CScd4x.h>
#endif
#if USE_ENS160_SENSOR
#include <ScioSense_ENS16x.h>
#endif
#include <freertos/FreeRTOS.h>
#include <freertos/portmacro.h>

#ifndef WXV_ENABLE_SERIAL_LOGS
#define WXV_ENABLE_SERIAL_LOGS 0
#endif

#if WXV_ENABLE_SERIAL_LOGS
#define WXV_SENSOR_LOG_PRINTF(...) Serial0.printf(__VA_ARGS__)
#define WXV_SENSOR_LOG_PRINTLN(...) Serial0.println(__VA_ARGS__)
#else
#define WXV_SENSOR_LOG_PRINTF(...) do {} while (0)
#define WXV_SENSOR_LOG_PRINTLN(...) do {} while (0)
#endif

// Brightness Sensor
// #define BRIGHTNESS_PIN 36    // GPIO 36 (ADC1_CH0)
#define FIXED_RESISTOR 10000 // 10kΩ resistor (Ohms)

// Light sensor gain (percentage)

static AirSensorData g_airSensorData = {
    false, NAN, NAN, NAN, -1, -1, -1, -1, "Unavailable"
};

float aht20_temp = NAN, aht20_hum = NAN;
bool airSensorReady = false;
bool aht20Ready = false;
bool scd40Present = false;
bool ens160Present = false;
bool aht20Present = false;
bool bmp280Present = false;
unsigned long airSensorInitMs = 0;
unsigned long airSensorLastSuccessMs = 0;
unsigned long aht20LastSuccessMs = 0;
int16_t airSensorLastError = 0;
uint32_t airSensorReadFailures = 0;

// bmp280
float bmp280_temp = NAN, bmp280_pressure = NAN;
bool bmp280Ready = false;

// Infrared Receiver
const uint16_t kRecvPin = IR_RECEIVE_PIN; // GPIO 34

IRrecv irrecv(kRecvPin);
decode_results results;

Adafruit_AHTX0 aht20;
Adafruit_BMP280 bmp280;
#if USE_SCD40_SENSOR
SensirionI2cScd4x scd4x;
static unsigned long s_lastScd40InitAttemptMs = 0;
static unsigned long s_scd40LastSuccessMs = 0;
static unsigned long s_scd40InitMs = 0;
static int16_t s_scd40LastError = 0;
static uint32_t s_scd40ReadFailures = 0;
static bool s_scd40Ready = false;
static int s_scd40Co2Ppm = -1;
static float s_scd40TempC = NAN;
static float s_scd40Humidity = NAN;
#endif
#if USE_ENS160_SENSOR
ENS160 ens160;
static uint8_t s_ens160Address = 0;
static uint8_t s_ens160Validity = 3;
static unsigned long s_lastEns160InitAttemptMs = 0;
static unsigned long s_ens160LastSuccessMs = 0;
static unsigned long s_ens160InitMs = 0;
static int16_t s_ens160LastError = 0;
static uint32_t s_ens160ReadFailures = 0;
static bool s_ens160Ready = false;
static int s_ens160Eco2Ppm = -1;
static int s_ens160TvocPpb = -1;
static int s_ens160Aqi = -1;
#endif
static unsigned long s_lastAhtInitAttemptMs = 0;
static unsigned long s_lastBmpInitAttemptMs = 0;
static float s_lastCalibratedLux = NAN;
static float s_lastRawLux = NAN;

static float computeCalibratedLux(float rawLux)
{
  float gain = lightGain / 100.0f;
  float calibratedLux = rawLux * gain;

  const float minLux = 1.0f;
  const float maxLux = 700.0f;
  if (calibratedLux < minLux)
    calibratedLux = minLux;
  if (calibratedLux > maxLux)
    calibratedLux = maxLux;

  return calibratedLux;
}

namespace
{
  constexpr uint32_t kAirSensorRestartThreshold = 3;
  constexpr unsigned long kSensorRetryIntervalMs = 15000UL;

#if USE_SCD40_SENSOR
  bool scd40DataIsFresh(unsigned long staleAfterMs = 90000UL)
  {
    return s_scd40LastSuccessMs != 0 && (millis() - s_scd40LastSuccessMs) <= staleAfterMs;
  }

  bool scd40IsWarmingUp(unsigned long warmupMs = 90000UL)
  {
    if (!scd40Present)
      return false;
    if (s_scd40InitMs == 0)
      return true;
    return (millis() - s_scd40InitMs) < warmupMs;
  }

  bool scd40HasFault()
  {
    return scd40Present && (!s_scd40Ready || (!scd40IsWarmingUp(180000UL) && !scd40DataIsFresh(180000UL)));
  }
#endif

#if USE_ENS160_SENSOR
  bool ens160DataIsFresh(unsigned long staleAfterMs = 90000UL)
  {
    return s_ens160LastSuccessMs != 0 && (millis() - s_ens160LastSuccessMs) <= staleAfterMs;
  }

  bool ens160IsWarmingUp(unsigned long warmupMs = 90000UL)
  {
    if (!ens160Present || !s_ens160Ready)
      return false;
    if (s_ens160Eco2Ppm > 0 || s_ens160TvocPpb >= 0 || s_ens160Aqi > 0)
      return false;
    if (s_ens160InitMs == 0)
      return true;
    return s_ens160Validity == 1 || s_ens160Validity == 2 || (millis() - s_ens160InitMs) < warmupMs;
  }

  bool ens160HasFault()
  {
    return ens160Present && (!s_ens160Ready || (!ens160IsWarmingUp(180000UL) && !ens160DataIsFresh(180000UL)));
  }
#endif

  bool hasPrimaryScd40Co2()
  {
#if USE_SCD40_SENSOR
    return scd40Present && scd40DataIsFresh() && s_scd40Co2Ppm > 0;
#else
    return false;
#endif
  }

  void refreshAirSensorData()
  {
    g_airSensorData.temperatureC = NAN;
    g_airSensorData.humidity = NAN;
    g_airSensorData.pressureHpa = NAN;
    g_airSensorData.co2Ppm = -1;
    g_airSensorData.eco2Ppm = -1;
    g_airSensorData.tvocPpb = -1;
    g_airSensorData.aqi = -1;

#if USE_SCD40_SENSOR
    if (scd40DataIsFresh())
    {
      g_airSensorData.co2Ppm = s_scd40Co2Ppm;
      g_airSensorData.temperatureC = s_scd40TempC;
      g_airSensorData.humidity = s_scd40Humidity;
    }
#endif

#if USE_ENS160_SENSOR
    if (ens160DataIsFresh())
    {
      if (g_airSensorData.co2Ppm <= 0)
        g_airSensorData.co2Ppm = s_ens160Eco2Ppm;
      g_airSensorData.eco2Ppm = s_ens160Eco2Ppm;
      g_airSensorData.tvocPpb = s_ens160TvocPpb;
      g_airSensorData.aqi = s_ens160Aqi;
    }
#endif

    if (!isfinite(g_airSensorData.temperatureC) && aht20DataIsFresh())
      g_airSensorData.temperatureC = aht20_temp;
    if (!isfinite(g_airSensorData.humidity) && aht20DataIsFresh())
      g_airSensorData.humidity = aht20_hum;
    if (bmp280Ready && isfinite(bmp280_pressure) && bmp280_pressure > 200.0f)
      g_airSensorData.pressureHpa = bmp280_pressure;

    airSensorReady = false;
    airSensorInitMs = 0;
    airSensorLastSuccessMs = 0;
    airSensorLastError = 0;
    airSensorReadFailures = 0;

#if USE_SCD40_SENSOR
    if (scd40Present)
    {
      airSensorReady = airSensorReady || s_scd40Ready;
      if (airSensorInitMs == 0 || (s_scd40InitMs != 0 && s_scd40InitMs < airSensorInitMs))
        airSensorInitMs = s_scd40InitMs;
      if (s_scd40LastSuccessMs > airSensorLastSuccessMs)
        airSensorLastSuccessMs = s_scd40LastSuccessMs;
      airSensorLastError = s_scd40LastError;
      airSensorReadFailures = s_scd40ReadFailures;
    }
#endif
#if USE_ENS160_SENSOR
    if (ens160Present)
    {
      airSensorReady = airSensorReady || s_ens160Ready;
      if (airSensorInitMs == 0 || (s_ens160InitMs != 0 && s_ens160InitMs < airSensorInitMs))
        airSensorInitMs = s_ens160InitMs;
      if (s_ens160LastSuccessMs > airSensorLastSuccessMs)
        airSensorLastSuccessMs = s_ens160LastSuccessMs;
      if (airSensorLastError == 0)
        airSensorLastError = s_ens160LastError;
      airSensorReadFailures = max<uint32_t>(airSensorReadFailures, s_ens160ReadFailures);
    }
#endif

    g_airSensorData.sensorSource = activeAirSensorShortName();

    g_airSensorData.valid =
        (g_airSensorData.co2Ppm > 0) || (g_airSensorData.eco2Ppm > 0) ||
        (g_airSensorData.tvocPpb >= 0) || (g_airSensorData.aqi >= 0) ||
        isfinite(g_airSensorData.temperatureC) || isfinite(g_airSensorData.humidity) ||
        isfinite(g_airSensorData.pressureHpa);
  }

  bool i2cDeviceResponds(uint8_t address)
  {
    Wire.beginTransmission(address);
    return Wire.endTransmission() == 0;
  }

  int readI2cRegister8(uint8_t address, uint8_t reg)
  {
    Wire.beginTransmission(address);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0)
      return -1;
    if (Wire.requestFrom(static_cast<int>(address), 1) != 1)
      return -1;
    return Wire.read();
  }

  void logI2cDiagnostics()
  {
    WXV_SENSOR_LOG_PRINTF("I2C pins SDA=%d SCL=%d\n", I2C_SDA, I2C_SCL);

    bool anyFound = false;
    for (uint8_t address = 1; address < 0x7F; ++address)
    {
      if (!i2cDeviceResponds(address))
        continue;
      anyFound = true;
      WXV_SENSOR_LOG_PRINTF("I2C device found at 0x%02X\n", address);
    }

    if (!anyFound)
      WXV_SENSOR_LOG_PRINTLN(F("I2C scan: no devices found"));

    const uint8_t probeAddresses[] = {0x76, 0x77};
    for (uint8_t address : probeAddresses)
    {
      if (!i2cDeviceResponds(address))
      {
        WXV_SENSOR_LOG_PRINTF("Probe 0x%02X: no ACK\n", address);
        continue;
      }

      const int chipId = readI2cRegister8(address, 0xD0);
      if (chipId < 0)
        WXV_SENSOR_LOG_PRINTF("Probe 0x%02X: ACK but chip ID read failed\n", address);
      else
        WXV_SENSOR_LOG_PRINTF("Probe 0x%02X: chip ID 0x%02X\n", address, chipId & 0xFF);
    }
  }

#if USE_SCD40_SENSOR
  bool startScd40PeriodicMeasurement()
  {
    s_scd40InitMs = millis();
    s_scd40LastError = scd4x.startPeriodicMeasurement();
    if (s_scd40LastError == 0)
    {
      scd40Present = true;
      s_scd40Ready = true;
      s_scd40ReadFailures = 0;
      WXV_SENSOR_LOG_PRINTLN(F("SCD40 initialized"));
      return true;
    }

    s_scd40Ready = false;
    WXV_SENSOR_LOG_PRINTF("SCD40 startPeriodicMeasurement failed: %d\n", s_scd40LastError);
    return false;
  }

  bool initializeScd40()
  {
    s_lastScd40InitAttemptMs = millis();
    scd40Present = i2cDeviceResponds(0x62);
    if (!scd40Present)
    {
      s_scd40Ready = false;
      s_scd40Co2Ppm = -1;
      s_scd40TempC = NAN;
      s_scd40Humidity = NAN;
      WXV_SENSOR_LOG_PRINTLN(F("SCD40 not detected"));
      return false;
    }

    scd4x.begin(Wire, 0x62);

    if (startScd40PeriodicMeasurement())
      return true;

    // Warm resets can leave the SCD40 already measuring; stop/reinit and retry
    // so the sensor recovers without affecting other I2C devices.
    WXV_SENSOR_LOG_PRINTLN(F("SCD40 init retry after stop/reinit"));
    scd4x.stopPeriodicMeasurement();
    delay(500);
    scd4x.reinit();
    delay(20);
    return startScd40PeriodicMeasurement();
  }

  void handleScd40ReadError(const char *step, int16_t error)
  {
    s_scd40LastError = error;
    ++s_scd40ReadFailures;
    WXV_SENSOR_LOG_PRINTF("SCD40 %s failed: %d\n", step, error);

    if (s_scd40ReadFailures < kAirSensorRestartThreshold)
      return;

    WXV_SENSOR_LOG_PRINTLN(F("SCD40 restarting periodic measurement"));
    scd4x.stopPeriodicMeasurement();
    delay(20);
    scd4x.reinit();
    delay(20);
    startScd40PeriodicMeasurement();
  }
#endif

  bool initializeAht20()
  {
#if !USE_AHT20_SENSOR
    aht20Ready = false;
    aht20Present = false;
    aht20_temp = NAN;
    aht20_hum = NAN;
    return false;
#else
    s_lastAhtInitAttemptMs = millis();
    aht20Present = i2cDeviceResponds(0x38);
    if (!aht20Present)
    {
      aht20Ready = false;
      aht20_temp = NAN;
      aht20_hum = NAN;
      WXV_SENSOR_LOG_PRINTLN(F("AHT20/AHT21 not detected"));
      return false;
    }
    if (aht20.begin(&Wire))
    {
      aht20Ready = true;
      WXV_SENSOR_LOG_PRINTLN(F("AHT20 initialized"));
      return true;
    }

    aht20Ready = false;
    aht20_temp = NAN;
    aht20_hum = NAN;
    WXV_SENSOR_LOG_PRINTLN(F("Could not find AHT20/AHT21"));
    return false;
#endif
  }

  bool initializeBmp280()
  {
#if !USE_BMP280_SENSOR
    bmp280Ready = false;
    bmp280Present = false;
    bmp280_temp = NAN;
    bmp280_pressure = NAN;
    return false;
#else
    s_lastBmpInitAttemptMs = millis();
    bmp280Present = i2cDeviceResponds(0x76) || i2cDeviceResponds(0x77);
    if (!bmp280Present)
    {
      bmp280Ready = false;
      bmp280_temp = NAN;
      bmp280_pressure = NAN;
      WXV_SENSOR_LOG_PRINTLN(F("BMP280 not detected"));
      return false;
    }
    if (bmp280.begin(0x76))
    {
      bmp280Ready = true;
      WXV_SENSOR_LOG_PRINTLN(F("BMP280 found at 0x76"));
      return true;
    }
    if (bmp280.begin(0x77))
    {
      bmp280Ready = true;
      WXV_SENSOR_LOG_PRINTLN(F("BMP280 found at 0x77"));
      return true;
    }

    bmp280Ready = false;
    bmp280_temp = NAN;
    bmp280_pressure = NAN;
    WXV_SENSOR_LOG_PRINTLN(F("Could not find BMP280"));
    return false;
#endif
  }

#if USE_ENS160_SENSOR
  int ens160ValidityState(Ens16x_DeviceStatus status)
  {
    return static_cast<int>((status >> 2) & 0x03);
  }

  bool initializeEns160()
  {
    static const uint8_t kEns160Addresses[] = {0x52, 0x53};
    s_lastEns160InitAttemptMs = millis();
    s_ens160InitMs = s_lastEns160InitAttemptMs;
    s_ens160Ready = false;
    ens160Present = false;

    for (uint8_t address : kEns160Addresses)
    {
      if (!i2cDeviceResponds(address))
        continue;
      ens160Present = true;
      ens160.begin(&Wire, address);
      if (!ens160.init())
        continue;
      if (ens160.startStandardMeasure() != RESULT_OK)
        continue;

      s_ens160Address = address;
      s_ens160Validity = 2;
      s_ens160Ready = true;
      s_ens160LastError = 0;
      s_ens160ReadFailures = 0;
      WXV_SENSOR_LOG_PRINTF("ENS160 initialized at 0x%02X\n", address);
      return true;
    }

    s_ens160LastError = RESULT_IO_ERROR;
    WXV_SENSOR_LOG_PRINTLN(ens160Present ? F("ENS160 detected but init failed") : F("ENS160 not detected"));
    return false;
  }

  void writeEns160Compensation()
  {
    if (!s_ens160Ready || !aht20DataIsFresh())
      return;

    // ENS160 eCO2 is estimated from VOC behavior. Feed external AHT20/AHT21
    // temperature and humidity for environmental compensation, but keep AHT as
    // the primary indoor temperature/humidity source shown in the UI.
    ens160.writeCompensation(
        Ens16x_CalcTempInFromCelsius(aht20_temp),
        Ens16x_CalcRhIn(aht20_hum));
  }
#endif

}

namespace
{
  constexpr uint8_t kVirtualIrQueueSize = 24;
  volatile IRCodes::WxKey s_virtualIrQueue[kVirtualIrQueueSize] = {};
  volatile uint8_t s_virtualIrHead = 0;
  volatile uint8_t s_virtualIrTail = 0;
  portMUX_TYPE s_virtualIrMux = portMUX_INITIALIZER_UNLOCKED;

  bool popVirtualIR(IRCodes::WxKey &out)
  {
    bool has = false;
    portENTER_CRITICAL(&s_virtualIrMux);
    if (s_virtualIrHead != s_virtualIrTail)
    {
      out = s_virtualIrQueue[s_virtualIrHead];
      s_virtualIrHead = (s_virtualIrHead + 1) % kVirtualIrQueueSize;
      has = true;
    }
    portEXIT_CRITICAL(&s_virtualIrMux);
    return has;
  }
}

void setupIRSensor()
{
  irrecv.enableIRIn(); // Start the receiver
  WXV_SENSOR_LOG_PRINTLN(F("VS1838B IR receiver test. Press buttons on your remote..."));
}

// Forward declaration for use in readIRSensor
static inline bool isAlarmCancelCode(IRCodes::WxKey key);

void readIRSensor()
{
  if (irrecv.decode(&results))
  {
    if (wxv::irlearn::isActive())
    {
      wxv::irlearn::onDecodedFrame(results);
      irrecv.resume();
      return;
    }
    IRCodes::WxKey key = IRCodes::WxKey::Unknown;
    if (!IRCodes::matchAnyProfile(results, key))
    {
      irrecv.resume();
      return;
    }
    if (isAlarmCurrentlyActive() && isAlarmCancelCode(key))
    {
        cancelActiveAlarm();
        irrecv.resume();
        return; // Swallow input while alarm is sounding
    }
    handleIRKey(key);
    irrecv.resume(); // Receive the next value
  }
}

void setupBrightnessSensor()
{
  analogReadResolution(12); // ESP32 default is 12 bits (0-4095)
  WXV_SENSOR_LOG_PRINTLN(F("GL5528 Brightness Sensor Test"));
}

float readBrightnessSensor()
{
  int adcValue = analogRead(BRIGHTNESS_PIN); // 0-4095
  float voltage = adcValue * 3.3 / 4095.0;   // ESP32 ADC ref = 3.3V
  float ldrResistance = (3.3 - voltage) * FIXED_RESISTOR / voltage;
  float ldr_kOhm = ldrResistance / 1000.0;
  float lux = 500 * pow(ldr_kOhm, -1.4);
  s_lastRawLux = lux;


  return lux;
}

void setDisplayBrightnessFromLux(float lux)
{
  if (isScreenOff()) {
    return;
  }
  float calibratedLux = computeCalibratedLux(lux);
  s_lastCalibratedLux = calibratedLux;

  const float minLux = 1.0f;
  const float maxLux = 700.0f;
  const int minBrightness = 3;
  const int maxBrightness = 255;
  float scale = (log10(calibratedLux) - log10(minLux)) / (log10(maxLux) - log10(minLux));
  float sensitivity = 1.6;
  scale = pow(scale, sensitivity);
  if (scale < 0.0)
    scale = 0.0;
  if (scale > 1.0)
    scale = 1.0;

  int brightness = (int)(minBrightness + scale * (maxBrightness - minBrightness));
  if (brightness < minBrightness)
    brightness = minBrightness;
  if (brightness > maxBrightness)
    brightness = maxBrightness;

  setPanelBrightness(brightness);

}

float getCalibratedLux(float rawLux)
{
  float calibrated = computeCalibratedLux(rawLux);
  // Keep track of the most recent calibrated value even when auto-brightness is off
  s_lastCalibratedLux = calibrated;
  return calibrated;
}

float getLastCalibratedLux()
{
  return s_lastCalibratedLux;
}

float getLastRawLux()
{
  return s_lastRawLux;
}

static IRCodes::WxKey s_lastIrKey = IRCodes::WxKey::Unknown;
static unsigned long s_lastIrTimestamp = 0;
static bool s_lastIrWasVirtual = false;
static IRCodes::WxKey s_lastPhysicalDeliveredKey = IRCodes::WxKey::Unknown;
static unsigned long s_lastPhysicalDeliveredAt = 0;
static IRCodes::WxKey s_lastDebouncedKey = IRCodes::WxKey::Unknown;
static unsigned long s_lastDebouncedAt = 0;
static const unsigned long IR_PHYSICAL_REPEAT_BLOCK_MS = 180UL;
// While alarm is firing, any IR key cancels/snoozes it.
static inline bool isAlarmCancelCode(IRCodes::WxKey /*key*/) { return true; }

bool startUniversalRemoteLearning()
{
  return wxv::irlearn::start();
}

bool clearUniversalRemoteLearning()
{
  return wxv::irlearn::clearLearnedRemote();
}

IRCodes::WxKey getIRCodeNonBlocking()
{
  IRCodes::WxKey queuedKey = IRCodes::WxKey::Unknown;
  if (popVirtualIR(queuedKey))
  {
    if (wxv::irlearn::isActive())
    {
      if (queuedKey == IRCodes::WxKey::Cancel || queuedKey == IRCodes::WxKey::Menu)
      {
        wxv::irlearn::cancel();
      }
      return IRCodes::WxKey::Unknown;
    }
    WXV_SENSOR_LOG_PRINTF("Virtual IR Key: %s\n", IRCodes::keyName(queuedKey));
    if (isAlarmCurrentlyActive() && isAlarmCancelCode(queuedKey))
    {
        cancelActiveAlarm();
        s_lastIrKey = IRCodes::WxKey::Unknown;
        return IRCodes::WxKey::Unknown; // Swallow input while alarm is snoozed
    }
    if (handleGlobalIRKey(queuedKey))
      return IRCodes::WxKey::Unknown;
    s_lastIrKey = queuedKey;
    s_lastIrTimestamp = millis();
    s_lastIrWasVirtual = true;
    return queuedKey;
  }

  static decode_results results;
  if (irrecv.decode(&results))
  {
    if (isAlarmCurrentlyActive())
    {
      cancelActiveAlarm();
      irrecv.resume();
      return IRCodes::WxKey::Unknown;
    }

    if (wxv::irlearn::isActive())
    {
      wxv::irlearn::onDecodedFrame(results);
      irrecv.resume();
      return IRCodes::WxKey::Unknown;
    }

    IRCodes::WxKey key = IRCodes::WxKey::Unknown;
    const bool isRepeatFrame = results.repeat;
    if (isRepeatFrame)
    {
      key = s_lastIrKey;
    }
    else
    {
      if (IRCodes::matchAnyProfile(results, key))
      {
        s_lastIrKey = key;
      }
    }
    s_lastIrTimestamp = millis();
    s_lastIrWasVirtual = false;
    irrecv.resume();

    if (key != IRCodes::WxKey::Unknown)
    {
      unsigned long now = millis();
      bool blockRepeat = false;

      // Global physical-IR repeat filter:
      // suppress short-interval duplicate frames (including protocol repeat frames).
      if (key == s_lastPhysicalDeliveredKey &&
          (now - s_lastPhysicalDeliveredAt) < IR_PHYSICAL_REPEAT_BLOCK_MS)
      {
        blockRepeat = true;
      }
      else if (isRepeatFrame &&
               (now - s_lastPhysicalDeliveredAt) < IR_PHYSICAL_REPEAT_BLOCK_MS)
      {
        blockRepeat = true;
      }

      if (blockRepeat)
      {
        return IRCodes::WxKey::Unknown;
      }

      s_lastPhysicalDeliveredKey = key;
      s_lastPhysicalDeliveredAt = now;
      if (isAlarmCurrentlyActive() && isAlarmCancelCode(key))
      {
          cancelActiveAlarm();
          s_lastIrKey = IRCodes::WxKey::Unknown;
          return IRCodes::WxKey::Unknown; // Consume the input; don't perform any action beyond snooze
      }
      if (handleGlobalIRKey(key))
        return IRCodes::WxKey::Unknown;
    }
    return key;
  }

  // Clear last code if we've been idle for a while to avoid stale repeats.
  if (s_lastIrKey != IRCodes::WxKey::Unknown && millis() - s_lastIrTimestamp > 500)
  {
    s_lastIrKey = IRCodes::WxKey::Unknown;
    s_lastPhysicalDeliveredKey = IRCodes::WxKey::Unknown;
  }

  return IRCodes::WxKey::Unknown;
}

IRCodes::WxKey getIRCodeDebounced(uint16_t debounceMs)
{
  IRCodes::WxKey key = getIRCodeNonBlocking();
  if (key == IRCodes::WxKey::Unknown)
  {
    return IRCodes::WxKey::Unknown;
  }

  // Virtual IR is injected by WebUI/buttons and should be handled immediately.
  if (s_lastIrWasVirtual)
  {
    return key;
  }

  unsigned long now = millis();
  if (key == s_lastDebouncedKey && (now - s_lastDebouncedAt) < debounceMs)
  {
    // Ignore rapid repeats of the same key for navigation-style input.
    return IRCodes::WxKey::Unknown;
  }

  s_lastDebouncedKey = key;
  s_lastDebouncedAt = now;
  return key;
}

void clearPendingIRInput()
{
  portENTER_CRITICAL(&s_virtualIrMux);
  s_virtualIrHead = 0;
  s_virtualIrTail = 0;
  portEXIT_CRITICAL(&s_virtualIrMux);

  s_lastIrWasVirtual = false;
  s_lastDebouncedKey = IRCodes::WxKey::Unknown;
  s_lastDebouncedAt = 0;
}

bool enqueueVirtualIRKey(IRCodes::WxKey key)
{
  bool ok = false;
  portENTER_CRITICAL(&s_virtualIrMux);
  uint8_t nextTail = (s_virtualIrTail + 1) % kVirtualIrQueueSize;
  if (nextTail != s_virtualIrHead)
  {
    s_virtualIrQueue[s_virtualIrTail] = key;
    s_virtualIrTail = nextTail;
    ok = true;
  }
  portEXIT_CRITICAL(&s_virtualIrMux);
  return ok;
}

IRCodes::WxKey mapLegacyCodeToKey(uint32_t legacy)
{
  return IRCodes::mapLegacyCodeToKey(legacy);
}

bool enqueueVirtualIRCode(uint32_t code)
{
  IRCodes::WxKey key = mapLegacyCodeToKey(code);
  if (key == IRCodes::WxKey::Unknown)
  {
    return false;
  }
  return enqueueVirtualIRKey(key);
}

void setupSensors()
{
  Wire.begin(I2C_SDA, I2C_SCL, 100000U);
  logI2cDiagnostics();
  IRCodes::loadLearnedProfile();

#if USE_SCD40_SENSOR
  initializeScd40();
#endif

  initializeAht20();
  initializeBmp280();

#if USE_ENS160_SENSOR
  initializeEns160();
#endif

  refreshAirSensorData();
}

void readAirSensor()
{
#if USE_SCD40_SENSOR
  if (!s_scd40Ready)
  {
    if (s_lastScd40InitAttemptMs == 0 || (millis() - s_lastScd40InitAttemptMs) >= kSensorRetryIntervalMs)
      initializeScd40();
  }
  else
  {
    bool isDataReady = false;
    int16_t error = scd4x.getDataReadyStatus(isDataReady);
    if (error != 0)
    {
      handleScd40ReadError("getDataReadyStatus", error);
    }
    else if (isDataReady)
    {
      uint16_t co2 = 0;
      float tempC = NAN;
      float humidity = NAN;
      error = scd4x.readMeasurement(co2, tempC, humidity);
      if (error != 0)
      {
        handleScd40ReadError("readMeasurement", error);
      }
      else
      {
        s_scd40Co2Ppm = static_cast<int>(co2);
        s_scd40TempC = tempC;
        s_scd40Humidity = humidity;
        s_scd40Ready = true;
        s_scd40LastError = 0;
        s_scd40ReadFailures = 0;
        s_scd40LastSuccessMs = millis();
      }
    }
    else if (s_scd40LastSuccessMs != 0 && (millis() - s_scd40LastSuccessMs) > 180000UL)
    {
      WXV_SENSOR_LOG_PRINTLN(F("SCD40 stale, restarting measurement"));
      scd4x.stopPeriodicMeasurement();
      delay(20);
      scd4x.reinit();
      delay(20);
      startScd40PeriodicMeasurement();
    }
  }
#endif

#if USE_ENS160_SENSOR
  if (!s_ens160Ready)
  {
    const unsigned long now = millis();
    if (s_lastEns160InitAttemptMs == 0 || (now - s_lastEns160InitAttemptMs) >= kSensorRetryIntervalMs)
      initializeEns160();
  }
  else
  {
    writeEns160Compensation();
    const Result result = ens160.update();
    if (result != RESULT_OK)
    {
      s_ens160LastError = result;
      ++s_ens160ReadFailures;
      if (s_ens160ReadFailures >= kAirSensorRestartThreshold)
        initializeEns160();
    }
    else
    {
      s_ens160LastError = 0;
      s_ens160ReadFailures = 0;
      s_ens160Validity = static_cast<uint8_t>(ens160ValidityState(ens160.getDeviceStatus()));

      if (ens160.hasNewData())
      {
        s_ens160Eco2Ppm = static_cast<int>(ens160.getEco2());
        s_ens160TvocPpb = static_cast<int>(ens160.getTvoc());
        s_ens160Aqi = static_cast<int>(ens160.getAirQualityIndex_UBA());
        s_ens160Eco2Ppm = (s_ens160Eco2Ppm > 0) ? s_ens160Eco2Ppm : -1;
        s_ens160TvocPpb = (s_ens160TvocPpb >= 0) ? s_ens160TvocPpb : -1;
        s_ens160Aqi = (s_ens160Aqi > 0) ? s_ens160Aqi : -1;
        s_ens160LastSuccessMs = millis();
      }
    }
  }
#endif

  refreshAirSensorData();
}

void readAuxEnvSensors()
{
  const unsigned long now = millis();
  if (!aht20Ready && (s_lastAhtInitAttemptMs == 0 || (now - s_lastAhtInitAttemptMs) >= kSensorRetryIntervalMs))
    initializeAht20();

  if (aht20Ready)
  {
    sensors_event_t humidityEvent;
    sensors_event_t tempEvent;
    if (aht20.getEvent(&humidityEvent, &tempEvent))
    {
      aht20_temp = tempEvent.temperature;
      aht20_hum = humidityEvent.relative_humidity;
      aht20LastSuccessMs = millis();
    }
    else
    {
      aht20Ready = false;
      aht20_temp = NAN;
      aht20_hum = NAN;
    }
  }

  if (!bmp280Ready && (s_lastBmpInitAttemptMs == 0 || (now - s_lastBmpInitAttemptMs) >= kSensorRetryIntervalMs))
    initializeBmp280();

  if (bmp280Ready)
  {
    bmp280_temp = bmp280.readTemperature();
    bmp280_pressure = bmp280.readPressure() / 100.0F;
  }
  else
  {
    bmp280_temp = NAN;
    bmp280_pressure = NAN;
  }

  refreshAirSensorData();
}

bool newAirQualityData = false;
bool newAHT20_BMP280Data = false;

const AirSensorData &getAirSensorData()
{
  return g_airSensorData;
}

IndoorSensorData getIndoorSensorData()
{
  IndoorSensorData data = {};
  data.temperatureC = currentIndoorTemperatureC();
  data.humidity = currentIndoorHumidityPercent();
  data.pressureHpa = (!isnan(bmp280_pressure) && bmp280_pressure > 200.0f) ? bmp280_pressure : NAN;
  data.co2Ppm = currentAirCo2Ppm();
  data.eco2Ppm = currentAirEco2Ppm();
  data.tvocPpb = currentAirTvocPpb();
  data.aqi = currentAirQualityIndex();
  data.sourceName = activeAirSensorLongName();

  data.hasTemp = isfinite(data.temperatureC);
  data.hasHumidity = isfinite(data.humidity);
  data.hasPressure = isfinite(data.pressureHpa);
  data.hasCO2 = data.co2Ppm > 0 && !airSensorUsesEstimatedCo2();
  data.hasECO2 = data.eco2Ppm > 0;
  data.hasTVOC = data.tvocPpb >= 0;
  data.hasAQI = data.aqi > 0;
  data.valid = data.hasTemp || data.hasHumidity || data.hasPressure ||
               data.hasCO2 || data.hasECO2 || data.hasTVOC || data.hasAQI;
  return data;
}

bool airSensorDataIsFresh(unsigned long staleAfterMs)
{
  return currentAirCo2Ppm() > 0 && airSensorLastSuccessMs != 0 && (millis() - airSensorLastSuccessMs) <= staleAfterMs;
}

bool airSensorIsWarmingUp(unsigned long warmupMs)
{
  if (hasPrimaryScd40Co2())
  {
#if USE_SCD40_SENSOR
    return scd40IsWarmingUp(warmupMs);
#endif
  }
#if USE_ENS160_SENSOR
  if (ens160Present)
    return ens160IsWarmingUp(warmupMs);
#endif
  return false;
}

bool aht20DataIsFresh(unsigned long staleAfterMs)
{
  return aht20LastSuccessMs != 0 && (millis() - aht20LastSuccessMs) <= staleAfterMs;
}

float currentIndoorTemperatureSensorC()
{
#if USE_SCD40_SENSOR
  if (scd40DataIsFresh() && isfinite(s_scd40TempC))
    return s_scd40TempC;
#endif
  if (isfinite(aht20_temp) && aht20DataIsFresh())
    return aht20_temp;
  return NAN;
}

float currentIndoorHumiditySensorPercent()
{
#if USE_SCD40_SENSOR
  if (scd40DataIsFresh() && isfinite(s_scd40Humidity))
    return s_scd40Humidity;
#endif
  if (isfinite(aht20_hum) && aht20DataIsFresh())
    return aht20_hum;
  return NAN;
}

float currentIndoorTemperatureC()
{
  const float sensorTemp = currentIndoorTemperatureSensorC();
  if (!isfinite(sensorTemp))
    return NAN;
  return sensorTemp + tempOffset;
}

float currentIndoorHumidityPercent()
{
  const float sensorHumidity = currentIndoorHumiditySensorPercent();
  if (!isfinite(sensorHumidity))
    return NAN;
  return constrain(sensorHumidity + humOffset, 0.0f, 100.0f);
}

bool indoorTempHumidityUsingFallback()
{
  return
#if USE_SCD40_SENSOR
         scd40Present && (!isfinite(s_scd40TempC) || !scd40DataIsFresh()) &&
#else
         false &&
#endif
         isfinite(aht20_temp) && aht20DataIsFresh() && isfinite(aht20_hum);
}

int currentAirCo2Ppm()
{
  return (g_airSensorData.co2Ppm > 0) ? g_airSensorData.co2Ppm : -1;
}

int currentAirEco2Ppm()
{
  return (g_airSensorData.eco2Ppm > 0) ? g_airSensorData.eco2Ppm : -1;
}

int currentAirTvocPpb()
{
  return g_airSensorData.tvocPpb;
}

int currentAirQualityIndex()
{
  return g_airSensorData.aqi;
}

bool airSensorUsesEstimatedCo2()
{
#if USE_SCD40_SENSOR
  if (hasPrimaryScd40Co2())
    return false;
#endif
#if USE_ENS160_SENSOR
  return ens160Present;
#else
  return false;
#endif
}

const char *airSensorCo2Label()
{
  return airSensorUsesEstimatedCo2() ? "eCO2" : "CO2";
}

const char *activeAirSensorShortName()
{
#if USE_SCD40_SENSOR
  if (scd40Present)
    return "SCD40";
#endif
#if USE_ENS160_SENSOR
  if (ens160Present)
    return "ENS160";
#endif
  return "Unavailable";
}

const char *activeAirSensorLongName()
{
#if USE_SCD40_SENSOR && USE_ENS160_SENSOR
  if (scd40Present && ens160Present)
    return "SCD40 + ENS160 + AHT20/AHT21 + BMP280";
#endif
#if USE_SCD40_SENSOR
  if (scd40Present)
    return "SCD40";
#endif
#if USE_ENS160_SENSOR
  if (ens160Present)
    return "ENS160 + AHT20/AHT21 + BMP280";
#endif
  if (aht20Present || bmp280Present)
    return "AHT20/AHT21 + BMP280";
  return "Unavailable";
}

const char *currentIndoorTemperatureSourceLabel()
{
#if USE_SCD40_SENSOR
  if (scd40Present && !indoorTempHumidityUsingFallback())
    return "SCD40";
#endif
  if (aht20Present)
    return "AHT20/AHT21";
  return "Unavailable";
}

const char *currentIndoorHumiditySourceLabel()
{
#if USE_SCD40_SENSOR
  if (scd40Present && !indoorTempHumidityUsingFallback())
    return "SCD40";
#endif
  if (aht20Present)
    return "AHT20/AHT21";
  return "Unavailable";
}

bool hasAnyInternalSensors()
{
  return scd40Present || ens160Present || aht20Present || bmp280Present;
}

bool hasIndoorEnvironmentSensors()
{
  return hasIndoorTemperatureSensor() || hasIndoorHumiditySensor() || hasIndoorPressureSensor();
}

bool hasIndoorAirQualitySensors()
{
  return hasIndoorCo2Sensor();
}

bool hasIndoorTemperatureSensor()
{
  return scd40Present || aht20Present;
}

bool hasIndoorHumiditySensor()
{
  return scd40Present || aht20Present;
}

bool hasIndoorPressureSensor()
{
  return bmp280Present;
}

bool hasIndoorCo2Sensor()
{
  return scd40Present || ens160Present;
}

bool internalSensorFailureActive()
{
  const bool ahtFault = aht20Present && (!aht20Ready || !aht20DataIsFresh(180000UL));
  const bool bmpFault = bmp280Present && !bmp280Ready;
  return ahtFault || bmpFault
#if USE_SCD40_SENSOR
         || scd40HasFault()
#endif
#if USE_ENS160_SENSOR
         || ens160HasFault()
#endif
      ;
}


