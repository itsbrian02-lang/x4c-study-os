#include "SettingsListActivity.h"

#include <GfxRenderer.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>

#include "MappedInputManager.h"
#include "SettingsActivity.h"
#include "SetDateTimeActivity.h"
#include "activities/ActivityManager.h"
#include "activities/X4cTheme.h"
#include "components/UITheme.h"
#include "components/UiAppHelpers.h"
#include "fontIds.h"
#include "util/X4cStorage.h"
#include <HalDisplay.h>
#include <HalPowerManager.h>

namespace fui = freeink::ui;

namespace {
constexpr int16_t ICON_SIZE = 32;
// Row icons, indexed by SettingsSection.
constexpr const freeink::Icon* SECTION_ICONS[SETTINGS_SECTION_COUNT] = {
    &icon_settings_32, &icon_smartphone_32, &icon_book_open_32, &icon_pointer_32, &icon_library_32, &icon_wifi_32,
};
// X4C OS v14.1 SYS // SYSTEM (12 items; device, files, highlights/notes/ratings):
// 01 File Transfer, 02 File Browser, 03 Display & Theme, 04 Reader, 05 Controls,
// 06 Sleep Art (12 Slots), 07 Clock, 08 Diagnostics, 09 User Manual,
// 10 Highlights, 11 Field Notes, 12 Ratings Log
constexpr const char* kSysLabels[SettingsListActivity::kSystemMenuCount] = {
    "File Transfer",        "File Browser", "Display & Theme", "Reader",      "Controls",
    "Sleep Art (12 Slots)", "Clock",        "Diagnostics",     "User Manual", "Highlights",
    "Field Notes",          "Ratings Log",
};
constexpr const char* kSysBadges[SettingsListActivity::kSystemMenuCount] = {
    "USB/WIFI", "SD CARD", nullptr, nullptr, nullptr, "12 SLOTS", nullptr, x4c::kVersionUpper,
    "EPUB",     "/SYNC",   "/NOTES", "LEDGER",
};
constexpr SettingsSection kSysSections[SettingsListActivity::kSystemMenuCount] = {
    SettingsSection::End,     SettingsSection::End, SettingsSection::Display, SettingsSection::Reader,
    SettingsSection::Controls, SettingsSection::End, SettingsSection::End,    SettingsSection::End,
    SettingsSection::End,     SettingsSection::End, SettingsSection::End,     SettingsSection::End,
};
}  // namespace

SettingsListActivity::SettingsListActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                           const SettingsSection openSection)
    : UiListActivity("SettingsList", renderer, mappedInput), pendingSection(openSection) {}

void SettingsListActivity::onEnter() {
  UiListActivity::onEnter();
  rebuildRows();
}

void SettingsListActivity::onExit() {
  UiListActivity::onExit();
  UITheme::getInstance().reload();  // Re-apply theme in case it was changed
}

void SettingsListActivity::loop() {
  if (pendingSection != SettingsSection::End) {
    const SettingsSection section = pendingSection;
    pendingSection = SettingsSection::End;
    openSection(section);
    return;
  }
  UiListActivity::loop();
}

// Rebuilds row labels; call when entering and after a section returns (the
// UI language may have changed).
void SettingsListActivity::rebuildRows() {
  for (size_t i = 0; i < SETTINGS_SECTION_COUNT; ++i) {
    auto& item = rowItems_[i];
    item.label = I18N.get(SETTINGS_SECTION_TITLES[i]);
    item.icon = fui::bitmapFromIcon(*SECTION_ICONS[i]);
    item.actionValue = static_cast<int16_t>(i);
  }
}

void SettingsListActivity::buildScreen(UiScreen& screen) {
  screen.setContentMarginFromScreen(fullWidthContentMargin());

  fui::ListProps props = makeListProps();
  props.items = rowItems_.data();
  props.count = static_cast<uint16_t>(rowItems_.size());
  props.action = ACTION_ROW;
  // Rows are as tall as a label plus a small second line, giving the icons air.
  const auto& theme = screen.theme();
  const int16_t textHeight = static_cast<int16_t>(screen.target().lineHeight(theme.bodyText.font) +
                                                  screen.target().lineHeight(theme.smallText.font));
  const int16_t paddingY = mappedInput.hasTouch() ? theme.listTouchRowPaddingY : theme.listRowPaddingY;
  props.rowHeight = static_cast<int16_t>(std::max<int16_t>(textHeight, ICON_SIZE) + 2 * paddingY);
  syncListViewport(screen, props);
  screen.list(props);
}

