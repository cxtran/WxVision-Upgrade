#include <Arduino.h>
#include <RTClib.h>
#include <cstring>
#include <cstdlib>

#include "menu.h"
#include "display.h"
#include "settings.h"
#include "chime_catalog.h"
#include "datetimesettings.h"
#include "notifications.h"
#include "units.h"

extern int dtYear, dtMonth, dtDay, dtHour, dtMinute, dtSecond;
extern int dtTimezoneIndex;
extern int dtTimezoneMode;
extern int dtManualOffset;
extern int dtFmt24;
extern int dtDateFmt;
extern int dtNtpPreset;
extern int dtAutoDst;
extern int dtHourlyAnnounce;
extern int dtHourlySoundMode;
extern int unitTempSel, unitPressSel, unitClockSel, unitWindSel, unitPrecipSel, unitDistanceSel;

namespace
{
int s_initialDtYear = 2000;
int s_initialDtMonth = 1;
int s_initialDtDay = 1;
int s_initialDtHour = 0;
int s_initialDtMinute = 0;
int s_initialDtSecond = 0;
}

void showDateTimeModal()
{
    if (currentMenuLevel != MENU_NONE)
        pushMenu(currentMenuLevel);
    currentMenuLevel = MENU_SYSDATETIME;
    menuActive = true;

    DateTime now;
    if (rtcReady)
        now = utcToLocal(rtc.now());
    else if (!getLocalDateTime(now))
        now = DateTime(2000, 1, 1, 0, 0, 0);

    dtYear = now.year();
    dtMonth = now.month();
    dtDay = now.day();
    dtHour = now.hour();
    dtMinute = now.minute();
    dtSecond = now.second();
    s_initialDtYear = dtYear;
    s_initialDtMonth = dtMonth;
    s_initialDtDay = dtDay;
    s_initialDtHour = dtHour;
    s_initialDtMinute = dtMinute;
    s_initialDtSecond = dtSecond;

    size_t tzCount = timezoneCount();
    if (tzCount > 31)
        tzCount = 31;

    int currentIndex = timezoneCurrentIndex();
    dtTimezoneMode = tzAutoByLocation ? 0 : 1;
    dtManualOffset = tzStandardOffset;
    dtAutoDst = tzAutoDst ? 1 : 0;
    if (currentIndex >= 0 && currentIndex < static_cast<int>(tzCount))
    {
        dtTimezoneIndex = currentIndex;
        dtManualOffset = timezoneInfoAt(currentIndex).offsetMinutes;
    }
    else
    {
        dtTimezoneIndex = static_cast<int>(tzCount);
        dtAutoDst = 0;
    }
    dtManualOffset = constrain(dtManualOffset, -720, 840);

    dtFmt24 = (fmt24 < 0 || fmt24 > 1) ? 1 : fmt24;
    dtDateFmt = (dateFmt < 0 || dateFmt > 2) ? 0 : dateFmt;
    dtHourlyAnnounce = hourlyTimeAnnouncementEnabled ? 1 : 0;
    dtHourlySoundMode = constrain(hourlyAnnouncementSoundMode, 0, static_cast<int>(wxv::audio::chimeCount()));

    static char ntpServerBuf[64];
    dtNtpPreset = ntpServerPreset;
    if (dtNtpPreset < 0 || dtNtpPreset > NTP_PRESET_CUSTOM)
        dtNtpPreset = NTP_PRESET_CUSTOM;

    if (dtNtpPreset == NTP_PRESET_CUSTOM)
        strncpy(ntpServerBuf, ntpServerHost, sizeof(ntpServerBuf) - 1);
    else
        strncpy(ntpServerBuf, ntpPresetHost(dtNtpPreset), sizeof(ntpServerBuf) - 1);
    ntpServerBuf[sizeof(ntpServerBuf) - 1] = '\0';

    static const char *const ntpPresetOptions[] = {
        ntpPresetHost(0), ntpPresetHost(1), ntpPresetHost(2), "Custom"};

    static const char *timezoneOptions[32];
    size_t tzOptCount = tzCount;
    for (size_t i = 0; i < tzOptCount; ++i)
    {
        timezoneOptions[i] = timezoneLabelAt(i);
    }
    timezoneOptions[tzOptCount] = "Custom Offset";
    int timezoneChooserCount = static_cast<int>(tzOptCount) + 1;

    static const char *fmt24Opts[] = {"12h", "24h"};
    static const char *dateFmtOpts[] = {"YYYY-MM-DD", "MM/DD/YYYY", "DD/MM/YYYY"};
    static const char *autoDstOpts[] = {"Off", "On"};
    static const char *timezoneModeOpts[] = {"Auto", "Manual"};
    static const char *hourlySoundOpts[1 + wxv::audio::kChimeCatalogCount];
    hourlySoundOpts[0] = "Time Only";
    for (size_t i = 0; i < wxv::audio::chimeCount(); ++i)
    {
        hourlySoundOpts[i + 1] = wxv::audio::chimeHourlyLabelAt(i);
    }

    char timeBuf[16];
    snprintf(timeBuf, sizeof(timeBuf), "%02d:%02d:%02d", dtHour, dtMinute, dtSecond);

    int activeOffset = timezoneOffsetForLocal(now);
    char offsetBuf[16];
    char offsetSign = (activeOffset >= 0) ? '+' : '-';
    int absOffset = abs(activeOffset);
    int offsetHours = absOffset / 60;
    int offsetMinutes = absOffset % 60;
    snprintf(offsetBuf, sizeof(offsetBuf), "UTC%c%02d:%02d", offsetSign, offsetHours, offsetMinutes);

    int currentIdx = timezoneCurrentIndex();
    bool dstActive = tzAutoDst && (activeOffset != tzStandardOffset);

    String tzShort = "Custom";
    if (currentIdx >= 0 && !timezoneIsCustom())
    {
        tzShort = timezoneInfoAt(static_cast<size_t>(currentIdx)).city;
    }

    String localSummary = "Local ";
    localSummary += timeBuf;
    localSummary += " (";
    localSummary += offsetBuf;
    if (tzAutoDst)
    {
        localSummary += dstActive ? " DST" : " Std";
    }
    else if (currentIdx >= 0 && timezoneSupportsDst(static_cast<size_t>(currentIdx)))
    {
        localSummary += " DST-off";
    }
    if (tzShort.length() > 0)
    {
        localSummary += ", ";
        localSummary += tzShort;
    }
    localSummary += ")";

    if (localSummary.length() > 44)
    {
        localSummary.remove(44);
        localSummary += "...";
    }

    String rtcNote = "RTC stores UTC; display applies TZ & DST";

    String lines[InfoModal::MAX_LINES];
    InfoFieldType types[InfoModal::MAX_LINES];
    int lineIdx = 0;

    lines[lineIdx] = localSummary;
    types[lineIdx++] = InfoLabel;

    lines[lineIdx] = "Timezone Mode";
    types[lineIdx++] = InfoChooser;
    lines[lineIdx] = "Timezone";
    types[lineIdx++] = InfoChooser;
    lines[lineIdx] = "Manual Offset (min)";
    types[lineIdx++] = InfoNumber;
    lines[lineIdx] = "Auto DST";
    types[lineIdx++] = InfoChooser;
    lines[lineIdx] = "Year";
    types[lineIdx++] = InfoNumber;
    lines[lineIdx] = "Month";
    types[lineIdx++] = InfoNumber;
    lines[lineIdx] = "Day";
    types[lineIdx++] = InfoNumber;
    lines[lineIdx] = "Hour";
    types[lineIdx++] = InfoNumber;
    lines[lineIdx] = "Minute";
    types[lineIdx++] = InfoNumber;
    lines[lineIdx] = "Second";
    types[lineIdx++] = InfoNumber;
    lines[lineIdx] = "Time Format";
    types[lineIdx++] = InfoChooser;
    lines[lineIdx] = "Hourly Announce";
    types[lineIdx++] = InfoChooser;
    lines[lineIdx] = "Hourly Sound";
    types[lineIdx++] = InfoChooser;
    lines[lineIdx] = "Date Format";
    types[lineIdx++] = InfoChooser;
    lines[lineIdx] = "NTP Preset";
    types[lineIdx++] = InfoChooser;
    lines[lineIdx] = "NTP Server";
    types[lineIdx++] = InfoText;
    const int syncButtonIndex = lineIdx;
    lines[lineIdx] = "Sync NTP";
    types[lineIdx++] = InfoButton;
    lines[lineIdx] = rtcNote;
    types[lineIdx++] = InfoLabel;

    int *intRefs[] = {&dtManualOffset, &dtYear, &dtMonth, &dtDay, &dtHour,
                      &dtMinute, &dtSecond};
    int *chooserRefs[] = {&dtTimezoneMode, &dtTimezoneIndex, &dtAutoDst, &dtFmt24, &dtHourlyAnnounce, &dtHourlySoundMode, &dtDateFmt, &dtNtpPreset};
    const char *const *chooserOptPtrs[] = {timezoneModeOpts, timezoneOptions, autoDstOpts, fmt24Opts, autoDstOpts, hourlySoundOpts, dateFmtOpts, ntpPresetOptions};
    int chooserOptCounts[] = {2, timezoneChooserCount, 2, 2, 2, static_cast<int>(wxv::audio::chimeCount()) + 1, 3, NTP_PRESET_CUSTOM + 1};
    char *textRefs[] = {ntpServerBuf};
    int textSizes[] = {64};

    dateModal.setLines(lines, types, lineIdx);
    dateModal.setValueRefs(intRefs, 7, chooserRefs, 8,
                           chooserOptPtrs, chooserOptCounts,
                           textRefs, 1, textSizes);
    dateModal.clearNumberFieldConfigs();
    NumberFieldConfig yearConfig;
    yearConfig.step = 1;
    yearConfig.minValue = 2020;
    yearConfig.maxValue = 2099;
    yearConfig.hasBounds = true;
    dateModal.setNumberFieldConfig(4, yearConfig);

    NumberFieldConfig monthConfig;
    monthConfig.step = 1;
    monthConfig.minValue = 1;
    monthConfig.maxValue = 12;
    monthConfig.hasBounds = true;
    monthConfig.wrap = true;
    monthConfig.accelerateOnHold = true;
    dateModal.setNumberFieldConfig(5, monthConfig);

    NumberFieldConfig dayConfig;
    dayConfig.step = 1;
    dayConfig.minValue = 1;
    dayConfig.maxValue = 31;
    dayConfig.hasBounds = true;
    dayConfig.wrap = true;
    dayConfig.accelerateOnHold = true;
    dayConfig.useDateDayRange = true;
    dateModal.setNumberFieldConfig(6, dayConfig);

    NumberFieldConfig hourConfig;
    hourConfig.step = 1;
    hourConfig.minValue = 0;
    hourConfig.maxValue = 23;
    hourConfig.hasBounds = true;
    hourConfig.wrap = true;
    hourConfig.accelerateOnHold = true;
    dateModal.setNumberFieldConfig(7, hourConfig);

    NumberFieldConfig minuteConfig;
    minuteConfig.step = 1;
    minuteConfig.minValue = 0;
    minuteConfig.maxValue = 59;
    minuteConfig.hasBounds = true;
    minuteConfig.wrap = true;
    minuteConfig.accelerateOnHold = true;
    dateModal.setNumberFieldConfig(8, minuteConfig);
    dateModal.setNumberFieldConfig(9, minuteConfig);
    dateModal.setShowNumberArrows(true);

    dateModal.setCallback([syncButtonIndex](bool accepted, int /*btnIdx*/) {
        int sel = dateModal.getSelIndex();
        auto applyCurrentTimezoneSelectionForSync = []() {
            int tzCountInt = static_cast<int>(timezoneCount());
            if (tzCountInt > 31)
                tzCountInt = 31;

            dtManualOffset = constrain(dtManualOffset, -720, 840);
            dtTimezoneIndex = constrain(dtTimezoneIndex, 0, tzCountInt);
            dtTimezoneMode = constrain(dtTimezoneMode, 0, 1);
            bool useCustomTz = (dtTimezoneIndex == tzCountInt);

            if (dtTimezoneMode == 0)
            {
                setTimezoneAutoByLocation(true);
                applyTimezoneFromDeviceLocationCoordinates();
                dtAutoDst = tzAutoDst ? 1 : 0;
            }
            else if (useCustomTz)
            {
                setTimezoneAutoByLocation(false);
                setCustomTimezoneOffset(dtManualOffset);
                dtAutoDst = 0;
            }
            else
            {
                setTimezoneAutoByLocation(false);
                selectTimezoneByIndex(dtTimezoneIndex);
                dtManualOffset = tzStandardOffset;
                dtAutoDst = tzAutoDst ? 1 : 0;
            }
        };

        if (sel == syncButtonIndex)
        {
            applyCurrentTimezoneSelectionForSync();
            dateModal.hide();
            wxv::notify::showNotification(wxv::notify::NotifyId::NtpSync, myWHITE);
            String chosenHost;
            if (dtNtpPreset == NTP_PRESET_CUSTOM)
            {
                chosenHost = String(ntpServerBuf);
            }
            else
            {
                const char *presetHost = ntpPresetHost(dtNtpPreset);
                if (presetHost)
                    chosenHost = String(presetHost);
            }
            setNtpServerFromHostString(chosenHost);
            dtNtpPreset = ntpServerPreset;
            strncpy(ntpServerBuf, ntpServerHost, sizeof(ntpServerBuf) - 1);
            ntpServerBuf[sizeof(ntpServerBuf) - 1] = '\0';

            bool ok = syncTimeFromNTP();
            wxv::notify::showNotification(ok ? wxv::notify::NotifyId::NtpOk : wxv::notify::NotifyId::NtpFail,
                                          ok ? myGREEN : myRED);
            if (ok)
            {
                getTimeFromRTC();
                DateTime localNow;
                if (!getLocalDateTime(localNow))
                {
                    localNow = DateTime(2000, 1, 1, 0, 0, 0);
                }
                dtYear = localNow.year();
                dtMonth = localNow.month();
                dtDay = localNow.day();
                dtHour = localNow.hour();
                dtMinute = localNow.minute();
                dtSecond = localNow.second();
                reset_Time_and_Date_Display = true;
            }
            hourlyTimeAnnouncementEnabled = (dtHourlyAnnounce > 0);
            hourlyAnnouncementSoundMode = constrain(dtHourlySoundMode, 0, static_cast<int>(wxv::audio::chimeCount()));
            saveDateTimeSettings();
            pendingModalFn = showDateTimeModal;
            pendingModalTime = millis() + 1500;
            return;
        }

        clampDateTimeFields(dtYear, dtMonth, dtDay, dtHour, dtMinute, dtSecond);
        dtManualOffset = constrain(dtManualOffset, -720, 840);
        dtTimezoneMode = constrain(dtTimezoneMode, 0, 1);

        int tzCountInt = static_cast<int>(timezoneCount());
        if (tzCountInt > 31)
            tzCountInt = 31;
        dtTimezoneIndex = constrain(dtTimezoneIndex, 0, tzCountInt);
        bool useCustomTz = (dtTimezoneIndex == tzCountInt);

        if (dtTimezoneMode == 0)
        {
            setTimezoneAutoByLocation(true);
            applyTimezoneFromDeviceLocationCoordinates();
        }
        else if (useCustomTz)
        {
            setTimezoneAutoByLocation(false);
            setCustomTimezoneOffset(dtManualOffset);
            dtAutoDst = 0;
        }
        else
        {
            setTimezoneAutoByLocation(false);
            selectTimezoneByIndex(dtTimezoneIndex);
            dtManualOffset = tzStandardOffset;
            dtAutoDst = tzAutoDst ? 1 : 0;
        }

        const bool timeFieldsChanged =
            dtYear != s_initialDtYear ||
            dtMonth != s_initialDtMonth ||
            dtDay != s_initialDtDay ||
            dtHour != s_initialDtHour ||
            dtMinute != s_initialDtMinute ||
            dtSecond != s_initialDtSecond;

        if (timeFieldsChanged)
        {
            DateTime manualLocal(dtYear, dtMonth, dtDay,
                                 dtHour, dtMinute, dtSecond);
            int effectiveOffset = timezoneOffsetForLocal(manualLocal);
            DateTime manualUtc = localToUtc(manualLocal, effectiveOffset);

            if (!rtcReady)
                rtcReady = rtc.begin();
            if (rtcReady)
                rtc.adjust(manualUtc);
            else
                Serial.println("[RTC] Module not available; system clock updated only");

            setSystemTimeFromDateTime(manualUtc);
            updateTimezoneOffsetWithUtc(manualUtc);
        }
        else
        {
            DateTime utcNow;
            if (rtcReady)
            {
                utcNow = rtc.now();
                updateTimezoneOffsetWithUtc(utcNow);
            }
            else
            {
                DateTime localNow;
                if (getLocalDateTime(localNow))
                {
                    utcNow = localToUtc(localNow);
                    updateTimezoneOffsetWithUtc(utcNow);
                }
            }
        }
        getTimeFromRTC();

        bool formatChanged = (fmt24 != dtFmt24);
        fmt24 = dtFmt24;
        units.clock24h = (fmt24 == 1);
        hourlyTimeAnnouncementEnabled = (dtHourlyAnnounce > 0);
        hourlyAnnouncementSoundMode = constrain(dtHourlySoundMode, 0, static_cast<int>(wxv::audio::chimeCount()));
        dateFmt = dtDateFmt;
        String hostSelection;
        if (dtNtpPreset == NTP_PRESET_CUSTOM)
        {
            hostSelection = String(ntpServerBuf);
        }
        else
        {
            const char *presetHost = ntpPresetHost(dtNtpPreset);
            if (presetHost)
                hostSelection = String(presetHost);
        }
        setNtpServerFromHostString(hostSelection);
        dtNtpPreset = ntpServerPreset;
        strncpy(ntpServerBuf, ntpServerHost, sizeof(ntpServerBuf) - 1);
        ntpServerBuf[sizeof(ntpServerBuf) - 1] = '\0';

        saveDateTimeSettings();
        saveAllSettings();

        reset_Time_and_Date_Display = true;
        if (formatChanged)
        {
            dma_display->clearScreen();
            drawClockScreen();
            displayDate();
            displayWeatherData();
        }

        dateModal.hide();
    });

    dateModal.show();
}

