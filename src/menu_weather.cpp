#include <Arduino.h>
#include <WiFi.h>
#include <cstring>

#include "menu.h"
#include "display.h"
#include "settings.h"
#include "weather_countries.h"
#include "tempest.h"
#include "noaa.h"
#include "screen_manager.h"
#include "weather_provider.h"
#include "notifications.h"

namespace
{
bool s_preserveNoaaEnabledTemp = false;
bool s_preserveIndoorAlertTemps = false;
char s_noaaPreferredLine[24] = "";

void closeLocationModalToPreviousMenu()
{
    locationModal.hide();

    if (!menuStack.empty())
    {
        MenuLevel prev = menuStack.back();
        menuStack.pop_back();
        currentMenuLevel = prev;

        switch (prev)
        {
        case MENU_MAIN:
            showMainMenuModal();
            break;
        case MENU_SYSTEM:
            showSystemModal();
            break;
        default:
            showMainMenuModal();
            break;
        }
        return;
    }

    currentMenuLevel = MENU_MAIN;
    showMainMenuModal();
}
}

bool preserveLocationModeTemp = false;
int cachedLocationModeTemp = static_cast<int>(DEVICE_LOCATION_MODE_LAT_LON);
char cachedLocationCountry[24] = "";
char cachedLocationCity[40] = "";
char cachedLocationPostal[20] = "";
char cachedLocationLat[16] = "";
char cachedLocationLon[16] = "";
int cachedLocationElevationTempM = 0;

static void requestDeviceLocationModalRefresh()
{
    preserveLocationModeTemp = true;
    cachedLocationModeTemp = static_cast<int>(deviceLocationMode);
    strncpy(cachedLocationCountry, deviceLocationCountry.c_str(), sizeof(cachedLocationCountry));
    cachedLocationCountry[sizeof(cachedLocationCountry) - 1] = '\0';
    strncpy(cachedLocationCity, deviceLocationCity.c_str(), sizeof(cachedLocationCity));
    cachedLocationCity[sizeof(cachedLocationCity) - 1] = '\0';
    strncpy(cachedLocationPostal, deviceLocationPostalCode.c_str(), sizeof(cachedLocationPostal));
    cachedLocationPostal[sizeof(cachedLocationPostal) - 1] = '\0';
    snprintf(cachedLocationLat, sizeof(cachedLocationLat), "%.4f", noaaLatitude);
    snprintf(cachedLocationLon, sizeof(cachedLocationLon), "%.4f", noaaLongitude);
    cachedLocationElevationTempM = static_cast<int>(lroundf(deviceElevationM));
    locationModal.hide();
    pendingModalFn = showDeviceLocationModal;
    pendingModalTime = millis() + 10;
}

void requestNoaaSettingsModalRefresh(const char *preferredLine)
{
    s_preserveNoaaEnabledTemp = true;
    s_preserveIndoorAlertTemps = true;
    if (preferredLine && preferredLine[0] != '\0')
    {
        strncpy(s_noaaPreferredLine, preferredLine, sizeof(s_noaaPreferredLine));
        s_noaaPreferredLine[sizeof(s_noaaPreferredLine) - 1] = '\0';
    }
    else
    {
        s_noaaPreferredLine[0] = '\0';
    }
    noaaModal.hide();
    pendingModalFn = showNoaaSettingsModal;
    pendingModalTime = millis() + 10;
}

