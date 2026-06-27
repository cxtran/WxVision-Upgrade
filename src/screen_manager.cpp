#include "screen_manager.h"

#include <cstring>
#include <WiFi.h>
#include <WiFiUdp.h>
#include "display.h"
#include "graph.h"
#include "menu.h"
#include "settings.h"
#include "sensors.h"
#include "tempest.h"
#include "worldtime.h"
#include "env_quality.h"
#include "WorldClockScreen.h"
#include "system.h"
#include "weather_provider.h"
#include "noaa.h"
#include "display_runtime.h"
#include "display_astronomy.h"
#include "display_sky_facts.h"
#include "forecast_summary.h"
#include "audio_announcer.h"

extern ScreenMode currentScreen;
extern InfoScreen udpScreen;
extern InfoScreen lightningScreen;
extern InfoScreen forecastScreen;
extern InfoScreen indoorEnvScreen;
extern InfoScreen indoorAirScreen;
extern InfoScreen indoorStatusScreen;
extern InfoScreen envQualityScreen;
extern InfoScreen currentCondScreen;
extern InfoScreen hourlyScreen;
extern bool inKeyboardMode;
extern bool wifiSelecting;
extern bool udpListening;
extern int localPort;
extern WiFiUDP udp;

void hideAllInfoScreens();

