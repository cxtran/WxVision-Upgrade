#include <Arduino.h>

#include "menu.h"
#include "worldtime.h"
#include "datetimesettings.h"
#include "display.h"
#include "settings.h"
#include "notifications.h"
#include "input_manager.h"

static void showManageTzModal();
static void showAddWorldCityModal();
static void showCustomWorldCityModal();
static void queueWorldTimeModal(void (*fn)());
static void resetAddWorldCityDraft();
static void rebuildManageTzModalPage(int selectedLine = -1, bool showModal = false);
static int manageTzPage = 0;
static int manageTzRestoreSel = -1;
static int s_worldCityResolveModeTemp = 0;
static char s_worldCityCountryBuf[24] = "";
static char s_worldCityQueryBuf[40] = "";
static char s_worldCityResolvedBuf[96] = "";
static int s_selectedCustomWorldCityIdx = -1;
static int s_selectedCustomWorldCityLine = -1;

static void queueWorldTimeModal(void (*fn)())
{
    pendingModalFn = fn;
    pendingModalTime = millis() + 10;
}

static void resetAddWorldCityDraft()
{
    s_worldCityResolveModeTemp = constrain(s_worldCityResolveModeTemp, 0, 1);

    if (s_worldCityCountryBuf[0] == '\0' && deviceLocationCountry.length() > 0)
    {
        strncpy(s_worldCityCountryBuf, deviceLocationCountry.c_str(), sizeof(s_worldCityCountryBuf) - 1);
        s_worldCityCountryBuf[sizeof(s_worldCityCountryBuf) - 1] = '\0';
    }

    s_worldCityResolvedBuf[0] = '\0';
}

static void closeAddWorldCityModalToWorldTime(void (*nextFn)())
{
    addWorldCityModal.hide();
    queueWorldTimeModal(nextFn);
}

static void rebuildManageTzModalPage(int selectedLine, bool showModal)
{
    loadWorldTimeSettings();

    const int rowsPerPage = InfoModal::MAX_LINES - 1;
    const int tzCount = static_cast<int>(timezoneCount());
    const int customCount = static_cast<int>(worldTimeCustomCityCount());
    const int totalEntries = tzCount + customCount;
    int totalPages = (totalEntries + rowsPerPage - 1) / rowsPerPage;
    if (totalPages < 1)
        totalPages = 1;
    manageTzPage = constrain(manageTzPage, 0, totalPages - 1);

    const int start = manageTzPage * rowsPerPage;
    int end = start + rowsPerPage;
    if (end > totalEntries)
        end = totalEntries;

    String lines[InfoModal::MAX_LINES];
    InfoFieldType types[InfoModal::MAX_LINES];
    int lineCount = 0;

    lines[lineCount] = "Page " + String(manageTzPage + 1) + "/" + String(totalPages);
    types[lineCount++] = InfoLabel;

    for (int i = start; i < end && lineCount < InfoModal::MAX_LINES; ++i)
    {
        bool selected = false;
        String label;
        if (i < tzCount)
        {
            selected = worldTimeIsSelected(i);
            label = String(timezoneLabelAt(static_cast<size_t>(i)));
        }
        else
        {
            WorldTimeCustomCity city;
            const int customIdx = i - tzCount;
            if (worldTimeGetCustomCity(static_cast<size_t>(customIdx), city))
            {
                selected = city.enabled;
                label = String("Custom: ") + city.name;
            }
            else
            {
                label = "Custom";
            }
        }
        lines[lineCount] = String(selected ? "[x] " : "[ ] ") + label;
        types[lineCount++] = InfoLabel;
    }

    manageTzModal.setLines(lines, types, lineCount);
    manageTzModal.setShowForwardArrow(false);
    manageTzModal.setForwardArrowOnlyIndex(-1);
    manageTzModal.setKeepOpenOnSelect(true);

    int resolvedSel = selectedLine;
    if (resolvedSel < 0)
        resolvedSel = manageTzRestoreSel;
    if (resolvedSel < 0)
        resolvedSel = 0;
    if (resolvedSel >= lineCount)
        resolvedSel = lineCount - 1;

    if (showModal)
        manageTzModal.show();
    manageTzModal.setSelIndex(resolvedSel);
    manageTzModal.redraw();
    manageTzRestoreSel = -1;
}