void showNoaaSettingsModal()
{
    const bool rebuildingNoaa = (currentMenuLevel == MENU_NOAA) &&
                                (s_preserveNoaaEnabledTemp || s_preserveIndoorAlertTemps);
    if (currentMenuLevel != MENU_NONE && !rebuildingNoaa)
    {
        pushMenu(currentMenuLevel);
    }
    currentMenuLevel = MENU_NOAA;
    menuActive = true;

    static int noaaEnabledTemp = 0;
    static int noaaSourceTemp = 0;
    static int co2EnabledTemp = 0;
    static int tempEnabledTemp = 0;
    static int humidityEnabledTemp = 0;
    static int envTempThresholdTenths = 0;

    if (!s_preserveNoaaEnabledTemp)
        noaaEnabledTemp = noaaAlertsEnabled ? 1 : 0;
    noaaSourceTemp = static_cast<int>(noaaFetchSource);
    if (!s_preserveIndoorAlertTemps)
    {
        co2EnabledTemp = envAlertCo2Enabled ? 1 : 0;
        tempEnabledTemp = envAlertTempEnabled ? 1 : 0;
        humidityEnabledTemp = envAlertHumidityEnabled ? 1 : 0;
        envTempThresholdTenths = static_cast<int>(lroundf(static_cast<float>(dispTemp(envAlertTempThresholdC)) * 10.0f));
    }
    s_preserveNoaaEnabledTemp = false;
    s_preserveIndoorAlertTemps = false;

    String labels[InfoModal::MAX_LINES];
    InfoFieldType types[InfoModal::MAX_LINES];
    int *numberRefs[InfoModal::MAX_LINES];
    int numberCount = 0;
    int *chooserRefs[InfoModal::MAX_LINES];
    const char *const *chooserOpts[InfoModal::MAX_LINES];
    int chooserCounts[InfoModal::MAX_LINES];
    int chooserCount = 0;
    int lineCount = 0;
    const int noaaLineIdx = lineCount;
    labels[lineCount] = "NOAA Alerts";
    types[lineCount++] = InfoChooser;
    int getAlertLineIdx = -1;
    if (noaaEnabledTemp > 0)
    {
        labels[lineCount] = "Alert Source";
        types[lineCount++] = InfoChooser;
        getAlertLineIdx = lineCount;
        labels[lineCount] = "Get Alert";
        types[lineCount++] = InfoButton;
    }

    const int co2LineIdx = lineCount;
    labels[lineCount] = "CO2 Alert";
    types[lineCount++] = InfoChooser;
    if (co2EnabledTemp > 0)
    {
        labels[lineCount] = "CO2 Threshold (ppm)";
        types[lineCount] = InfoNumber;
        numberRefs[numberCount++] = &envAlertCo2Threshold;
        ++lineCount;
    }

    const int tempLineIdx = lineCount;
    labels[lineCount] = "Temp Alert";
    types[lineCount++] = InfoChooser;
    if (tempEnabledTemp > 0)
    {
        labels[lineCount] = (units.temp == TempUnit::F) ? "Temp Threshold (F)" : "Temp Threshold (C)";
        types[lineCount] = InfoNumber;
        numberRefs[numberCount++] = &envTempThresholdTenths;
        ++lineCount;
    }

    const int humidityLineIdx = lineCount;
    labels[lineCount] = "Humidity Alert";
    types[lineCount++] = InfoChooser;
    if (humidityEnabledTemp > 0)
    {
        labels[lineCount] = "Hum Low Threshold (%)";
        types[lineCount] = InfoNumber;
        numberRefs[numberCount++] = &envAlertHumidityLowThreshold;
        ++lineCount;
        labels[lineCount] = "Hum High Threshold (%)";
        types[lineCount] = InfoNumber;
        numberRefs[numberCount++] = &envAlertHumidityHighThreshold;
        ++lineCount;
    }

    static const char *alertsOpts[] = {"Off", "On"};
    static const char *noaaSourceOpts[] = {"Relay", "Direct"};
    chooserRefs[chooserCount] = &noaaEnabledTemp;
    chooserOpts[chooserCount] = alertsOpts;
    chooserCounts[chooserCount] = 2;
    ++chooserCount;
    if (noaaEnabledTemp > 0)
    {
        chooserRefs[chooserCount] = &noaaSourceTemp;
        chooserOpts[chooserCount] = noaaSourceOpts;
        chooserCounts[chooserCount] = 2;
        ++chooserCount;
    }
    chooserRefs[chooserCount] = &co2EnabledTemp;
    chooserOpts[chooserCount] = alertsOpts;
    chooserCounts[chooserCount] = 2;
    ++chooserCount;
    chooserRefs[chooserCount] = &tempEnabledTemp;
    chooserOpts[chooserCount] = alertsOpts;
    chooserCounts[chooserCount] = 2;
    ++chooserCount;
    chooserRefs[chooserCount] = &humidityEnabledTemp;
    chooserOpts[chooserCount] = alertsOpts;
    chooserCounts[chooserCount] = 2;
    ++chooserCount;

    noaaModal.setLines(labels, types, lineCount);
    noaaModal.setValueRefs(numberRefs, numberCount, chooserRefs, chooserCount, chooserOpts, chooserCounts, nullptr, 0, nullptr);
    noaaModal.setKeepOpenOnSelect(true);

    NumberFieldConfig co2Cfg;
    co2Cfg.step = 50;
    co2Cfg.minValue = 400;
    co2Cfg.maxValue = 5000;
    co2Cfg.hasBounds = true;
    co2Cfg.accelerateOnHold = true;

    NumberFieldConfig tempAlertCfg;
    tempAlertCfg.step = 5;
    tempAlertCfg.minValue = (units.temp == TempUnit::F) ? 500 : 100;
    tempAlertCfg.maxValue = (units.temp == TempUnit::F) ? 1220 : 500;
    tempAlertCfg.hasBounds = true;
    tempAlertCfg.accelerateOnHold = true;

    NumberFieldConfig humidityCfg;
    humidityCfg.step = 1;
    humidityCfg.minValue = 0;
    humidityCfg.maxValue = 100;
    humidityCfg.hasBounds = true;
    humidityCfg.accelerateOnHold = true;

    for (int i = 0; i < lineCount; ++i)
    {
        if (labels[i].startsWith("CO2 Threshold"))
            noaaModal.setNumberFieldConfig(i, co2Cfg);
        else if (labels[i].startsWith("Temp Threshold"))
            noaaModal.setNumberFieldConfig(i, tempAlertCfg);
        else if (labels[i].startsWith("Hum Low Threshold") || labels[i].startsWith("Hum High Threshold"))
            noaaModal.setNumberFieldConfig(i, humidityCfg);
    }

    noaaModal.setCallback([noaaLineIdx, co2LineIdx, tempLineIdx, humidityLineIdx, getAlertLineIdx](bool accepted, int btnIdx) {
        const bool prevEnabled = noaaAlertsEnabled;
        const NoaaFetchSource prevSource = noaaFetchSource;
        noaaAlertsEnabled = (noaaEnabledTemp > 0);
        noaaFetchSource = (noaaSourceTemp == static_cast<int>(NOAA_FETCH_SOURCE_DIRECT))
                              ? NOAA_FETCH_SOURCE_DIRECT
                              : NOAA_FETCH_SOURCE_RELAY;
        envAlertCo2Enabled = (co2EnabledTemp > 0);
        envAlertTempEnabled = (tempEnabledTemp > 0);
        envAlertHumidityEnabled = (humidityEnabledTemp > 0);
        const int selectedLine = noaaModal.getSelIndex();

        if (noaaAlertsEnabled != prevEnabled || noaaFetchSource != prevSource)
        {
            saveNoaaSettings();
            notifyNoaaSettingsChanged();
            Serial.printf("[NOAA] enabled=%d source=%s\n",
                          noaaAlertsEnabled,
                          (noaaFetchSource == NOAA_FETCH_SOURCE_DIRECT) ? "direct" : "relay");
        }
        saveCalibrationSettings();

        if (accepted && (btnIdx == getAlertLineIdx || selectedLine == getAlertLineIdx))
        {
            NoaaManualFetchResult result = requestNoaaManualFetch();
            if (result == NOAA_MANUAL_FETCH_STARTED)
            {
                noaaModal.hide();
                menuActive = false;
                currentMenuLevel = MENU_NONE;
                queueTemporaryAlertHeading("GETTING ALERT...", 1200);
            }
            else if (result == NOAA_MANUAL_FETCH_BUSY)
                showSectionHeading("FETCHING...", nullptr, 1200);
            else if (result == NOAA_MANUAL_FETCH_BLOCKED)
                showSectionHeading("WIFI BUSY", nullptr, 1200);
            else
                showSectionHeading("NOAA OFF", nullptr, 1200);
            return;
        }

        if (accepted &&
            (btnIdx == noaaLineIdx || selectedLine == noaaLineIdx ||
             btnIdx == co2LineIdx || selectedLine == co2LineIdx ||
             btnIdx == tempLineIdx || selectedLine == tempLineIdx ||
             btnIdx == humidityLineIdx || selectedLine == humidityLineIdx))
            return;
    });

    noaaModal.show();

    if (s_noaaPreferredLine[0] != '\0')
    {
        for (int i = 0; i < lineCount; ++i)
        {
            if (labels[i] == s_noaaPreferredLine)
            {
                noaaModal.setSelIndex(i);
                noaaModal.redraw();
                break;
            }
        }
        s_noaaPreferredLine[0] = '\0';
    }
}