namespace
{
struct TemporaryHeadingAlert
{
    char text[40];
    char subtitle[40];
    uint16_t durationMs;
    uint32_t signature;
};

unsigned long s_lastAutoRotateMillis = 0;
unsigned long s_lastScreenInteractionMillis = 0;
bool s_sectionHeadingActive = false;
bool s_sectionHeadingRendered = false;
unsigned long s_sectionHeadingStartMs = 0;
uint16_t s_sectionHeadingDurationMs = 4000;
ScreenMode s_sectionHeadingTarget = SCREEN_CLOCK;
const char *s_sectionHeadingTitle = nullptr;
const char *s_sectionHeadingSubtitle = nullptr;

static constexpr uint8_t kTemporaryAlertQueueCapacity = 4;
TemporaryHeadingAlert s_temporaryAlertQueue[kTemporaryAlertQueueCapacity] = {};
uint8_t s_temporaryAlertHead = 0;
uint8_t s_temporaryAlertCount = 0;
bool s_temporaryAlertActive = false;
bool s_temporaryAlertRendered = false;
unsigned long s_temporaryAlertStartMs = 0;
uint16_t s_temporaryAlertDurationMs = 0;
char s_temporaryAlertText[40] = {0};
char s_temporaryAlertSubtitle[40] = {0};
uint32_t s_temporaryAlertSignature = 0;

bool isRotationBlocked();
bool isTemporaryAlertBlocked();
void handleReturnToDefault(unsigned long now);
ScreenMode configuredDefaultScreenInternal();
ScreenMode nextAutoAllowedScreen(ScreenMode start, int direction);
void queueForecastSummaryPopup();
bool isEnvironmentalAlertSignature(uint32_t signature)
{
    switch (signature)
    {
    case 0x53454E01UL: // Sensor Failure
    case 0x434F3201UL: // CO2 Too High
    case 0x54454D01UL: // Temperature Too High
    case 0x48554D01UL: // Humidity Warning
        return true;
    default:
        return false;
    }
}

bool playTemporaryAlertAudio(const TemporaryHeadingAlert &alert)
{
    if (isEnvironmentalAlertSignature(alert.signature))
    {
        return wxv::announce::speakInternalAlerts();
    }
    return false;
}

bool isAlertDuplicate(const char *text, uint32_t signature)
{
    if (s_temporaryAlertActive)
    {
        if (signature != 0 && s_temporaryAlertSignature == signature)
            return true;
        if (signature == 0 && strncmp(s_temporaryAlertText, text, sizeof(s_temporaryAlertText)) == 0)
            return true;
    }

    for (uint8_t i = 0; i < s_temporaryAlertCount; ++i)
    {
        const uint8_t idx = static_cast<uint8_t>((s_temporaryAlertHead + i) % kTemporaryAlertQueueCapacity);
        const TemporaryHeadingAlert &queued = s_temporaryAlertQueue[idx];
        if (signature != 0 && queued.signature == signature)
            return true;
        if (signature == 0 && strncmp(queued.text, text, sizeof(queued.text)) == 0)
            return true;
    }
    return false;
}

void queueForecastSummaryPopup()
{
    const ForecastSummaryMessage &msg = currentForecastSummaryMessage();
    if (!msg.available)
        return;

    String title = msg.line1;
    title.trim();
    String subtitle = msg.line2;
    subtitle.trim();

    if (title.length() == 0)
        title = "FORECAST";

    const int maxHeadingWidth = PANEL_RES_X - 8;
    if (subtitle.length() > 0 && getTextWidth(subtitle.c_str()) > maxHeadingWidth)
    {
        if (title.length() > 0)
            title += " ";
        title += subtitle;
        subtitle = "";
    }

    const uint16_t popupMs = static_cast<uint16_t>(max<unsigned long>(10000UL, static_cast<unsigned long>(msg.displayDurationMs)));
    queueTemporaryAlertHeading(title.c_str(),
                               popupMs,
                               msg.signature,
                               subtitle.length() ? subtitle.c_str() : nullptr);
    acknowledgeForecastSummaryAutoPresent();
}

void activateTemporaryAlert(const TemporaryHeadingAlert &alert, unsigned long now)
{
    s_temporaryAlertActive = true;
    s_temporaryAlertRendered = false;
    s_temporaryAlertStartMs = now;
    s_temporaryAlertDurationMs = alert.durationMs;
    s_temporaryAlertSignature = alert.signature;
    strncpy(s_temporaryAlertText, alert.text, sizeof(s_temporaryAlertText) - 1);
    s_temporaryAlertText[sizeof(s_temporaryAlertText) - 1] = '\0';
    strncpy(s_temporaryAlertSubtitle, alert.subtitle, sizeof(s_temporaryAlertSubtitle) - 1);
    s_temporaryAlertSubtitle[sizeof(s_temporaryAlertSubtitle) - 1] = '\0';

    if (!isScreenOff() && !isTemporaryAlertBlocked())
    {
        showSectionHeading(s_temporaryAlertText,
                           s_temporaryAlertSubtitle[0] ? s_temporaryAlertSubtitle : nullptr,
                           s_temporaryAlertDurationMs);
        s_temporaryAlertRendered = true;
    }

    maybePlayForecastSummaryAudioForSignature(alert.signature);
    if (!playTemporaryAlertAudio(alert))
    {
        wxv::announce::playUiSound("select");
    }
}

bool beginNextTemporaryAlert(unsigned long now)
{
    if (s_temporaryAlertActive || s_sectionHeadingActive || s_temporaryAlertCount == 0 || isTemporaryAlertBlocked())
        return false;

    // Alerts are displayed one at a time and deferred until section-heading
    // navigation finishes so normal rotation flow stays predictable.
    const TemporaryHeadingAlert alert = s_temporaryAlertQueue[s_temporaryAlertHead];
    s_temporaryAlertHead = static_cast<uint8_t>((s_temporaryAlertHead + 1) % kTemporaryAlertQueueCapacity);
    s_temporaryAlertCount--;
    activateTemporaryAlert(alert, now);
    return true;
}

bool isRotationBlocked()
{
    return inKeyboardMode ||
           menuActive ||
           wifiSelecting ||
           sysInfoModal.isActive() ||
           wifiInfoModal.isActive() ||
           dateModal.isActive() ||
           mainMenuModal.isActive() ||
           deviceModal.isActive() ||
           wifiSettingsModal.isActive() ||
           displayModal.isActive() ||
           soundModal.isActive() ||
           mqttModal.isActive() ||
           weatherModal.isActive() ||
           tempestModal.isActive() ||
           calibrationModal.isActive() ||
           systemModal.isActive() ||
           locationModal.isActive() ||
           worldTimeModal.isActive() ||
           manageTzModal.isActive() ||
           scenePreviewModal.isActive() ||
           currentScreen == SCREEN_MP3_PLAYER ||
           currentScreen == SCREEN_MP3_BROWSER ||
           isWeatherScenePreviewActive();
}

bool isTemporaryAlertBlocked()
{
    return inKeyboardMode ||
           wifiSelecting ||
           setupPromptModal.isActive() ||
           sysInfoModal.isActive() ||
           wifiInfoModal.isActive() ||
           dateModal.isActive() ||
           mainMenuModal.isActive() ||
           deviceModal.isActive() ||
           wifiSettingsModal.isActive() ||
           displayModal.isActive() ||
           soundModal.isActive() ||
           alarmModal.isActive() ||
           mqttModal.isActive() ||
           weatherModal.isActive() ||
           tempestModal.isActive() ||
           calibrationModal.isActive() ||
           noaaModal.isActive() ||
           systemModal.isActive() ||
           locationModal.isActive() ||
           worldTimeModal.isActive() ||
           manageTzModal.isActive() ||
           scenePreviewModal.isActive() ||
           isWeatherScenePreviewActive();
}

bool headingForScreen(ScreenMode mode, const char *&title, const char *&subtitle)
{
    title = nullptr;
    subtitle = nullptr;
    switch (mode)
    {
    case SCREEN_CLOCK:
        title = "Local Time";
        subtitle = "Clock";
        return true;
    case SCREEN_OWM:
        title = "Local Time";
        subtitle = "Weather";
        return true;
    case SCREEN_UDP_DATA:
        title = "Outdoor Conditions";
        subtitle = "Tempest";
        return true;
    case SCREEN_LIGHTNING:
        title = "Lightning";
        subtitle = "Tempest";
        return true;
    case SCREEN_UDP_FORECAST:
        title = "10-Day Forecast";
        subtitle = nullptr;
        return true;
    case SCREEN_HOURLY:
        title = "24-Hour Forecast";
        subtitle = nullptr;
        return true;
    case SCREEN_CURRENT:
        title = "Outdoor Conditions";
        subtitle = nullptr;
        return true;
    case SCREEN_WIND_DIR:
        title = "Wind & Gusts";
        subtitle = nullptr;
        return true;
    case SCREEN_ENV_INDEX:
        title = "Indoor Air Quality";
        subtitle = nullptr;
        return true;
    case SCREEN_TEMP_HISTORY:
    case SCREEN_HUM_HISTORY:
    case SCREEN_CO2_HISTORY:
    case SCREEN_BARO_HISTORY:
        title = "Indoor Charts";
        subtitle = "Last 24-HR";
        return true;
    case SCREEN_PREDICT:
#if WXV_ENABLE_NEXT24H_PREDICTION
        title = "Next 24-HR";
        subtitle = "Prediction";
        return true;
#else
        return false;
#endif
    case SCREEN_NOAA_ALERT:
        title = "NOAA Alerts";
        subtitle = nullptr;
        return true;
    case SCREEN_FORECAST_SUMMARY:
        title = "Forecast Summary";
        subtitle = nullptr;
        return true;
    case SCREEN_CONDITION_SCENE:
        title = "Weather Scene";
        subtitle = nullptr;
        return true;
    case SCREEN_WORLD_CLOCK:
        title = "World Time";
        subtitle = nullptr;
        return true;
    case SCREEN_MP3_PLAYER:
    case SCREEN_MP3_BROWSER:
        return false;
    case SCREEN_ASTRONOMY:
#if WXV_ENABLE_ASTRONOMY
        title = "Astronomy";
        subtitle = "Sun & Moon";
        return true;
#else
        return false;
#endif
    case SCREEN_SKY_BRIEF:
#if WXV_ENABLE_SKY_BRIEF
        title = "Sky Brief";
        subtitle = "Summary";
        return true;
#else
        return false;
#endif
#if WXV_ENABLE_LUNAR_CALENDAR && WXV_ENABLE_LUNAR_LUCK
    case SCREEN_LUNAR_LUCK:
        title = "Lunar Calendar";
        subtitle = "Luck";
        return true;
#endif
    default:
        return false;
    }
}

ScreenMode nextAutoAllowedScreen(ScreenMode start, int direction)
{
    if (direction == 0)
        direction = 1;

    int startIdx = -1;
    for (int i = 0; i < NUM_INFOSCREENS; ++i)
    {
        if (InfoScreenModes[i] == start)
        {
            startIdx = i;
            break;
        }
    }
    if (startIdx < 0)
        startIdx = 0;

    int idx = startIdx;
    for (int steps = 0; steps < NUM_INFOSCREENS; ++steps)
    {
        idx = (idx + direction + NUM_INFOSCREENS) % NUM_INFOSCREENS;
        ScreenMode candidate = InfoScreenModes[idx];
        if (candidate == SCREEN_FORECAST_SUMMARY && !forecastSummaryShouldAutoPresent())
            continue;
        if (screenIsAllowed(candidate))
            return candidate;
    }
    return SCREEN_CLOCK;
}

void enterScreen(ScreenMode mode)
{
    currentScreen = mode;
    switch (currentScreen)
    {
    case SCREEN_CLOCK:
        drawClockScreen();
        break;
    case SCREEN_WORLD_CLOCK:
        drawWorldClockScreen();
        break;
    case SCREEN_MP3_PLAYER:
        drawSdMp3PlayerScreen();
        break;
    case SCREEN_MP3_BROWSER:
        drawSdMp3BrowserScreen();
        break;
    case SCREEN_ASTRONOMY:
#if WXV_ENABLE_ASTRONOMY
        resetAstronomyScreenState();
        drawAstronomyScreen();
#endif
        break;
    case SCREEN_SKY_BRIEF:
#if WXV_ENABLE_SKY_BRIEF
        resetSkyBriefScreenState();
        drawSkyBriefScreen();
#endif
        break;
    case SCREEN_UDP_DATA:
        showUdpScreen();
        break;
    case SCREEN_LIGHTNING:
        showLightningScreen();
        break;
    case SCREEN_UDP_FORECAST:
        showForecastScreen();
        break;
    case SCREEN_WIND_DIR:
        showWindDirectionScreen();
        break;
    case SCREEN_ENV_INDEX:
        resetIndoorAirSectionPage();
        refreshIndoorAirSectionScreen();
        break;
    case SCREEN_INDOOR_ENV:
        currentScreen = SCREEN_ENV_INDEX;
        setIndoorAirSectionPageForScreen(SCREEN_INDOOR_ENV);
        refreshIndoorAirSectionScreen();
        break;
    case SCREEN_INDOOR_AIR:
        currentScreen = SCREEN_ENV_INDEX;
        setIndoorAirSectionPageForScreen(SCREEN_INDOOR_AIR);
        refreshIndoorAirSectionScreen();
        break;
    case SCREEN_INDOOR_STATUS:
        currentScreen = SCREEN_ENV_INDEX;
        setIndoorAirSectionPageForScreen(SCREEN_INDOOR_STATUS);
        refreshIndoorAirSectionScreen();
        break;
    case SCREEN_TEMP_HISTORY:
    case SCREEN_HUM_HISTORY:
    case SCREEN_CO2_HISTORY:
    case SCREEN_BARO_HISTORY:
        set24HourSectionPageForScreen(currentScreen);
        currentScreen = SCREEN_TEMP_HISTORY;
        draw24HourSectionScreen();
        break;
    case SCREEN_PREDICT:
#if WXV_ENABLE_NEXT24H_PREDICTION
        resetPredictionRenderState();
        drawPredictionScreen();
#endif
        break;
#if WXV_ENABLE_LUNAR_CALENDAR && WXV_ENABLE_LUNAR_LUCK
    case SCREEN_LUNAR_LUCK:
        drawLunarLuckScreen();
        break;
#endif
    case SCREEN_CONDITION_SCENE:
        drawConditionSceneScreen();
        break;
    case SCREEN_CURRENT:
        showCurrentConditionsScreen();
        break;
    case SCREEN_HOURLY:
        showHourlyForecastScreen();
        break;
    case SCREEN_FORECAST_SUMMARY:
        beginForecastSummaryDisplay();
        drawForecastSummaryScreen();
        break;
    case SCREEN_NOAA_ALERT:
        refreshNoaaAlertsForScreenEntry();
        drawNoaaAlertsScreen();
        break;
    case SCREEN_OWM:
        drawOWMScreen();
        break;
    default:
        break;
    }
}

void beginScreenTransition(ScreenMode next, unsigned long now)
{
    if (currentScreen == SCREEN_NOAA_ALERT && next != SCREEN_NOAA_ALERT)
        resetNoaaAlertsScreenPager();
    if (currentScreen == SCREEN_FORECAST_SUMMARY && next != SCREEN_FORECAST_SUMMARY)
        finishForecastSummaryDisplay();

    hideAllInfoScreens();

    const char *title = nullptr;
    const char *subtitle = nullptr;
    const bool useHeading = (!isScreenOff()) && headingForScreen(next, title, subtitle);
    if (useHeading)
    {
        s_sectionHeadingActive = true;
        s_sectionHeadingRendered = false;
        s_sectionHeadingStartMs = now;
        s_sectionHeadingDurationMs = 4000;
        s_sectionHeadingTarget = next;
        s_sectionHeadingTitle = title;
        s_sectionHeadingSubtitle = subtitle;
        showSectionHeading(s_sectionHeadingTitle, s_sectionHeadingSubtitle, s_sectionHeadingDurationMs);
        s_sectionHeadingRendered = true;
        return;
    }

    enterScreen(next);
    playScreenRevealEffect(currentScreen);
    noteScreenRotation(now);
}

void renderScreenContents(ScreenMode mode)
{
    if (!screenIsAllowed(mode))
        return;

    switch (mode)
    {
    case SCREEN_OWM:
        drawOWMScreen();
        break;
    case SCREEN_UDP_DATA:
        udpScreen.tick();
        break;
    case SCREEN_LIGHTNING:
        lightningScreen.tick();
        break;
    case SCREEN_UDP_FORECAST:
        forecastScreen.tick();
        break;
    case SCREEN_WIND_DIR:
        showWindDirectionScreen();
        break;
    case SCREEN_ENV_INDEX:
        tickIndoorAirSectionScreen();
        break;
    case SCREEN_INDOOR_ENV:
        tickIndoorAirSectionScreen();
        break;
    case SCREEN_INDOOR_AIR:
        tickIndoorAirSectionScreen();
        break;
    case SCREEN_INDOOR_STATUS:
        tickIndoorAirSectionScreen();
        break;
    case SCREEN_TEMP_HISTORY:
    case SCREEN_HUM_HISTORY:
    case SCREEN_CO2_HISTORY:
    case SCREEN_BARO_HISTORY:
        set24HourSectionPageForScreen(mode);
        draw24HourSectionScreen();
        break;
    case SCREEN_PREDICT:
#if WXV_ENABLE_NEXT24H_PREDICTION
        drawPredictionScreen();
#endif
        break;
    case SCREEN_NOAA_ALERT:
        drawNoaaAlertsScreen();
        break;
    case SCREEN_FORECAST_SUMMARY:
        drawForecastSummaryScreen();
        break;
    case SCREEN_CONDITION_SCENE:
        drawConditionSceneScreen();
        break;
    case SCREEN_CURRENT:
        currentCondScreen.tick();
        break;
    case SCREEN_HOURLY:
        hourlyScreen.tick();
        break;
    case SCREEN_CLOCK:
        drawClockScreen();
        break;
    case SCREEN_WORLD_CLOCK:
        drawWorldClockScreen();
        break;
    case SCREEN_MP3_PLAYER:
        drawSdMp3PlayerScreen();
        break;
    case SCREEN_MP3_BROWSER:
        drawSdMp3BrowserScreen();
        break;
    case SCREEN_ASTRONOMY:
        drawAstronomyScreen();
        break;
    case SCREEN_SKY_BRIEF:
        drawSkyBriefScreen();
        break;
#if WXV_ENABLE_LUNAR_CALENDAR && WXV_ENABLE_LUNAR_LUCK
    case SCREEN_LUNAR_LUCK:
        drawLunarLuckScreen();
        break;
#endif
    default:
        break;
    }
}
} // namespace

