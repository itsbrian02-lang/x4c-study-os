#include "NetworkModeSelectionActivity.h"

#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalPowerManager.h>
#include <I18n.h>

#include <cstdio>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "OpdsServerStore.h"
#include "activities/X4cTheme.h"
#include "components/UiAppHelpers.h"
#include "fontIds.h"
#include "util/X4cStorage.h"

namespace fui = freeink::ui;

namespace {
struct ModeRow {
  NetworkMode mode;
  StrId label;
  StrId desc;
  UIIcon icon;
};

// v12.7: USB Drive #1 (primary workflow).
constexpr ModeRow MODE_ROWS[] = {
#if FREEINK_CAP_USB_MSC
    {NetworkMode::USB_DRIVE, StrId::STR_USB_DRIVE, StrId::STR_USB_DRIVE_DESC, UIIcon::Usb},
#endif
    {NetworkMode::JOIN_NETWORK, StrId::STR_JOIN_NETWORK, StrId::STR_JOIN_DESC, UIIcon::Wifi},
    {NetworkMode::CONNECT_CALIBRE, StrId::STR_CALIBRE_WIRELESS, StrId::STR_CALIBRE_DESC, UIIcon::Library},
    {NetworkMode::CREATE_HOTSPOT, StrId::STR_CREATE_HOTSPOT, StrId::STR_HOTSPOT_DESC, UIIcon::Hotspot},
    {NetworkMode::OPDS_BROWSER, StrId::STR_OPDS_BROWSER, StrId::STR_OPDS_DESC, UIIcon::Book},
};
static_assert(sizeof(MODE_ROWS) / sizeof(MODE_ROWS[0]) == NetworkModeSelectionActivity::MAX_ITEM_COUNT);
}  // namespace

NetworkModeSelectionActivity::NetworkModeSelectionActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiListActivity("NetworkModeSelection", renderer, mappedInput) {
  // Home shows OPDS in its Plugins slot while plugins are off and a server
  // exists on non-X4C builds; X4C always exposes OPDS Browser here.
#if defined(FREEINK_DEVICE_X4CLASSIC) && FREEINK_DEVICE_X4CLASSIC
  const bool opdsOnHome = false;
#else
  const bool opdsOnHome = !SETTINGS.pluginsEnabled && OPDS_STORE.hasServers();
#endif
  // Static for the screen's lifetime, so built once here rather than every
  // buildScreen() call.
  for (const ModeRow& row : MODE_ROWS) {
    if (row.mode == NetworkMode::OPDS_BROWSER && opdsOnHome) continue;
    fui::ListItem item;
    item.label = I18N.get(row.label);
    item.subtitle = I18N.get(row.desc);
    item.icon = listIconFor(row.icon, 32);  // subtitle rows carry the larger icon
    item.actionValue = static_cast<int16_t>(rowCount_);
    rowModes_[rowCount_] = row.mode;
    rowItems_[rowCount_++] = item;
  }
}

int NetworkModeSelectionActivity::listCount() const { return rowCount_; }

const char* NetworkModeSelectionActivity::headerTitle() const { return tr(STR_FILE_TRANSFER); }

void NetworkModeSelectionActivity::activateIndex(const int index) {
  // Selection leaves this screen; a lingering flash would gray an unrelated
  // element on the next render.
  app.clearTapFlash();
  nav.selected = index;

  onModeSelected(rowModes_[index]);
}

void NetworkModeSelectionActivity::buildScreen(UiScreen& screen) {
  screen.setContentMarginFromScreen(fullWidthContentMargin());

  // rowItems_ was built once in the constructor and is reused here on every
  // repaint.
  fui::ListProps props = makeListProps();
  props.items = rowItems_;
  props.count = static_cast<uint16_t>(rowCount_);
  props.action = ACTION_ROW;
  props.subtitleText = screen.theme().smallText;
  props.subtitleText.maxLines = 2;
  syncListViewport(screen, props);
  screen.list(props);
}

void NetworkModeSelectionActivity::onModeSelected(NetworkMode mode) {
  setResult(NetworkModeResult{mode});
  finish();
}

void NetworkModeSelectionActivity::drawChrome() {
  const x4c::Palette p = x4c::makePalette(x4c::cachedThemeId());
  const uint16_t battPct = powerManager.getBatteryPercentage();
  const bool showPct = SETTINGS.hideBatteryPercentage != CrossPointSettings::HIDE_BATTERY_PERCENTAGE::HIDE_ALWAYS;
  char pctBuf[8] = {};
  if (showPct) snprintf(pctBuf, sizeof(pctBuf), "%u%%", static_cast<unsigned>(battPct > 100u ? 100u : battPct));
  x4c::chrome::drawHeader(renderer, renderer.getScreenWidth(), "FILE // TRANSFER", nullptr, showPct ? pctBuf : nullptr,
                          true, battPct, p, UI_10_FONT_ID, SMALL_FONT_ID);
}

void NetworkModeSelectionActivity::render(RenderLock&&) {
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  const x4c::Palette p = x4c::makePalette(x4c::cachedThemeId());
  display.setInverted(false);
  renderer.clearScreen(p.bgByte);
  drawChrome();
  const int rowH = 74;
  const int topY = x4c::kHeaderH + 10;
  const int availH = std::max(rowH, screenH - topY - 52);
  const int visRows = std::max(1, availH / rowH);
  const int maxStart = std::max(0, rowCount_ - visRows);
  const int startIdx = std::max(0, std::min(nav.selected - visRows / 2, maxStart));
  int y = topY;
  for (int i = startIdx; i < rowCount_ && i < startIdx + visRows; ++i) {
    char idxBuf[4] = {static_cast<char>('0' + ((i + 1) / 10)), static_cast<char>('0' + ((i + 1) % 10)), '\0', '\0'};
    const char* badge = (rowModes_[i] == NetworkMode::USB_DRIVE) ? "FAST" : nullptr;
    x4c::chrome::drawMenuRow(renderer, 0, y, screenW, rowH, idxBuf, rowItems_[i].label, rowItems_[i].subtitle, badge,
                             nav.selected == i, p, UI_10_FONT_ID, SMALL_FONT_ID);
    y += rowH;
  }
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_SELECT), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  x4c::chrome::drawFooter(renderer, screenW, screenH, 52, labels.btn1, labels.btn2, labels.btn3, labels.btn4, p,
                          SMALL_FONT_ID);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

void NetworkModeSelectionActivity::onCancel() {
  ActivityResult result;
  result.isCancelled = true;
  setResult(std::move(result));
  finish();
}