void showDeviceLocationModal()
{
    if (deviceLocationMode == DEVICE_LOCATION_MODE_ZIP)
        refreshDeviceLocationZipDisplayName();

    bool rebuildingLocation = (currentMenuLevel == MENU_SYSLOCATION && preserveLocationModeTemp);
    if (currentMenuLevel != MENU_NONE && !rebuildingLocation)
    {
        pushMenu(currentMenuLevel);
    }
    currentMenuLevel = MENU_SYSLOCATION;
    menuActive = true;

    static int locationModeTemp = static_cast<int>(DEVICE_LOCATION_MODE_LAT_LON);
    static char countryBuf[24];
    static char cityBuf[40];
    static char postalBuf[20];
    static char latBuf[16];
    static char lonBuf[16];
    static char resolvedBuf[96];
    static int elevationTempM = 0;
    static const char *const locationModeLabels[] = {"City", "ZIP", "Lat/Lon"};
    static const int locationModeCount = sizeof(locationModeLabels) / sizeof(locationModeLabels[0]);

    if (preserveLocationModeTemp)
    {
        locationModeTemp = constrain(cachedLocationModeTemp, 0, locationModeCount - 1);
        strncpy(countryBuf, cachedLocationCountry, sizeof(countryBuf));
        countryBuf[sizeof(countryBuf) - 1] = '\0';
        strncpy(cityBuf, cachedLocationCity, sizeof(cityBuf));
        cityBuf[sizeof(cityBuf) - 1] = '\0';
        strncpy(postalBuf, cachedLocationPostal, sizeof(postalBuf));
        postalBuf[sizeof(postalBuf) - 1] = '\0';
        strncpy(latBuf, cachedLocationLat, sizeof(latBuf));
        latBuf[sizeof(latBuf) - 1] = '\0';
        strncpy(lonBuf, cachedLocationLon, sizeof(lonBuf));
        lonBuf[sizeof(lonBuf) - 1] = '\0';
        strncpy(resolvedBuf, deviceLocationDisplayResolvedName().c_str(), sizeof(resolvedBuf));
        resolvedBuf[sizeof(resolvedBuf) - 1] = '\0';
        elevationTempM = cachedLocationElevationTempM;
        preserveLocationModeTemp = false;
    }
    else
    {
        locationModeTemp = static_cast<int>(deviceLocationMode);
        strncpy(countryBuf, deviceLocationCountry.c_str(), sizeof(countryBuf));
        countryBuf[sizeof(countryBuf) - 1] = '\0';
        strncpy(cityBuf, deviceLocationCity.c_str(), sizeof(cityBuf));
        cityBuf[sizeof(cityBuf) - 1] = '\0';
        strncpy(postalBuf, deviceLocationPostalCode.c_str(), sizeof(postalBuf));
        postalBuf[sizeof(postalBuf) - 1] = '\0';
        snprintf(latBuf, sizeof(latBuf), "%.4f", noaaLatitude);
        snprintf(lonBuf, sizeof(lonBuf), "%.4f", noaaLongitude);
        strncpy(resolvedBuf, deviceLocationDisplayResolvedName().c_str(), sizeof(resolvedBuf));
        resolvedBuf[sizeof(resolvedBuf) - 1] = '\0';
        elevationTempM = static_cast<int>(lroundf(deviceElevationM));
    }

    String labels[9];
    InfoFieldType types[9];
    int *chooserRefs[1] = {&locationModeTemp};
    const char *const *chooserOpts[1] = {locationModeLabels};
    int chooserCounts[1] = {locationModeCount};
    int *numberRefs[1] = {&elevationTempM};
    char *textRefs[5] = {};
    int textSizes[5] = {};
    int lineCount = 0;
    int textRefCount = 0;

    labels[lineCount] = "Mode";
    types[lineCount++] = InfoChooser;

    if (locationModeTemp == static_cast<int>(DEVICE_LOCATION_MODE_CITY))
    {
        labels[lineCount] = "Country";
        types[lineCount++] = InfoText;
        textRefs[textRefCount] = countryBuf;
        textSizes[textRefCount++] = static_cast<int>(sizeof(countryBuf));

        labels[lineCount] = "City";
        types[lineCount++] = InfoText;
        textRefs[textRefCount] = cityBuf;
        textSizes[textRefCount++] = static_cast<int>(sizeof(cityBuf));
    }
    else if (locationModeTemp == static_cast<int>(DEVICE_LOCATION_MODE_ZIP))
    {
        labels[lineCount] = "Country";
        types[lineCount++] = InfoText;
        textRefs[textRefCount] = countryBuf;
        textSizes[textRefCount++] = static_cast<int>(sizeof(countryBuf));

        labels[lineCount] = "ZIP/Postal";
        types[lineCount++] = InfoText;
        textRefs[textRefCount] = postalBuf;
        textSizes[textRefCount++] = static_cast<int>(sizeof(postalBuf));
    }
    else
    {
        labels[lineCount] = "Latitude";
        types[lineCount++] = InfoText;
        textRefs[textRefCount] = latBuf;
        textSizes[textRefCount++] = static_cast<int>(sizeof(latBuf));

        labels[lineCount] = "Longitude";
        types[lineCount++] = InfoText;
        textRefs[textRefCount] = lonBuf;
        textSizes[textRefCount++] = static_cast<int>(sizeof(lonBuf));
    }

    labels[lineCount] = "Elevation (m)";
    types[lineCount++] = InfoNumber;

    labels[lineCount] = "Resolved";
    types[lineCount++] = InfoText;
    textRefs[textRefCount] = resolvedBuf;
    textSizes[textRefCount++] = static_cast<int>(sizeof(resolvedBuf));

    const int resolveLineIdx = lineCount;
    labels[lineCount] = "Resolve & Save";
    types[lineCount++] = InfoButton;

    locationModal.setLines(labels, types, lineCount);
    locationModal.setValueRefs(numberRefs, 1, chooserRefs, 1, chooserOpts, chooserCounts, textRefs, textRefCount, textSizes);
    locationModal.setKeepOpenOnSelect(true);

    NumberFieldConfig elevationCfg;
    elevationCfg.step = 1;
    elevationCfg.minValue = -500;
    elevationCfg.maxValue = 9000;
    elevationCfg.hasBounds = true;
    elevationCfg.accelerateOnHold = true;
    locationModal.setNumberFieldConfig(resolveLineIdx - 1, elevationCfg);

    locationModal.setCallback([resolveLineIdx](bool accepted, int btnIdx) {
        const int selectedLine = locationModal.getSelIndex();

        if (!accepted || (btnIdx != resolveLineIdx && selectedLine != resolveLineIdx))
            return;

        deviceLocationMode = static_cast<DeviceLocationMode>(constrain(locationModeTemp, 0, locationModeCount - 1));
        deviceLocationCountry = String(countryBuf);
        deviceLocationCity = String(cityBuf);
        deviceLocationPostalCode = String(postalBuf);
        deviceLocationCountry.trim();
        deviceLocationCity.trim();
        deviceLocationPostalCode.trim();
        if (deviceLocationMode == DEVICE_LOCATION_MODE_ZIP)
            deviceLocationCity = "";
        deviceLocationResolvedName = "";

        String latStr = String(latBuf);
        String lonStr = String(lonBuf);
        latStr.trim();
        lonStr.trim();

        if (deviceLocationMode == DEVICE_LOCATION_MODE_LAT_LON)
        {
            noaaLatitude = constrain(latStr.toFloat(), -90.0f, 90.0f);
            noaaLongitude = constrain(lonStr.toFloat(), -180.0f, 180.0f);
        }
        else
        {
            noaaLatitude = 0.0f;
            noaaLongitude = 0.0f;
        }

        deviceElevationM = constrain(static_cast<float>(elevationTempM), -500.0f, 9000.0f);
        deviceElevationAuto = false;

        const bool wifiReady = (WiFi.status() == WL_CONNECTED);
        bool resolved = false;
        if (wifiReady && deviceLocationMode == DEVICE_LOCATION_MODE_ZIP)
        {
            float zipLat = 0.0f;
            float zipLon = 0.0f;
            String zipCity;
            String zipResolved;
            if (resolvePostalLocationLikeWebUi(deviceLocationPostalCode,
                                               deviceLocationCountry,
                                               zipLat,
                                               zipLon,
                                               zipCity,
                                               zipResolved))
            {
                noaaLatitude = zipLat;
                noaaLongitude = zipLon;
                deviceLocationCity = zipCity;
                deviceLocationResolvedName = zipResolved;
                saveNoaaSettings();
                if (tzAutoByLocation)
                    applyTimezoneFromDeviceLocationCoordinates();
                resolved = true;
            }
        }
        if (!resolved)
        {
            saveNoaaSettings();
            resolved = resolveDeviceLocationCoordinates(true);
        }
        notifyNoaaSettingsChanged();

        if (!resolved && deviceLocationMode != DEVICE_LOCATION_MODE_LAT_LON)
        {
            wxv::notify::showNotification(wxv::notify::NotifyId::SaveFail, myRED, myWHITE, wifiReady ? "LOC FAIL" : "NO WIFI");
        }
        else
        {
            wxv::notify::showNotification(wxv::notify::NotifyId::SaveOk, myGREEN);
        }

        strncpy(resolvedBuf, deviceLocationDisplayResolvedName().c_str(), 95);
        resolvedBuf[95] = '\0';

        if (WiFi.status() == WL_CONNECTED &&
            (isDataSourceOpenMeteo() || isDataSourceOwm()))
        {
            wxv::provider::fetchActiveProviderData();
        }

        if (deviceLocationMode == DEVICE_LOCATION_MODE_LAT_LON || resolved)
        {
            if (deviceLocationMode == DEVICE_LOCATION_MODE_ZIP && resolved)
            {
                requestDeviceLocationModalRefresh();
                return;
            }
            closeLocationModalToPreviousMenu();
        }

        Serial.printf("[Location] mode=%s country='%s' city='%s' postal='%s' lat=%.4f lon=%.4f elev=%.0fm\n",
                      deviceLocationModeLabel(deviceLocationMode),
                      deviceLocationCountry.c_str(),
                      deviceLocationCity.c_str(),
                      deviceLocationPostalCode.c_str(),
                      noaaLatitude,
                      noaaLongitude,
                      deviceElevationM);
    });
    locationModal.show();
}