void playScreenRevealEffect(ScreenMode mode)
{
    if (isScreenOff())
        return;
    if (!screenIsAllowed(mode))
        return;

    uint8_t original = currentPanelBrightness;
    if (original == 0)
    {
        original = map(brightness, 1, 100, 3, 255);
        if (original == 0)
            original = 30;
    }

    setPanelBrightness(original);
    renderScreenContents(mode);
}

void noteScreenRotation(unsigned long now)
{
    s_lastAutoRotateMillis = now;
    s_lastScreenInteractionMillis = now;
}

ScreenMode configuredDefaultScreen()
{
    return configuredDefaultScreenInternal();
}

void ensureCurrentScreenAllowed()
{
    if (s_sectionHeadingActive)
        s_sectionHeadingActive = false;
    ScreenMode allowed = enforceAllowedScreen(currentScreen);
    if (allowed != currentScreen)
    {
        hideAllInfoScreens();
        currentScreen = allowed;
        playScreenRevealEffect(currentScreen);
        noteScreenRotation(millis());
    }
}

void applyDataSourcePolicies(bool wifiConnected)
{
    static int lastSource = -1;
    static bool lastWifiConnected = false;
    static bool pendingCloudBootstrapFetch = true;
    static unsigned long earliestCloudBootstrapFetchMs = 0;
    static unsigned long sourceBootstrapRetryUntilMs = 0;
    static unsigned long lastSourceBootstrapRetryMs = 0;
    const unsigned long nowMs = millis();
    bool deferBootstrapFetchUntilNextPass = false;
    int previousSource = lastSource;
    const bool wantsUdpMulticast = wxv::provider::sourceUsesUdpMulticast(dataSource);

    if (wantsUdpMulticast)
    {
        if (!udpListening && wifiConnected)
        {
            if (udp.begin(localPort))
            {
                udpListening = true;
                Serial.printf("Listening for Tempest on UDP port %d\n", localPort);
            }
            else
            {
                udpListening = false;
                Serial.printf("Failed to bind UDP port %d\n", localPort);
            }
        }
    }
    else if (udpListening)
    {
        udp.stop();
        udpListening = false;
    }

    if (previousSource != dataSource)
    {
        const auto caps = wxv::provider::activeProvider().capabilities();
        wxv::provider::notifyProviderSourceChange(previousSource, dataSource);

        if (wifiConnected && caps.usesUdpMulticast)
        {
            // WeatherFlow switches are more memory- and timing-sensitive because
            // UDP, screen refresh, and a large cloud forecast fetch all start at once.
            // Give the source change a short settle window before the cloud fetch starts.
            pendingCloudBootstrapFetch = caps.usesCloudFetch;
            earliestCloudBootstrapFetchMs = nowMs + 3000UL;
            sourceBootstrapRetryUntilMs = nowMs + 20000UL;
            lastSourceBootstrapRetryMs = 0;
            deferBootstrapFetchUntilNextPass = pendingCloudBootstrapFetch;
        }
        else if (wifiConnected)
        {
            wxv::provider::fetchActiveProviderData(false);
            pendingCloudBootstrapFetch = false;
            earliestCloudBootstrapFetchMs = 0;
            sourceBootstrapRetryUntilMs = caps.usesCloudFetch ? (nowMs + 15000UL) : 0;
            lastSourceBootstrapRetryMs = nowMs;
        }
        else
        {
            pendingCloudBootstrapFetch = caps.usesCloudFetch;
            earliestCloudBootstrapFetchMs = 0;
            sourceBootstrapRetryUntilMs = 0;
            lastSourceBootstrapRetryMs = 0;
        }
        ensureCurrentScreenAllowed();

        if (udpScreen.isActive() || currentScreen == SCREEN_UDP_DATA)
            showUdpScreen();
        if (lightningScreen.isActive() || currentScreen == SCREEN_LIGHTNING)
            showLightningScreen();
        if (forecastScreen.isActive() || currentScreen == SCREEN_UDP_FORECAST)
            showForecastScreen();
        if (currentCondScreen.isActive() || currentScreen == SCREEN_CURRENT)
            showCurrentConditionsScreen();
        if (hourlyScreen.isActive() || currentScreen == SCREEN_HOURLY)
            showHourlyForecastScreen();

        // Force OWM-screen marquee regeneration when provider changes so
        // line 4 reflects the new active source immediately.
        requestScrollRebuild();
        if (currentScreen == SCREEN_OWM)
        {
            serviceScrollRebuild();
        }
        reset_Time_and_Date_Display = true;

        lastSource = dataSource;
    }

    // If source was selected while offline, or Wi-Fi just reconnected, force one
    // bootstrap fetch for cloud-based providers so first visible values appear.
    const bool wifiJustConnected = (wifiConnected && !lastWifiConnected);
    if (!deferBootstrapFetchUntilNextPass && wifiConnected && (pendingCloudBootstrapFetch || wifiJustConnected))
    {
        if (earliestCloudBootstrapFetchMs != 0 &&
            static_cast<int32_t>(nowMs - earliestCloudBootstrapFetchMs) < 0)
        {
            lastWifiConnected = wifiConnected;
            return;
        }

        const auto caps = wxv::provider::activeProvider().capabilities();
        if (caps.usesCloudFetch)
        {
            wxv::provider::fetchActiveProviderData(false);
            pendingCloudBootstrapFetch = false;
            earliestCloudBootstrapFetchMs = 0;
            lastSourceBootstrapRetryMs = nowMs;
        }
    }

    const bool bootstrapSettled = !pendingCloudBootstrapFetch && earliestCloudBootstrapFetchMs == 0;
    if (wifiConnected &&
        bootstrapSettled &&
        sourceBootstrapRetryUntilMs != 0 &&
        static_cast<int32_t>(nowMs - sourceBootstrapRetryUntilMs) < 0)
    {
        const auto caps = wxv::provider::activeProvider().capabilities();
        if (caps.usesCloudFetch &&
            (lastSourceBootstrapRetryMs == 0 || (nowMs - lastSourceBootstrapRetryMs) >= 5000UL))
        {
            wxv::provider::fetchActiveProviderData(false);
            lastSourceBootstrapRetryMs = nowMs;
        }
    }
    else if (sourceBootstrapRetryUntilMs != 0)
    {
        sourceBootstrapRetryUntilMs = 0;
        lastSourceBootstrapRetryMs = 0;
    }

    lastWifiConnected = wifiConnected;
}