void showUnitSettingsModal()
{
    if (currentMenuLevel != MENU_NONE)
        pushMenu(currentMenuLevel);
    currentMenuLevel = MENU_SYSUNITS;
    menuActive = true;

    unitTempSel = (units.temp == TempUnit::F) ? 1 : 0;
    unitPressSel = (units.press == PressUnit::INHG) ? 1 : 0;
    unitClockSel = units.clock24h ? 1 : 0;
    switch (units.wind)
    {
    case WindUnit::MPH:
        unitWindSel = 1;
        break;
    case WindUnit::KTS:
        unitWindSel = 2;
        break;
    case WindUnit::KPH:
        unitWindSel = 3;
        break;
    default:
        unitWindSel = 0;
        break;
    }
    unitPrecipSel = (units.precip == PrecipUnit::INCH) ? 1 : 0;
    switch (units.distance)
    {
    case DistanceUnit::M:
        unitDistanceSel = 0;
        break;
    case DistanceUnit::FEET:
        unitDistanceSel = 2;
        break;
    case DistanceUnit::MILE:
        unitDistanceSel = 3;
        break;
    default:
        unitDistanceSel = 1;
        break;
    }

    static const char *tempOpts[] = {"Celsius", "Fahrenheit"};
    static const char *pressOpts[] = {"hPa", "inHg"};
    static const char *clockOpts[] = {"12h", "24h"};
    static const char *windOpts[] = {"m/s", "mph", "knots", "km/h"};
    static const char *precipOpts[] = {"mm", "inches"};
    static const char *distanceOpts[] = {"m", "km", "feet", "mile"};

    String labels[] = {"Temperature", "Pressure", "Clock Format", "Wind Speed", "Precipitation", "Distance"};
    InfoFieldType types[] = {InfoChooser, InfoChooser, InfoChooser, InfoChooser, InfoChooser, InfoChooser};
    int *chooserRefs[] = {&unitTempSel, &unitPressSel, &unitClockSel, &unitWindSel, &unitPrecipSel, &unitDistanceSel};
    const char *const *chooserOpts[] = {tempOpts, pressOpts, clockOpts, windOpts, precipOpts, distanceOpts};
    int chooserCounts[] = {2, 2, 2, 4, 2, 4};

    unitSettingsModal.setLines(labels, types, 6);
    unitSettingsModal.setValueRefs(nullptr, 0, chooserRefs, 6, chooserOpts, chooserCounts);

    unitSettingsModal.setCallback([](bool /*accepted*/, int) {
        unitTempSel = constrain(unitTempSel, 0, 1);
        unitPressSel = constrain(unitPressSel, 0, 1);
        unitClockSel = constrain(unitClockSel, 0, 1);
        unitWindSel = constrain(unitWindSel, 0, 3);
        unitPrecipSel = constrain(unitPrecipSel, 0, 1);
        unitDistanceSel = constrain(unitDistanceSel, 0, 3);

        uint16_t prevSig = unitSignature();
        int prevFmt24 = fmt24;

        units.temp = (unitTempSel == 1) ? TempUnit::F : TempUnit::C;
        units.press = (unitPressSel == 1) ? PressUnit::INHG : PressUnit::HPA;
        fmt24 = (unitClockSel == 1) ? 1 : 0;
        units.clock24h = (fmt24 == 1);
        switch (unitWindSel)
        {
        case 1:
            units.wind = WindUnit::MPH;
            break;
        case 2:
            units.wind = WindUnit::KTS;
            break;
        case 3:
            units.wind = WindUnit::KPH;
            break;
        default:
            units.wind = WindUnit::MPS;
            break;
        }
        units.precip = (unitPrecipSel == 1) ? PrecipUnit::INCH : PrecipUnit::MM;
        switch (unitDistanceSel)
        {
        case 0:
            units.distance = DistanceUnit::M;
            break;
        case 2:
            units.distance = DistanceUnit::FEET;
            break;
        case 3:
            units.distance = DistanceUnit::MILE;
            break;
        default:
            units.distance = DistanceUnit::KM;
            break;
        }

        uint16_t newSig = unitSignature();

        applyUnitPreferences();
        saveUnits();
        saveDateTimeSettings();

        bool clockChanged = (prevFmt24 != fmt24);
        bool signatureChanged = (newSig != prevSig);

        if (signatureChanged)
        {
            displayWeatherData();
            requestScrollRebuild();
            serviceScrollRebuild();
            if (isDataSourceOwm())
            {
                fetchWeatherFromOWM();
            }
        }
        if (clockChanged)
        {
            reset_Time_and_Date_Display = true;
            displayClock();
            displayDate();
        }

        unitSettingsModal.hide();
        currentMenuLevel = MENU_SYSTEM;
    });

    unitSettingsModal.show();
}