void showWeatherSettingsModal()
{

    if (currentMenuLevel != MENU_NONE)
    {
        pushMenu(currentMenuLevel);
    }
    currentMenuLevel = MENU_WEATHER;
    menuActive = true;

    static int owmCountryIndexTemp = owmCountryIndex;
    static char owmCountryCustomBuf[4] = "";
    static char owmCityBuf[32];
    static char owmKeyBuf[48];
    owmCountryIndexTemp = owmCountryIndex;
    strncpy(owmCountryCustomBuf, owmCountryCustom.c_str(), sizeof(owmCountryCustomBuf));
    strncpy(owmCityBuf, owmCity.c_str(), sizeof(owmCityBuf));
    strncpy(owmKeyBuf, owmApiKey.c_str(), sizeof(owmKeyBuf));

    String labels[] = {"Country", "Custom Code", "City", "OWM API Key"};
    InfoFieldType types[] = {InfoChooser, InfoText, InfoText, InfoText};
    int *chooserRefs[] = {&owmCountryIndexTemp};
    const char *const *chooserOpts[] = {countryLabels};
    int chooserCounts[] = {countryCount};
    char *textRefs[] = {owmCountryCustomBuf, owmCityBuf, owmKeyBuf};
    int textSizes[] = {sizeof(owmCountryCustomBuf), sizeof(owmCityBuf), sizeof(owmKeyBuf)};

    weatherModal.setLines(labels, types, 4);
    weatherModal.setValueRefs(nullptr, 0, chooserRefs, 1, chooserOpts, chooserCounts, textRefs, 3, textSizes);

    weatherModal.setCallback([](bool ok, int btnIdx) {
        String prevCity = owmCity;
        String prevApiKey = owmApiKey;
        int prevCountryIndex = owmCountryIndex;
        String prevCountryCustom = owmCountryCustom;

        int newCountryIndex = owmCountryIndexTemp;
        String newCountryCustom = String(owmCountryCustomBuf);
        newCountryCustom.trim();
        String newCity = String(owmCityBuf);
        newCity.trim();
        String newApiKey = String(owmKeyBuf);
        newApiKey.trim();

        bool settingsChanged =
            (newCountryIndex != prevCountryIndex) ||
            !newCountryCustom.equals(prevCountryCustom) ||
            !newCity.equals(prevCity) ||
            !newApiKey.equals(prevApiKey);

        owmCountryIndex = newCountryIndex;
        owmCountryCustom = newCountryCustom;
        owmCity = newCity;
        owmApiKey = newApiKey;

        String selectedCountryCode =
            (owmCountryIndex >= 0 && owmCountryIndex < (countryCount - 1))
                ? String(countryCodes[owmCountryIndex])
                : owmCountryCustom;

        saveWeatherSettings();
        Serial.printf("[WeatherModal] Saved Country=%s (%s), City=%s\n",
                      countryLabels[owmCountryIndex], selectedCountryCode.c_str(), owmCity.c_str());

        if (settingsChanged)
        {
            if (WiFi.status() == WL_CONNECTED)
            {
                wxv::provider::fetchActiveProviderData();
                requestScrollRebuild();
                serviceScrollRebuild();
                displayWeatherData();
            }
            reset_Time_and_Date_Display = true;
        }

        weatherModal.hide();
        currentMenuLevel = MENU_MAIN;
        currentMenuIndex = 0;
        menuScroll = 0;
    });
    weatherModal.show();
}