void SettingsListActivity::activateIndex(const int index) {
  // The target screen replaces this one; a lingering flash would gray an
  // unrelated element on return.
  app.clearTapFlash();
  if (index == 0) {
    activityManager.goToFileTransfer();
    return;
  }
  if (index == 1) {
    activityManager.goToFileBrowser();
    return;
  }
  if (index >= 2 && index <= 4) {
    openSection(kSysSections[index]);
    return;
  }
  if (index == 5) {
    activityManager.goToSleepManager(true);
    return;
  }
  if (index == 6) {
    activityManager.pushActivity(std::make_unique<SetDateTimeActivity>(renderer, mappedInput));
    return;
  }
  if (index == 7) {
    activityManager.goToDiagnostics(true);
    return;
  }
  if (index == 8) {
    activityManager.goToReader("/inkcards/docs/user_manual.epub");
    return;
  }
  if (index == 9) {
    activityManager.goToHighlights(true);
    return;
  }
  if (index == 10) {
    activityManager.goToFieldNotes(true);
    return;
  }
  if (index == 11) {
    activityManager.goToRatingsLog(true);
  }
}

void SettingsListActivity::openSection(const SettingsSection section) {
  for (int i = 2; i < kSystemMenuCount; ++i) {
    if (kSysSections[i] == section) {
      nav.selected = i;
      break;
    }
  }
  auto activity = makeUniqueNoThrow<SettingsActivity>(renderer, mappedInput, section);
  if (!activity) {
    LOG_ERR("SETTINGS", "OOM: SettingsActivity");
    return;
  }
  startActivityForResult(std::move(activity), [this](const ActivityResult&) {
    rebuildRows();
    // A theme change inside the section must restyle this screen too.
    resetUi();
    requestUpdate();
  });
}

void SettingsListActivity::onBackButton() { onGoHome(); }

void SettingsListActivity::drawChrome() {
  const x4c::Palette p = x4c::makePalette(x4c::loadActiveThemeId());
  const uint16_t battPct = powerManager.getBatteryPercentage();
  const bool showPct = SETTINGS.hideBatteryPercentage != CrossPointSettings::HIDE_BATTERY_PERCENTAGE::HIDE_ALWAYS;
  char pctBuf[8] = {};
  if (showPct) snprintf(pctBuf, sizeof(pctBuf), "%u%%", static_cast<unsigned>(battPct > 100u ? 100u : battPct));
  x4c::chrome::drawHeader(renderer, renderer.getScreenWidth(), "SYS // SYSTEM", nullptr, showPct ? pctBuf : nullptr,
                          true, battPct, p, UI_10_FONT_ID, SMALL_FONT_ID);
}

void SettingsListActivity::render(RenderLock&&) {
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  const x4c::Palette p = x4c::makePalette(x4c::loadActiveThemeId());
  display.setInverted(false);
  renderer.clearScreen(p.bgByte);
  drawChrome();
  const int rowH = 54;
  int y = x4c::kHeaderH + 8;
  for (int i = 0; i < kSystemMenuCount; ++i) {
    char idxBuf[4] = {static_cast<char>('0' + ((i + 1) / 10)), static_cast<char>('0' + ((i + 1) % 10)), '\0', '\0'};
    x4c::chrome::drawMenuRow(renderer, 0, y, screenW, rowH, idxBuf, kSysLabels[i], nullptr, kSysBadges[i],
                             nav.selected == i, p, UI_10_FONT_ID, SMALL_FONT_ID);
    y += rowH;
  }
  x4c::chrome::drawFooter(renderer, screenW, screenH, 52, "Back", "Select", "Up", "Down", p, SMALL_FONT_ID);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