void rotateScreen(int direction)
{
    currentScreen = enforceAllowedScreen(currentScreen);

    ScreenMode next = nextAllowedScreen(currentScreen, direction);
    if (!screenIsAllowed(next))
        next = enforceAllowedScreen(next);

    if (next == currentScreen)
    {
        wxv::announce::playUiSound("nav_error");
        playScreenRevealEffect(currentScreen);
        noteScreenRotation(millis());
        return;
    }

    if (next == SCREEN_MP3_PLAYER)
    {
        prepareSdMp3NavigationEntry();
    }

    wxv::announce::playUiSound(direction < 0 ? "left" : "right");
    beginScreenTransition(next, millis());
}

void transitionToScreen(ScreenMode target, int navigationDirection)
{
    ScreenMode next = enforceAllowedScreen(target);
    if (!screenIsAllowed(next))
        next = enforceAllowedScreen(next);

    if (next == currentScreen)
    {
        playScreenRevealEffect(currentScreen);
        noteScreenRotation(millis());
        return;
    }

    if (next == SCREEN_MP3_PLAYER)
    {
        prepareSdMp3NavigationEntry();
    }

    if (navigationDirection < 0)
        wxv::announce::playUiSound("left");
    else if (navigationDirection > 0)
        wxv::announce::playUiSound("right");

    beginScreenTransition(next, millis());
}