void showWfTempestModal()
{
    if (currentMenuLevel != MENU_NONE)
    {
        pushMenu(currentMenuLevel);
    }
    currentMenuLevel = MENU_TEMPEST;
    menuActive = true;

    static char wfTokenBuf[48];
    static char wfStationBuf[16];
    strncpy(wfTokenBuf, wfToken.c_str(), sizeof(wfTokenBuf));
    wfTokenBuf[sizeof(wfTokenBuf) - 1] = '\0';
    strncpy(wfStationBuf, wfStationId.c_str(), sizeof(wfStationBuf));
    wfStationBuf[sizeof(wfStationBuf) - 1] = '\0';

    String labels[] = {"WF Token", "WF Station ID"};
    InfoFieldType types[] = {InfoText, InfoText};
    char *textRefs[] = {wfTokenBuf, wfStationBuf};
    int textSizes[] = {sizeof(wfTokenBuf), sizeof(wfStationBuf)};

    tempestModal.setLines(labels, types, 2);
    tempestModal.setValueRefs(nullptr, 0, nullptr, 0, nullptr, nullptr, textRefs, 2, textSizes);

    tempestModal.setCallback([](bool, int) {
        String prevToken = wfToken;
        String prevStation = wfStationId;
        prevToken.trim();
        prevStation.trim();

        String newToken = String(wfTokenBuf);
        String newStation = String(wfStationBuf);
        newToken.trim();
        newStation.trim();

        bool credsChanged = !newToken.equals(prevToken) || !newStation.equals(prevStation);

        wfToken = newToken;
        wfStationId = newStation;
        saveWeatherSettings();

        if (credsChanged && isDataSourceWeatherFlow())
        {
            wxv::provider::fetchActiveProviderData();
        }

        tempestModal.hide();
        currentMenuLevel = MENU_MAIN;
        currentMenuIndex = 0;
        menuScroll = 0;
    });

    tempestModal.show();
}