void showWorldTimeModal()
{
    if (currentMenuLevel != MENU_NONE)
    {
        pushMenu(currentMenuLevel);
    }
    currentMenuLevel = MENU_WORLDTIME;
    menuActive = true;

    loadWorldTimeSettings();
    static int worldAutoCycleTemp = 0;
    worldAutoCycleTemp = worldTimeAutoCycleEnabled() ? 1 : 0;

    String lines[3];
    InfoFieldType types[3];

    lines[0] = "Manage TZ";
    types[0] = InfoLabel;
    lines[1] = "Add City";
    types[1] = InfoLabel;
    lines[2] = "Auto Cycle";
    types[2] = InfoChooser;

    int *chooserRefs[] = {&worldAutoCycleTemp};
    static const char *autoCycleOpts[] = {"Off", "On"};
    const char *const *chooserOpts[] = {autoCycleOpts};
    int chooserCounts[] = {2};

    worldTimeModal.setLines(lines, types, 3);
    worldTimeModal.setValueRefs(nullptr, 0, chooserRefs, 1, chooserOpts, chooserCounts, nullptr, 0, nullptr);
    worldTimeModal.setShowForwardArrow(true);
    worldTimeModal.setForwardArrowOnlyIndex(-1);
    worldTimeModal.setKeepOpenOnSelect(false);
    worldTimeModal.setCallback([](bool accepted, int) {
        if (!accepted)
        {
            worldTimeModal.hide();
            currentMenuLevel = MENU_MAIN;
            showMainMenuModal();
            return;
        }

        int sel = worldTimeModal.getSelIndex();
        if (sel == 0)
        {
            worldTimeModal.hide();
            guardNextMenuOk();
            showManageTzModal();
            return;
        }
        if (sel == 1)
        {
            worldTimeModal.hide();
            guardNextMenuOk();
            queueWorldTimeModal(showAddWorldCityModal);
            return;
        }
        if (sel == 2)
        {
            worldTimeSetAutoCycleEnabled(worldAutoCycleTemp > 0);
            saveWorldTimeSettings();
            queueWorldTimeModal(showWorldTimeModal);
            return;
        }

        queueWorldTimeModal(showWorldTimeModal);
    });
    worldTimeModal.show();
}

static void showAddWorldCityModal()
{
    currentMenuLevel = MENU_WORLDTIME;
    menuActive = true;
    suppressResetButtonFor(1000UL);

    static const char *resolveModeOpts[] = {"City", "ZIP"};
    resetAddWorldCityDraft();

    String lines[4];
    InfoFieldType types[4];
    lines[0] = "Resolve As";
    types[0] = InfoChooser;
    lines[1] = "Country";
    types[1] = InfoText;
    lines[2] = "City / ZIP";
    types[2] = InfoText;
    lines[3] = "Resolve & Add";
    types[3] = InfoButton;

    int *chooserRefs[] = {&s_worldCityResolveModeTemp};
    const char *const *chooserOpts[] = {resolveModeOpts};
    int chooserCounts[] = {2};
    char *textRefs[] = {s_worldCityCountryBuf, s_worldCityQueryBuf};
    int textSizes[] = {static_cast<int>(sizeof(s_worldCityCountryBuf)),
                       static_cast<int>(sizeof(s_worldCityQueryBuf))};
    const int resolveLineIdx = 3;

    addWorldCityModal.setLines(lines, types, 4);
    addWorldCityModal.setValueRefs(nullptr, 0, chooserRefs, 1, chooserOpts, chooserCounts, textRefs, 2, textSizes);
    addWorldCityModal.setKeepOpenOnSelect(true);
    addWorldCityModal.setCallback([](bool accepted, int btnIdx) {
        const int selectedLine = addWorldCityModal.getSelIndex();
        if (!accepted)
        {
            addWorldCityModal.hide();
            queueWorldTimeModal(showWorldTimeModal);
            return;
        }

        if (btnIdx != 3 && selectedLine != 3)
        {
            return;
        }

        String country = String(s_worldCityCountryBuf);
        String query = String(s_worldCityQueryBuf);
        country.trim();
        query.trim();

        float lat = NAN;
        float lon = NAN;
        String resolvedName;
        int tzIndex = -1;
        const DeviceLocationMode mode =
            (s_worldCityResolveModeTemp == 0) ? DEVICE_LOCATION_MODE_CITY : DEVICE_LOCATION_MODE_ZIP;
        const bool ok = resolveWorldTimeLocation(mode,
                                                 country,
                                                 (mode == DEVICE_LOCATION_MODE_CITY) ? query : "",
                                                 (mode == DEVICE_LOCATION_MODE_ZIP) ? query : "",
                                                 lat,
                                                 lon,
                                                 resolvedName,
                                                 tzIndex);
        if (!ok)
        {
            wxv::notify::showNotification(wxv::notify::NotifyId::SaveFail, myRED, myWHITE, "LOC FAIL");
            return;
        }

        strncpy(s_worldCityResolvedBuf, resolvedName.c_str(), sizeof(s_worldCityResolvedBuf));
        s_worldCityResolvedBuf[sizeof(s_worldCityResolvedBuf) - 1] = '\0';

        WorldTimeCustomCity city{};
        city.name = resolvedName;
        city.lat = lat;
        city.lon = lon;
        city.tzIndex = tzIndex;
        city.enabled = true;
        if (!worldTimeAddCustomCity(city))
        {
            wxv::notify::showNotification(wxv::notify::NotifyId::SaveFail, myRED, myWHITE, "ADD FAIL");
            return;
        }

        saveWorldTimeSettings();
        wxv::notify::showNotification(wxv::notify::NotifyId::SaveOk, myGREEN);
        closeAddWorldCityModalToWorldTime(showManageTzModal);
    });
    addWorldCityModal.show();
}