void handleAutoRotate(unsigned long now)
{
    if (s_sectionHeadingActive || s_temporaryAlertActive)
        return;

    if (forecastSummaryShouldAutoPresent())
    {
        if (!isScreenOff())
            queueForecastSummaryPopup();
        return;
    }

    if (autoRotate == 0)
    {
        s_lastAutoRotateMillis = now;
        return;
    }
    if (isRotationBlocked())
    {
        s_lastAutoRotateMillis = now;
        return;
    }
    unsigned long intervalMs = (autoRotateInterval > 0)
                                   ? static_cast<unsigned long>(autoRotateInterval) * 1000UL
                                   : 15000UL;
    if (now - s_lastAutoRotateMillis >= intervalMs)
    {
        ScreenMode next = nextAutoAllowedScreen(currentScreen, +1);
        transitionToScreen(next);
    }
}

void handleReturnToDefault(unsigned long now)
{
    if (returnToDefaultSec <= 0)
    {
        s_lastScreenInteractionMillis = now;
        return;
    }

    if (autoRotate != 0 || s_sectionHeadingActive || s_temporaryAlertActive)
    {
        s_lastScreenInteractionMillis = now;
        return;
    }

    if (isRotationBlocked() || isScreenOff())
    {
        s_lastScreenInteractionMillis = now;
        return;
    }

    ScreenMode defaultScreen = configuredDefaultScreenInternal();
    if (!screenIsAllowed(defaultScreen))
        defaultScreen = enforceAllowedScreen(defaultScreen);

    if (currentScreen == defaultScreen)
    {
        s_lastScreenInteractionMillis = now;
        return;
    }

    const unsigned long timeoutMs = static_cast<unsigned long>(returnToDefaultSec) * 1000UL;
    if (now - s_lastScreenInteractionMillis >= timeoutMs)
        transitionToScreen(defaultScreen);
}

