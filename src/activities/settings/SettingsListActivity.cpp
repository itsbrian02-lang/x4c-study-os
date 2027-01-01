#include "SettingsListActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>

#include "ClockSettingsActivity.h"
#include "MappedInputManager.h"
#include "SettingsActivity.h"
#include "SetDateTimeActivity.h"
#include <HalClock.h>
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
constexpr int kSystemRowH = 52;
// X4C OS SYS // SYSTEM (13 items; device, files, notes/ratings, more sections, demo mode):
// 01 File Transfer, 02 File Browser, 03 Display & Theme, 04 Reader, 05 Controls,
// 06 Sleep Art (12 Slots), 07 Clock, 08 Diagnostics, 09 User Manual,
// 10 Field Notes, 11 Ratings Log, 12 Device & Network, 13 Demo Mode
constexpr const char* kSysLabels[SettingsListActivity::kSystemMenuCount] = {
    "File Transfer",        "File Browser", "Display & Theme", "Reader",           "Controls",
    "Sleep Art (12 Slots)", "Clock",        "Diagnostics",     "User Manual",      "Field Notes",
    "Ratings Log",          "Device & Network", "Demo Mode",
};
constexpr const char* kSysBadges[SettingsListActivity::kSystemMenuCount] = {
    "USB/WIFI", "SD CARD", nullptr, nullptr, nullptr, "12 SLOTS", nullptr, x4c::kVersionUpper,
    "EPUB",     "/NOTES",  "LEDGER", "MORE", "OFF",
};
constexpr SettingsSection kSysSections[SettingsListActivity::kSystemMenuCount] = {
    SettingsSection::End,     SettingsSection::End, SettingsSection::Display, SettingsSection::Reader,
    SettingsSection::Controls, SettingsSection::End, SettingsSection::End,    SettingsSection::End,
    SettingsSection::End,     SettingsSection::End, SettingsSection::End,     SettingsSection::End,
    SettingsSection::End,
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
  for (int i = 0; i < kSystemMenuCount; ++i) {
    auto& item = rowItems_[static_cast<size_t>(i)];
    item.label = kSysLabels[i];
    item.value = (i == 12) ? (x4c::isDemoMode() ? "ON" : "OFF") : kSysBadges[i];
    item.actionValue = static_cast<int16_t>(i);
  }
}

void SettingsListActivity::buildScreen(UiScreen& screen) {
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(x4c::kHeaderH + 8), 0, 52, 0});

  fui::ListProps props = makeListProps();
  props.items = rowItems_.data();
  props.count = static_cast<uint16_t>(kSystemMenuCount);
  props.action = ACTION_ROW;
  props.rowHeight = static_cast<int16_t>(kSystemRowH);
  syncListViewport(screen, props);
  screen.list(props);
}

bool SettingsListActivity::handleCustomInput() {
  return morePopup.handleInput(mappedInput, [this] { requestUpdate(); });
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
    if (halClock.isAvailable()) {
      activityManager.pushActivity(std::make_unique<ClockSettingsActivity>(renderer, mappedInput));
    } else {
      activityManager.pushActivity(std::make_unique<SetDateTimeActivity>(renderer, mappedInput));
    }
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
    activityManager.goToFieldNotes(true);
    return;
  }
  if (index == 10) {
    activityManager.goToRatingsLog(true);
    return;
  }
  if (index == 11) {
    static constexpr const char* kMoreOptions[3] = {"General", "Library", "Network"};
    morePopup.show("Device & Network", kMoreOptions, 3, 0, [this](const int idx) {
      const SettingsSection target = (idx == 0)   ? SettingsSection::General
                                     : (idx == 1) ? SettingsSection::Library
                                                  : SettingsSection::Network;
      openSection(target);
    });
    requestUpdate();
    return;
  }
  if (index == 12) {
    (void)x4c::setDemoMode(!x4c::isDemoMode());
    rebuildRows();
    requestUpdate();
  }
}

void SettingsListActivity::openSection(const SettingsSection section) {
  if (section == SettingsSection::General || section == SettingsSection::Library ||
      section == SettingsSection::Network) {
    nav.selected = 11;
  } else {
    for (int i = 2; i < kSystemMenuCount; ++i) {
      if (kSysSections[i] == section) {
        nav.selected = i;
        break;
      }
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
  const x4c::Palette p = x4c::makePalette(x4c::cachedThemeId());
  const uint16_t battPct = powerManager.getBatteryPercentage();
  const bool showPct = SETTINGS.hideBatteryPercentage != CrossPointSettings::HIDE_BATTERY_PERCENTAGE::HIDE_ALWAYS;
  char pctBuf[8] = {};
  if (showPct) snprintf(pctBuf, sizeof(pctBuf), "%u%%", static_cast<unsigned>(battPct > 100u ? 100u : battPct));
  x4c::chrome::drawHeader(renderer, renderer.getScreenWidth(), "SYS // SYSTEM", nullptr, showPct ? pctBuf : nullptr,
                          true, battPct, p, UI_10_FONT_ID, SMALL_FONT_ID);
}

void SettingsListActivity::render(RenderLock&&) {
  if (morePopup.processRender(renderer, mappedInput, isNightInk())) return;
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  const x4c::Palette p = x4c::makePalette(x4c::cachedThemeId());
  display.setInverted(false);
  renderer.clearScreen(p.bgByte);
  drawChrome();
  constexpr int rowH = kSystemRowH;
  const int topY = x4c::kHeaderH + 8;
  const int availH = std::max(rowH, screenH - topY - 52);
  const int visRows = std::max(1, availH / rowH);
  const int maxStart = std::max(0, kSystemMenuCount - visRows);
  const int startIdx = std::max(0, std::min(nav.selected - visRows / 2, maxStart));
  int y = topY;
  for (int i = startIdx; i < kSystemMenuCount && i < startIdx + visRows; ++i) {
    char idxBuf[4] = {static_cast<char>('0' + ((i + 1) / 10)), static_cast<char>('0' + ((i + 1) % 10)), '\0', '\0'};
    const char* badge = (i == 12) ? (x4c::isDemoMode() ? "ON" : "OFF") : kSysBadges[i];
    x4c::chrome::drawMenuRow(renderer, 0, y, screenW, rowH, idxBuf, kSysLabels[i], nullptr, badge,
                             nav.selected == i, p, UI_10_FONT_ID, SMALL_FONT_ID);
    y += rowH;
  }
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_SELECT), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  x4c::chrome::drawFooter(renderer, screenW, screenH, 52, labels.btn1, labels.btn2, labels.btn3, labels.btn4, p,
                          SMALL_FONT_ID);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
