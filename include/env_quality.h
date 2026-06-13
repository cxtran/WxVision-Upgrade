#pragma once
#include <Arduino.h>
#include "display.h"

enum class EnvBand : int {
    Unknown = -1,
    Critical = 0,
    Poor = 1,
    Moderate = 2,
    Good = 3
};

uint16_t getTemperatureColor(float tempC);
uint16_t getHumidityColor(float humidity);
uint16_t getCO2Color(int ppm);
uint16_t getTVOCColor(int ppb);
uint16_t getAQIColor(int aqi);
const char* getAirQualityText();
const char* getCO2Label();

bool isIndoorAirSectionScreen(ScreenMode mode);
void setIndoorAirSectionPageForScreen(ScreenMode mode);
void resetIndoorAirSectionPage();
void stepIndoorAirSectionPage(int direction);
void refreshIndoorAirSectionScreen();
void tickIndoorAirSectionScreen();

void showEnvironmentalQualityScreen();
void showIndoorEnvironmentScreen();
void showIndoorAirQualityScreen();
void showIndoorAirStatusScreen();
void serviceEnvironmentalAlerts();