bool serviceSectionHeading(unsigned long now)
{
    if (!s_sectionHeadingActive)
        return false;

    if (!s_sectionHeadingRendered)
    {
        showSectionHeading(s_sectionHeadingTitle, s_sectionHeadingSubtitle, s_sectionHeadingDurationMs);
        s_sectionHeadingRendered = true;
    }

    if (now - s_sectionHeadingStartMs >= static_cast<unsigned long>(s_sectionHeadingDurationMs))
    {
        s_sectionHeadingActive = false;
        enterScreen(s_sectionHeadingTarget);
        playScreenRevealEffect(currentScreen);
        noteScreenRotation(now);
    }
    return true;
}

void requestSectionHeadingRerender()
{
    if (s_sectionHeadingActive)
    {
        s_sectionHeadingRendered = false;
    }
    if (s_temporaryAlertActive)
    {
        s_temporaryAlertRendered = false;
    }
}

bool isSectionHeadingActive()
{
    return s_sectionHeadingActive;
}

void stepSectionHeading(int direction, unsigned long now)
{
    if (!s_sectionHeadingActive)
        return;

    if (direction == 0)
        direction = 1;

    ScreenMode base = s_sectionHeadingTarget;
    if (!screenIsAllowed(base))
        base = enforceAllowedScreen(base);

    ScreenMode next = nextAllowedScreen(base, (direction > 0) ? 1 : -1);
    if (!screenIsAllowed(next))
        next = enforceAllowedScreen(next);

    if (next == base)
    {
        wxv::announce::playUiSound("nav_error");
        // Keep heading visible but restart timer so interaction feels immediate.
        s_sectionHeadingStartMs = now;
        s_sectionHeadingRendered = false;
        return;
    }

    wxv::announce::playUiSound((direction < 0) ? "left" : "right");

    const char *title = nullptr;
    const char *subtitle = nullptr;
    const bool useHeading = (!isScreenOff()) && headingForScreen(next, title, subtitle);
    if (useHeading)
    {
        s_sectionHeadingTarget = next;
        s_sectionHeadingTitle = title;
        s_sectionHeadingSubtitle = subtitle;
        s_sectionHeadingStartMs = now;
        s_sectionHeadingRendered = false;
        s_sectionHeadingDurationMs = 4000;
        showSectionHeading(s_sectionHeadingTitle, s_sectionHeadingSubtitle, s_sectionHeadingDurationMs);
        s_sectionHeadingRendered = true;
        return;
    }

    s_sectionHeadingActive = false;
    enterScreen(next);
    playScreenRevealEffect(currentScreen);
    noteScreenRotation(now);
}