static void showCustomWorldCityModal()
{
    currentMenuLevel = MENU_WORLDTIME;
    menuActive = true;
    suppressResetButtonFor(1000UL);

    WorldTimeCustomCity city;
    if (!worldTimeGetCustomCity(static_cast<size_t>(s_selectedCustomWorldCityIdx), city))
    {
        rebuildManageTzModalPage(s_selectedCustomWorldCityLine, true);
        return;
    }

    const bool enabled = city.enabled;
    String lines[2];
    InfoFieldType types[2];
    lines[0] = enabled ? "Disable City" : "Enable City";
    types[0] = InfoButton;
    lines[1] = "Delete City";
    types[1] = InfoButton;

    customWorldCityModal.setLines(lines, types, 2);
    customWorldCityModal.setValueRefs(nullptr, 0, nullptr, 0, nullptr, nullptr, nullptr, 0, nullptr);
    customWorldCityModal.setShowForwardArrow(true);
    customWorldCityModal.setKeepOpenOnSelect(false);
    customWorldCityModal.setCallback([enabled](bool accepted, int) {
        if (!accepted)
        {
            customWorldCityModal.hide();
            rebuildManageTzModalPage(s_selectedCustomWorldCityLine, true);
            return;
        }

        const int action = customWorldCityModal.getSelIndex();
        bool changed = false;
        if (action == 0)
        {
            changed = worldTimeSetCustomCityEnabled(static_cast<size_t>(s_selectedCustomWorldCityIdx), !enabled);
        }
        else if (action == 1)
        {
            changed = worldTimeRemoveCustomCityAt(static_cast<size_t>(s_selectedCustomWorldCityIdx));
        }

        customWorldCityModal.hide();
        if (changed)
        {
            saveWorldTimeSettings();
            wxv::notify::showNotification(wxv::notify::NotifyId::SaveOk, myGREEN);
        }
        else
        {
            wxv::notify::showNotification(wxv::notify::NotifyId::SaveFail, myRED, myWHITE, "SAVE FAIL");
        }

        if (action == 1 && s_selectedCustomWorldCityLine > 1)
            --s_selectedCustomWorldCityLine;
        rebuildManageTzModalPage(s_selectedCustomWorldCityLine, true);
    });
    customWorldCityModal.show();
}

static void showManageTzModal()
{
    currentMenuLevel = MENU_WORLDTIME;
    menuActive = true;
    manageTzModal.setCallback([](bool accepted, int) {
        if (!accepted)
        {
            queueWorldTimeModal(showWorldTimeModal);
            return;
        }

        int sel = manageTzModal.getSelIndex();
        if (sel == 0)
        {
            const int rowsPerPage = InfoModal::MAX_LINES - 1;
            const int tzCountNow = static_cast<int>(timezoneCount());
            const int customCountNow = static_cast<int>(worldTimeCustomCityCount());
            const int totalEntriesNow = tzCountNow + customCountNow;
            int totalPagesNow = (totalEntriesNow + rowsPerPage - 1) / rowsPerPage;
            if (totalPagesNow < 1)
                totalPagesNow = 1;

            manageTzPage = (manageTzPage + 1) % totalPagesNow;
            rebuildManageTzModalPage(0, false);
            return;
        }

        const int rowsPerPage = InfoModal::MAX_LINES - 1;
        const int start = manageTzPage * rowsPerPage;
        const int entryIndex = start + (sel - 1);
        const int tzCountNow = static_cast<int>(timezoneCount());
        bool changed = false;
        if (entryIndex >= 0 && entryIndex < tzCountNow)
        {
            changed = worldTimeToggleTimezone(entryIndex);
        }
        else
        {
            const int customIdx = entryIndex - tzCountNow;
            WorldTimeCustomCity city;
            if (worldTimeGetCustomCity(static_cast<size_t>(customIdx), city))
            {
                s_selectedCustomWorldCityIdx = customIdx;
                s_selectedCustomWorldCityLine = sel;
                manageTzModal.hide();
                guardNextMenuOk();
                showCustomWorldCityModal();
                return;
            }
        }
        if (changed)
        {
            saveWorldTimeSettings();
            rebuildManageTzModalPage(sel, false);
            return;
        }
        manageTzModal.redraw();
    });
    rebuildManageTzModalPage(-1, true);
}