void skipSectionHeading(unsigned long now)
{
    if (!s_sectionHeadingActive)
        return;
    s_sectionHeadingActive = false;
    enterScreen(s_sectionHeadingTarget);
    playScreenRevealEffect(currentScreen);
    noteScreenRotation(now);
}

void queueTemporaryAlertHeading(const char *text, uint16_t durationMs, uint32_t signature, const char *subtitle)
{
    if (!text || !text[0])
        return;
    if (durationMs == 0)
        durationMs = 2000;
    if (isAlertDuplicate(text, signature))
        return;

    TemporaryHeadingAlert alert = {};
    strncpy(alert.text, text, sizeof(alert.text) - 1);
    alert.text[sizeof(alert.text) - 1] = '\0';
    if (subtitle && subtitle[0])
    {
        strncpy(alert.subtitle, subtitle, sizeof(alert.subtitle) - 1);
        alert.subtitle[sizeof(alert.subtitle) - 1] = '\0';
    }
    alert.durationMs = durationMs;
    alert.signature = signature;

    if (!s_temporaryAlertActive &&
        !s_sectionHeadingActive &&
        s_temporaryAlertCount == 0 &&
        !isTemporaryAlertBlocked())
    {
        activateTemporaryAlert(alert, millis());
        return;
    }

    if (s_temporaryAlertCount >= kTemporaryAlertQueueCapacity)
    {
        const uint8_t tail = static_cast<uint8_t>((s_temporaryAlertHead + s_temporaryAlertCount - 1) % kTemporaryAlertQueueCapacity);
        s_temporaryAlertQueue[tail] = alert;
        return;
    }

    const uint8_t insertIdx = static_cast<uint8_t>((s_temporaryAlertHead + s_temporaryAlertCount) % kTemporaryAlertQueueCapacity);
    s_temporaryAlertQueue[insertIdx] = alert;
    s_temporaryAlertCount++;
}

bool isTemporaryAlertActive()
{
    return s_temporaryAlertActive;
}

void skipTemporaryAlertHeading(unsigned long now)
{
    if (!s_temporaryAlertActive)
        return;

    s_temporaryAlertActive = false;
    s_temporaryAlertRendered = false;
    s_temporaryAlertText[0] = '\0';
    s_temporaryAlertSubtitle[0] = '\0';
    s_temporaryAlertSignature = 0;
    playScreenRevealEffect(currentScreen);
    noteScreenRotation(now);
}

bool serviceTemporaryAlertHeading(unsigned long now)
{
    bool activatedThisPass = false;
    if (!s_temporaryAlertActive)
    {
        if (!beginNextTemporaryAlert(now))
            return false;
        activatedThisPass = true;
    }

    if (!s_temporaryAlertRendered)
    {
        showSectionHeading(s_temporaryAlertText, s_temporaryAlertSubtitle[0] ? s_temporaryAlertSubtitle : nullptr, s_temporaryAlertDurationMs);
        s_temporaryAlertRendered = true;
    }

    if (activatedThisPass)
        return true;

    if (now >= s_temporaryAlertStartMs &&
        (now - s_temporaryAlertStartMs) >= static_cast<unsigned long>(s_temporaryAlertDurationMs))
    {
        s_temporaryAlertActive = false;
        s_temporaryAlertRendered = false;
        s_temporaryAlertText[0] = '\0';
        s_temporaryAlertSubtitle[0] = '\0';
        s_temporaryAlertSignature = 0;
        playScreenRevealEffect(currentScreen);
        noteScreenRotation(now);
        beginNextTemporaryAlert(now);
    }
    return true;
}

void refreshVisibleScreen()
{
    switch (currentScreen)
    {
    case SCREEN_CLOCK:
        drawClockScreen();
        break;
    case SCREEN_WORLD_CLOCK:
        drawWorldClockScreen();
        break;
    case SCREEN_ASTRONOMY:
#if WXV_ENABLE_ASTRONOMY
        drawAstronomyScreen();
#endif
        break;
    case SCREEN_SKY_BRIEF:
#if WXV_ENABLE_SKY_BRIEF
        drawSkyBriefScreen();
#endif
        break;
    case SCREEN_UDP_DATA:
        showUdpScreen();
        break;
    case SCREEN_LIGHTNING:
        showLightningScreen();
        break;
    case SCREEN_UDP_FORECAST:
        showForecastScreen();
        break;
    case SCREEN_WIND_DIR:
        showWindDirectionScreen();
        break;
    case SCREEN_ENV_INDEX:
        refreshIndoorAirSectionScreen();
        break;
    case SCREEN_INDOOR_ENV:
        currentScreen = SCREEN_ENV_INDEX;
        setIndoorAirSectionPageForScreen(SCREEN_INDOOR_ENV);
        refreshIndoorAirSectionScreen();
        break;
    case SCREEN_INDOOR_AIR:
        currentScreen = SCREEN_ENV_INDEX;
        setIndoorAirSectionPageForScreen(SCREEN_INDOOR_AIR);
        refreshIndoorAirSectionScreen();
        break;
    case SCREEN_INDOOR_STATUS:
        currentScreen = SCREEN_ENV_INDEX;
        setIndoorAirSectionPageForScreen(SCREEN_INDOOR_STATUS);
        refreshIndoorAirSectionScreen();
        break;
    case SCREEN_TEMP_HISTORY:
    case SCREEN_HUM_HISTORY:
    case SCREEN_CO2_HISTORY:
    case SCREEN_BARO_HISTORY:
        draw24HourSectionScreen();
        break;
    case SCREEN_PREDICT:
#if WXV_ENABLE_NEXT24H_PREDICTION
        resetPredictionRenderState();
        drawPredictionScreen();
#endif
        break;
#if WXV_ENABLE_LUNAR_CALENDAR && WXV_ENABLE_LUNAR_LUCK
    case SCREEN_LUNAR_LUCK:
        drawLunarLuckScreen();
        break;
#endif
    case SCREEN_CONDITION_SCENE:
        drawConditionSceneScreen();
        break;
    case SCREEN_CURRENT:
        showCurrentConditionsScreen();
        break;
    case SCREEN_HOURLY:
        showHourlyForecastScreen();
        break;
    case SCREEN_NOAA_ALERT:
        drawNoaaAlertsScreen();
        break;
    case SCREEN_FORECAST_SUMMARY:
        drawForecastSummaryScreen();
        break;
    case SCREEN_OWM:
        reset_Time_and_Date_Display = true;
        drawOWMScreen();
        break;
    default:
        break;
    }
}

namespace
{
ScreenMode configuredDefaultScreenInternal()
{
    return SCREEN_CLOCK;
}
} // namespace
