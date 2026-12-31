#include "GamesActivity.h"

#include <Arduino.h>
#include <Bitmap.h>
#include <BookLedger.h>
#include <Epub.h>
#include <HalDisplay.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <InkCardsSerialization.h>
#include <LibraryBuilder.h>
#include <LibraryIndexFile.h>
#include <Logging.h>
#include <ReadingStats.h>
#include <ReadingUxUtil.h>
#include <Utf8Util.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "CrossPointSettings.h"
#include "RecentBooksStore.h"
#include "activities/X4cTheme.h"
#include "activities/boot_sleep/SleepActivity.h"
#include "activities/games/MorningEditionUtil.h"
#include "activities/inkcards/InkCardsActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/BookProgress.h"
#include "util/X4cStorage.h"

namespace {

constexpr char kSelfTestTmp[] = "/inkcards/state/.selftest.tmp";
constexpr int kMaxHeadlines = 5;

int s_lastShelfSel = 0;

const char* themeLabel(uint8_t id) { return (id == 1u) ? "Night Ink" : "Paper Classic"; }

std::string formatHhMmSs(uint32_t totalSec) {
  char buf[20];
  std::snprintf(buf, sizeof(buf), "%02u:%02u:%02u", static_cast<unsigned>(totalSec / 3600u),
                static_cast<unsigned>((totalSec / 60u) % 60u), static_cast<unsigned>(totalSec % 60u));
  return buf;
}

bool endsWithCi(const std::string& name, const char* ext) {
  const size_t extLen = std::strlen(ext);
  if (name.size() <= extLen) return false;
  const size_t off = name.size() - extLen;
  for (size_t i = 0u; i < extLen; ++i) {
    unsigned char a = static_cast<unsigned char>(name[off + i]);
    unsigned char b = static_cast<unsigned char>(ext[i]);
    if (a >= 'A' && a <= 'Z') a = static_cast<unsigned char>(a - 'A' + 'a');
    if (b >= 'A' && b <= 'Z') b = static_cast<unsigned char>(b - 'A' + 'a');
    if (a != b) return false;
  }
  return true;
}

bool titlesMatch(const std::string& a, const std::string& b) {
  auto norm = [](const std::string& s) {
    size_t i = 0u;
    size_t j = s.size();
    while (i < j && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
    while (j > i && (s[j - 1u] == ' ' || s[j - 1u] == '\t' || s[j - 1u] == '\r' || s[j - 1u] == '\n')) --j;
    std::string out;
    out.reserve(j - i);
    for (size_t k = i; k < j; ++k) {
      const unsigned char c = static_cast<unsigned char>(s[k]);
      out.push_back(static_cast<char>((c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c));
    }
    return out;
  };
  const std::string na = norm(a);
  const std::string nb = norm(b);
  if (na.empty() || nb.empty()) return false;
  if (na == nb) return true;
  const std::string& sh = na.size() < nb.size() ? na : nb;
  const std::string& lg = na.size() < nb.size() ? nb : na;
  const char sep = lg[sh.size()];
  return sh.size() >= 4u && lg.compare(0u, sh.size(), sh) == 0 &&
         (sep == ' ' || sep == '-' || sep == ':' || sep == '_');
}

std::string formatSpineTitle(const std::string& raw) {
  std::string s = raw;
  // Strip subtitles at first ':', '_', " - ", or " (" (only when >= 2 non-space chars precede it).
  size_t cutPos = s.size();
  auto considerCut = [&](size_t pos) {
    if (pos >= cutPos) return;
    size_t nonSpace = 0u;
    for (size_t i = 0u; i < pos; ++i) {
      if (s[i] != ' ' && s[i] != '\t') ++nonSpace;
    }
    if (nonSpace >= 2u) cutPos = pos;
  };
  for (size_t i = 0u; i < s.size(); ++i) {
    if (s[i] == ':' || s[i] == '_') considerCut(i);
    else if (i + 2u < s.size() && s[i] == ' ' && s[i + 1u] == '-' && s[i + 2u] == ' ') considerCut(i);
    else if (i + 1u < s.size() && s[i] == ' ' && s[i + 1u] == '(') considerCut(i);
  }
  s.resize(cutPos);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == ',' || s.back() == '-' ||
                        s.back() == ':' || s.back() == ';')) {
    s.pop_back();
  }
  size_t lead = 0u;
  while (lead < s.size() && (s[lead] == ' ' || s[lead] == '\t')) ++lead;
  if (lead > 0u) s.erase(0u, lead);

  auto startsCi = [&](const char* pref) -> bool {
    size_t k = 0u;
    while (pref[k] != '\0') {
      if (k >= s.size()) return false;
      const char c = (s[k] >= 'A' && s[k] <= 'Z') ? static_cast<char>(s[k] - 'A' + 'a') : s[k];
      if (c != pref[k]) return false;
      ++k;
    }
    return s.size() > k;
  };
  if (startsCi("the ")) s.erase(0u, 4u);
  else if (startsCi("an ")) s.erase(0u, 3u);
  else if (startsCi("a ")) s.erase(0u, 2u);
  for (char& ch : s) {
    if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
  }
  return s;
}

int releasedSlotFor(const MappedInputManager& mappedInput) {
  static constexpr MappedInputManager::Button kButtons[4] = {
      MappedInputManager::Button::Back,
      MappedInputManager::Button::Confirm,
      MappedInputManager::Button::Left,
      MappedInputManager::Button::Right,
  };
  const auto m = mappedInput.mapLabels("0", "1", "2", "3");
  const char* at[4] = {m.btn1, m.btn2, m.btn3, m.btn4};
  for (int i = 0; i < 4; ++i) {
    if (!at[i] || at[i][0] < '0' || at[i][0] > '3' || at[i][1] != '\0') continue;
    const int idx = at[i][0] - '0';
    if (mappedInput.wasReleased(kButtons[idx])) return i;
  }
  return -1;
}

bool verifyRawProbeCrc(inkcards::ByteReader& r) {
  std::vector<uint8_t> buf;
  const uint32_t sz = r.size();
  if (sz < 5u || sz > 64u || !r.seek(0u)) return false;
  buf.resize(sz);
  if (r.read(buf.data(), sz) != sz) return false;
  const size_t pl = sz - 4u;
  return inkcards::crc32Bytes(buf.data(), pl) == inkcards::readU32Le(&buf[pl]);
}

void markMorningEditionSeen(const std::string& iso) {
  if (!x4c::isValidIsoDate(iso)) return;
  std::vector<uint8_t> raw;
  std::string curSeen;
  if (x4c::readFileAll("NEWS", x4c::kNewsSeenPath, raw, 32u) ||
      x4c::readFileAll("NEWS", x4c::kNewsSeenBak, raw, 32u)) {
    curSeen.assign(reinterpret_cast<const char*>(raw.data()), raw.size());
    x4c::trimMorningText(curSeen);
  }
  if (!x4c::isMorningEditionUnseen(iso, curSeen)) return;
  (void)x4c::writeAtomicVerified("NEWS", x4c::kNewsSeenPath, x4c::kNewsSeenBak,
                                 reinterpret_cast<const uint8_t*>(iso.data()), iso.size(), nullptr, true);
}

void drawPrinterDiamond(const GfxRenderer& r, int cx, int cy, int halfR, bool ink) {
  for (int dy = -halfR; dy <= halfR; ++dy) {
    const int span = halfR - std::abs(dy);
    r.fillRect(cx - span, cy + dy, span * 2 + 1, 1, ink);
  }
}

void drawDotLeader(const GfxRenderer& r, int x0, int x1, int y, bool ink) {
  for (int dx = x0; dx <= x1; dx += 4) {
    r.drawPixel(dx, y, ink);
  }
}

}  // namespace

void GamesActivity::savePrefs() {
  prefs.sanitize();
  (void)x4c::saveSystemPrefs(prefs);
}

void GamesActivity::loadFieldNotes() {
  fieldNotes.clear();
  fieldNoteOpen = false;
  fieldNoteContent.clear();
  fieldNoteOffset = 0u;
  HalFile dir = Storage.open("/notes");
  if (dir && dir.isDirectory()) {
    for (HalFile entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
      char buf[128] = {};
      entry.getName(buf, sizeof(buf));
      const bool isDir = entry.isDirectory();
      x4c::safeClose(entry);
      if (isDir || buf[0] == '.' || buf[0] == '\0') continue;
      if (!endsWithCi(buf, ".md") && !endsWithCi(buf, ".txt")) continue;
      fieldNotes.push_back(FieldNoteItem{std::string(buf), std::string("/notes/") + buf});
    }
  }
  x4c::safeClose(dir);
  std::sort(fieldNotes.begin(), fieldNotes.end(),
            [](const FieldNoteItem& a, const FieldNoteItem& b) { return a.name < b.name; });
  if (fieldNoteSel >= static_cast<int>(fieldNotes.size())) fieldNoteSel = 0;
}

void GamesActivity::openSelectedFieldNote() {
  if (fieldNotes.empty() || fieldNoteSel < 0 || fieldNoteSel >= static_cast<int>(fieldNotes.size())) return;
  std::vector<uint8_t> raw;
  const auto& note = fieldNotes[static_cast<size_t>(fieldNoteSel)];
  if (x4c::readFileAll("JRN", note.fullPath.c_str(), raw, 32768u)) {
    fieldNoteContent.assign(reinterpret_cast<const char*>(raw.data()), raw.size());
  } else {
    fieldNoteContent = "(Could not read note file.)";
  }
  fieldNoteOffset = 0u;
  fieldNoteOpen = true;
}

void GamesActivity::loadRatingsLog() {
  ratingsLog.clear();
  ratingPickerOpen = false;
  ratingPickerSel = 0;
  inkcards::BookLedger ledger;
  if (!x4c::loadBookLedger(ledger)) return;

  std::vector<uint32_t> expandedSubHashes;
  // Pass 1: expand completed omnibus sub-books into individually rateable rows with real sub-book titles.
  for (const auto& br : ledger.records()) {
    if (br.omnibusSubCount < 2u) continue;
    const uint8_t doneCount = br.completedSubBookCount();
    if (doneCount > 0u) {
      // Per-volume reading time: exact once tracked; otherwise a proportional estimate of the legacy total.
      uint32_t legacySplit[16] = {};
      inkcards::splitLegacyOmnibusSeconds(br.totalSeconds, br.omnibusSubCount, br.omnibusDoneMask,
                                          br.progressPercent, legacySplit);
      for (uint8_t partIdx = 0u; partIdx < br.omnibusSubCount; ++partIdx) {
        if ((br.omnibusDoneMask & static_cast<uint16_t>(1u << static_cast<unsigned>(partIdx))) == 0u) continue;
        const uint8_t part = static_cast<uint8_t>(partIdx + 1u);
        const uint32_t subHash = x4c::computeOmnibusPartHash(br.bookHash, part);
        expandedSubHashes.push_back(subHash);
        std::string subTitle;
        (void)x4c::loadOmnibusMeta(br.bookHash, part, subTitle);
        if (subTitle.empty()) {
          subTitle = (br.title[0] != '\0' ? std::string(br.title) : std::string("Book")) +
                     " (Part " + std::to_string(static_cast<unsigned>(part)) + "/" +
                     std::to_string(static_cast<unsigned>(br.omnibusSubCount)) + ")";
        }
        const auto* subRec = ledger.find(subHash);
        const uint8_t r = (subRec != nullptr) ? subRec->rating : ((part == 1u && br.rating > 0u) ? br.rating : 0u);
        LogEntry le;
        le.bookHash = subHash;
        le.parentHash = br.bookHash;
        le.title = std::move(subTitle);
        const bool tracked = (subRec != nullptr && subRec->totalSeconds > 0u);
        le.minutes = tracked ? subRec->totalMinutes() : (legacySplit[partIdx] / 60u);
        le.minutesEstimated = !tracked;
        le.rating = r;
        le.progress = 100u;
        le.finished = true;
        le.omniPart = part;
        le.omniDone = doneCount;
        le.omniTotal = br.omnibusSubCount;
        ratingsLog.push_back(std::move(le));
      }
    } else if (br.rating > 0u) {
      LogEntry le;
      le.bookHash = br.bookHash;
      le.parentHash = br.bookHash;
      le.title = br.title[0] != '\0' ? std::string(br.title) : std::string("Book");
      le.minutes = br.totalMinutes();
      le.rating = br.rating;
      le.progress = br.progressPercent;
      le.finished = br.isFinished();
      le.omniDone = doneCount;
      le.omniTotal = br.omnibusSubCount;
      ratingsLog.push_back(std::move(le));
    }
  }

  // Pass 2: regular finished/rated books (skip synthetic sub-book rating records already expanded above).
  for (const auto& br : ledger.records()) {
    if (br.omnibusSubCount >= 2u) continue;
    if (br.isOmniPart()) continue;
    if (std::find(expandedSubHashes.begin(), expandedSubHashes.end(), br.bookHash) != expandedSubHashes.end()) {
      continue;
    }
    if (!br.isFinished() && br.rating == 0u) continue;
    LogEntry le;
    le.bookHash = br.bookHash;
    le.parentHash = br.bookHash;
    le.title = br.title[0] != '\0' ? std::string(br.title) : std::string("Book");
    le.minutes = br.totalMinutes();
    le.rating = br.rating;
    le.progress = br.progressPercent;
    le.finished = br.isFinished();
    ratingsLog.push_back(std::move(le));
  }
  if (ratingsLog.empty()) {
    ratingsSel = 0;
    return;
  }

  // Resolve matching SD paths once outside render (RECENT_BOOKS first, then LibraryIndexFile).
  for (const auto& bk : RECENT_BOOKS.getBooks()) {
    if (RecentBooksStore::isMissing(bk)) continue;
    const uint32_t bh = inkcards::BookLedger::computeBookHash(bk.path, bk.title);
    for (auto& le : ratingsLog) {
      if (le.path.empty() && le.parentHash == bh) le.path = bk.path;
    }
  }
  bool anyMissing = false;
  for (const auto& le : ratingsLog) {
    if (le.path.empty()) {
      anyMissing = true;
      break;
    }
  }
  if (anyMissing) {
    const char* indexPath = library::libraryIndexPath();
    library::LibraryIndexFile index;
    if (indexPath && Storage.exists(indexPath) && index.open(indexPath)) {
      const uint16_t n = index.bookCount();
      std::string pth;
      std::string ttl;
      for (uint16_t i = 0u; i < n; ++i) {
        library::ClixRecord rec{};
        if (!index.readRecord(i, rec)) continue;
        pth.clear();
        ttl.clear();
        if (!index.readPath(rec, pth)) continue;
        if (!index.readTitle(rec, ttl) || ttl.empty()) index.readName(rec, ttl);
        const uint32_t bh = inkcards::BookLedger::computeBookHash(pth, ttl);
        for (auto& le : ratingsLog) {
          if (le.path.empty() && le.parentHash == bh) le.path = pth;
        }
      }
      index.close();
    }
  }

  std::sort(ratingsLog.begin(), ratingsLog.end(), [](const LogEntry& a, const LogEntry& b) {
    if (a.rating != b.rating) return a.rating > b.rating;
    if (a.finished != b.finished) return a.finished;
    if (a.minutes != b.minutes) return a.minutes > b.minutes;
    return a.title < b.title;
  });
  if (ratingsSel >= static_cast<int>(ratingsLog.size())) ratingsSel = 0;
}

void GamesActivity::applySelectedRating(uint8_t stars) {
  if (ratingsSel < 0 || ratingsSel >= static_cast<int>(ratingsLog.size())) return;
  const LogEntry target = ratingsLog[static_cast<size_t>(ratingsSel)];
  inkcards::BookLedger ledger;
  (void)x4c::loadBookLedger(ledger);
  if (target.omniPart >= 1u) {
    // day = 0 and the part flag keep per-volume records out of topBooks() and library-wide totals.
    (void)ledger.setOmnibusPartRating(target.bookHash, target.title.c_str(), stars);
    if (target.omniPart == 1u && target.parentHash != 0u) {
      const auto* pRec = ledger.find(target.parentHash);
      if (pRec != nullptr && pRec->rating != 0u) {
        const std::string pTitle = pRec->title;
        (void)ledger.setRating(target.parentHash, pTitle.c_str(), 0u, 0u);
      }
    }
  } else {
    (void)ledger.setRating(target.bookHash, target.title.c_str(), stars, x4c::rtcTodayEpochDay());
  }
  if (x4c::batteryAllowsWrite()) {
    (void)x4c::saveBookLedger(ledger);
  }
  loadRatingsLog();
  for (size_t i = 0u; i < ratingsLog.size(); ++i) {
    if (ratingsLog[i].bookHash == target.bookHash) {
      ratingsSel = static_cast<int>(i);
      break;
    }
  }
}

void GamesActivity::loadMorningEditions() {
  morningEditions.clear();
  uint32_t today = x4c::rtcTodayEpochDay();
  {
    inkcards::ReadingStats rs;
    if (x4c::loadReadingStats(rs)) {
      today = rs.resolveEffectiveDay(today);
    }
  }
  if (today != 0u && x4c::batteryAllowsWrite()) {
    std::vector<std::string> toArchive;
    HalFile dir = Storage.open("/MorningEdition");
    if (dir && dir.isDirectory()) {
      for (HalFile entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
        char buf[128] = {};
        entry.getName(buf, sizeof(buf));
        const bool isDir = entry.isDirectory();
        x4c::safeClose(entry);
        if (isDir || buf[0] == '.' || buf[0] == '\0') continue;
        if (x4c::shouldArchiveMorningEdition(buf, today)) {
          toArchive.emplace_back(buf);
        }
      }
    }
    x4c::safeClose(dir);

    if (!toArchive.empty()) {
      const bool archDirReady =
          Storage.exists("/MorningEdition/archive") || Storage.mkdir("/MorningEdition/archive");
      if (archDirReady) {
        for (const auto& name : toArchive) {
          const std::string src = std::string("/MorningEdition/") + name;
          const std::string dst = std::string("/MorningEdition/archive/") + name;
          if (Storage.exists(dst.c_str())) {
            LOG_INF("NEWS", "Archive skip (exists): %s", name.c_str());
            continue;
          }
          if (!Storage.rename(src.c_str(), dst.c_str())) {
            LOG_ERR("NEWS", "Archive rename failed: %s", name.c_str());
          }
        }
      } else {
        LOG_ERR("NEWS", "Archive mkdir failed: /MorningEdition/archive");
      }
    }
  }

  auto scan = [this](const char* dirPath, bool archived) {
    HalFile dir = Storage.open(dirPath);
    if (!dir || !dir.isDirectory()) {
      x4c::safeClose(dir);
      return;
    }
    for (HalFile entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
      char buf[128] = {};
      entry.getName(buf, sizeof(buf));
      const bool isDir = entry.isDirectory();
      x4c::safeClose(entry);
      if (isDir || buf[0] == '.' || buf[0] == '\0') continue;
      std::string iso;
      std::string lbl;
      if (!x4c::parseMorningEditionDate(buf, iso, lbl)) continue;
      if (archived) {
        bool alreadyActive = false;
        for (const auto& existing : morningEditions) {
          if (!existing.archived && existing.dateIso == iso) {
            alreadyActive = true;
            break;
          }
        }
        if (alreadyActive) continue;
      }
      morningEditions.push_back(MorningEditionItem{iso, lbl, std::string(dirPath) + "/" + buf, archived});
    }
    x4c::safeClose(dir);
  };
  scan("/MorningEdition", false);
  scan("/MorningEdition/archive", true);
  std::sort(morningEditions.begin(), morningEditions.end(),
            [](const MorningEditionItem& a, const MorningEditionItem& b) {
              if (a.dateIso != b.dateIso) return a.dateIso > b.dateIso;
              return !a.archived && b.archived;
            });
  if (morningSel >= static_cast<int>(morningEditions.size())) morningSel = 0;
  if (!morningEditions.empty()) {
    markMorningEditionSeen(morningEditions[0].dateIso);
  }
  refreshMorningHeadlines();
}

void GamesActivity::refreshMorningHeadlines() {
  if (morningEditions.empty() || morningSel < 0 ||
      morningSel >= static_cast<int>(morningEditions.size())) {
    cachedEdPath.clear();
    cachedEdSize = 0u;
    cachedEdDateline.clear();
    cachedEdWeather.clear();
    cachedEdKicker.clear();
    cachedEdLeadDeck.clear();
    cachedEdStoic.clear();
    cachedEdStoicAttr.clear();
    cachedEdSections.clear();
    cachedEdSectionCounts.clear();
    cachedEdStoryCount = 0;
    cachedHeadlines.clear();
    return;
  }
  const auto& selEd = morningEditions[static_cast<size_t>(morningSel)];
  uint32_t curSize = 0u;
  HalFile szf;
  if (Storage.openFileForRead("GAM", selEd.fullPath, szf) && szf) {
    curSize = szf.size();
  }
  x4c::safeClose(szf);

  if (cachedEdPath == selEd.fullPath && cachedEdSize == curSize) return;
  cachedEdPath = selEd.fullPath;
  cachedEdSize = curSize;
  cachedEdDateline.clear();
  cachedEdWeather.clear();
  cachedEdKicker.clear();
  cachedEdLeadDeck.clear();
  cachedEdStoic.clear();
  cachedEdStoicQuote.clear();
  cachedEdStoicAttr.clear();
  cachedEdSections.clear();
  cachedEdSectionCounts.clear();
  cachedEdStoryCount = 0;
  cachedHeadlines.clear();

  Epub edEpub(selEd.fullPath, "/.crosspoint");
  if (!edEpub.load(false, true)) return;

  size_t frontSz = 0u;
  x4c::MorningFrontMeta fm;
  if (edEpub.getItemSize("OEBPS/front.xhtml", &frontSz) && frontSz > 0u && frontSz <= 32768u) {
    uint8_t* raw = edEpub.readItemContentsToBytes("OEBPS/front.xhtml", &frontSz, true);
    if (raw != nullptr) {
      const std::string html(reinterpret_cast<const char*>(raw), frontSz);
      std::free(raw);
      x4c::extractMorningFrontMeta(html, fm);
      cachedEdDateline = fm.dateline;
      cachedEdWeather = fm.weather;
      if (!fm.leadKicker.empty()) cachedEdKicker = inkcards::utf8Truncate(fm.leadKicker, 44u);
      if (!fm.leadDeck.empty()) cachedEdLeadDeck = inkcards::utf8Truncate(fm.leadDeck, 180u);
      if (!fm.leadHeadline.empty()) {
        cachedHeadlines.push_back(inkcards::utf8Truncate(fm.leadHeadline, 140u));
      }
      for (const auto& b : fm.briefings) {
        if (static_cast<int>(cachedHeadlines.size()) >= kMaxHeadlines) break;
        cachedHeadlines.push_back(inkcards::utf8Truncate(b, 120u));
      }
      for (const auto& sec : fm.sections) {
        if (cachedEdSections.size() >= 6u) break;
        cachedEdSections.push_back(inkcards::utf8Truncate(sec.name, 24u));
        cachedEdSectionCounts.push_back(sec.count);
      }
    }
  }

  const bool haveFrontSections = !fm.sections.empty();
  const int tocN = edEpub.getTocItemsCount();
  for (int ti = 0; ti < tocN; ++ti) {
    const auto entry = edEpub.getTocItem(ti);
    if (entry.title.empty()) continue;
    std::string extracted;
    if (cachedEdStoic.empty() && x4c::extractDailyStoicTitle(entry.title, extracted)) {
      cachedEdStoic = inkcards::utf8Truncate(extracted, 64u);
      continue;
    }
    if (x4c::extractRomanSectionTitle(entry.title, extracted)) {
      if (!haveFrontSections && cachedEdSections.size() < 6u) {
        cachedEdSections.push_back(inkcards::utf8Truncate(extracted, 24u));
        cachedEdSectionCounts.emplace_back();
      }
      continue;
    }
    if (x4c::isMorningEditionBoilerplate(entry.title)) continue;
    std::string clean = entry.title;
    x4c::trimMorningText(clean);
    if (clean.empty()) continue;
    ++cachedEdStoryCount;
    if (static_cast<int>(cachedHeadlines.size()) < kMaxHeadlines) {
      const std::string key = x4c::morningHeadlineDedupKey(clean);
      bool dup = key.empty();
      if (!dup) {
        for (const auto& existing : cachedHeadlines) {
          if (x4c::morningHeadlineDedupKey(existing) == key) {
            dup = true;
            break;
          }
        }
      }
      if (!dup) cachedHeadlines.push_back(inkcards::utf8Truncate(clean, 120u));
    }
  }

  if (!cachedEdStoic.empty()) {
    size_t stoicSz = 0u;
    if (edEpub.getItemSize("OEBPS/stoic.xhtml", &stoicSz) && stoicSz > 0u && stoicSz <= 16384u) {
      uint8_t* raw = edEpub.readItemContentsToBytes("OEBPS/stoic.xhtml", &stoicSz, true);
      if (raw != nullptr) {
        const std::string stoicHtml(reinterpret_cast<const char*>(raw), stoicSz);
        std::free(raw);
        x4c::extractStoicQuote(stoicHtml, cachedEdStoicQuote);
        if (!cachedEdStoicQuote.empty()) {
          cachedEdStoicQuote = inkcards::utf8Truncate(cachedEdStoicQuote, 140u);
        }
        x4c::extractStoicAttribution(stoicHtml, cachedEdStoicAttr);
        if (!cachedEdStoicAttr.empty()) {
          cachedEdStoicAttr = inkcards::utf8Truncate(cachedEdStoicAttr, 28u);
        }
      }
    }
  }
}

void GamesActivity::loadHighlights() {
  std::vector<uint8_t> raw;
  if (x4c::readFileAll("GAM", "/sync/highlights.md", raw, 32768u) ||
      x4c::readFileAll("GAM", "/sync/highlights.md.bak", raw, 32768u)) {
    highlightsContent.assign(reinterpret_cast<const char*>(raw.data()), raw.size());
  } else {
    highlightsContent = "No highlights yet.\nHold Left (0.65s) while reading to bookmark a highlight.";
  }
  highlightsOffset = 0u;
}

void GamesActivity::loadReadShelf() {
  shelfItems.clear();
  std::string lastTitle;
  uint32_t lastMins = 0u;
  inkcards::ReadingStats rs;
  if (x4c::loadReadingStats(rs)) {
    lastTitle = rs.lastBookTitle;
    lastMins = rs.lastBookMinutes;
  }
  inkcards::BookLedger ledger;
  (void)x4c::loadBookLedger(ledger);
  std::vector<std::string> upNextPaths;
  (void)x4c::loadUpNextQueue(upNextPaths);

  for (const auto& bk : RECENT_BOOKS.getBooks()) {
    if (RecentBooksStore::isMissing(bk)) continue;
    ShelfItem it;
    it.path = bk.path;
    it.title = bk.title.empty() ? bk.path : bk.title;
    it.author = bk.author;
    it.upNext = std::find(upNextPaths.begin(), upNextPaths.end(), it.path) != upNextPaths.end();
    int spine = -1;
    const int prog = loadBookProgress(bk.path, &spine);
    it.progress = prog > 0 ? std::min(100, prog) : 0;
    const uint32_t bh = inkcards::BookLedger::computeBookHash(bk.path, bk.title);
    it.bookHash = (bh == 0u) ? 1u : bh;
    const auto* rec = (bh != 0u) ? ledger.find(bh) : nullptr;
    if (rec != nullptr) {
      it.minutes = rec->totalMinutes();
      it.rating = rec->rating;
      if (rec->omnibusSubCount >= 2u) {
        it.omniDone = rec->completedSubBookCount();
        it.omniTotal = rec->omnibusSubCount;
      }
    } else if (!lastTitle.empty() && titlesMatch(bk.title, lastTitle)) {
      it.minutes = lastMins;
    }
    if (it.omniTotal < 2u) {
      std::string unused;
      const uint8_t sc = x4c::loadOmnibusMeta(it.bookHash, 0u, unused);
      if (sc >= 2u) it.omniTotal = sc;
    }
    uint8_t actPart = 0u;
    if (it.omniTotal >= 2u) {
      x4c::OmnibusVolumeInfo ovi;
      if (x4c::resolveOmnibusVolumeInfo(it.bookHash, it.path, spine, 0.0f,
                                        static_cast<uint8_t>(it.progress), it.omniDone, it.omniTotal, ovi)) {
        actPart = ovi.activePart;
        if (ovi.resolvedDone > it.omniDone) it.omniDone = ovi.resolvedDone;
        it.activeOmniPart = actPart;
        it.coverTitle = ovi.partTitle;
        it.partProgress = static_cast<int>(ovi.partPct);
        if (const auto* subRec = ledger.find(x4c::computeOmnibusPartHash(it.bookHash, actPart))) {
          it.partMinutes = subRec->totalMinutes();
          if (subRec->rating > 0u) it.rating = subRec->rating;
        } else if (actPart == 1u) {
          it.partMinutes = it.minutes;
        }
      }
    }
    x4c::warmBookIcon(it.bookHash, it.omniTotal >= 2u ? actPart : 0u);
    shelfItems.push_back(std::move(it));
  }

  std::sort(shelfItems.begin(), shelfItems.end(), [](const ShelfItem& a, const ShelfItem& b) {
    const bool aDone = a.progress >= 99;
    const bool bDone = b.progress >= 99;
    if (aDone != bDone) return !aDone;
    if (a.progress != b.progress) return a.progress > b.progress;
    if (a.minutes != b.minutes) return a.minutes > b.minutes;
    return a.path < b.path;
  });

  shelfSel = s_lastShelfSel;
  rebuildShelfView();
}

void GamesActivity::rebuildShelfView() {
  shelfVisible.clear();
  for (const auto& it : shelfItems) {
    const bool done = it.progress >= 99;
    if (shelfFilterMode == 1u && done) continue;
    if (shelfFilterMode == 2u && !done) continue;
    shelfVisible.push_back(it);
  }
  if (shelfSel >= static_cast<int>(shelfVisible.size())) shelfSel = 0;
  s_lastShelfSel = shelfSel;
}

void GamesActivity::openBookInspector(const ShelfItem& item, Screen returnTo) {
  inspectorItem = item;
  inspectorReturnScreen = returnTo;
  inspectorOmniTitles.clear();
  for (uint8_t i = 0u; i < inkcards::kMaxOmnibusSubBooks; ++i) inspectorOmniRatings[i] = 0u;
  inspectorQuotes.clear();
  inspectorQuoteTop = 0u;
  inspectorItem.upNext = x4c::isPathInUpNext(item.path);

  inkcards::BookLedger ledger;
  if (x4c::loadBookLedger(ledger)) {
    if (item.omniTotal >= 2u) {
      int16_t spines[inkcards::kMaxOmnibusSubBooks] = {};
      (void)x4c::loadOmnibusBreaks(item.bookHash, inspectorOmniTitles, spines);
      for (uint8_t p = 1u; p <= item.omniTotal && p <= inkcards::kMaxOmnibusSubBooks; ++p) {
        if (const auto* sr = ledger.find(x4c::computeOmnibusPartHash(item.bookHash, p))) {
          inspectorOmniRatings[p - 1u] = sr->rating;
        }
      }
      if (item.activeOmniPart >= 1u && item.activeOmniPart <= inkcards::kMaxOmnibusSubBooks &&
          inspectorOmniRatings[item.activeOmniPart - 1u] > 0u) {
        inspectorItem.rating = inspectorOmniRatings[item.activeOmniPart - 1u];
      }
    } else if (const auto* br = ledger.find(item.bookHash)) {
      inspectorItem.rating = br->rating;
      if (inspectorItem.minutes == 0u) inspectorItem.minutes = br->totalMinutes();
    }
  }

  std::vector<uint8_t> hlRaw;
  if (x4c::readFileAll("HL", "/sync/highlights.md", hlRaw, 32768u) ||
      x4c::readFileAll("HL", "/sync/highlights.md.bak", hlRaw, 32768u)) {
    const std::string md(reinterpret_cast<const char*>(hlRaw.data()), hlRaw.size());
    inkcards::extractHighlightsForBook(md, item.title, item.coverTitle, inspectorQuotes, 24u);
  }
  x4c::warmBookIcon(item.bookHash, item.omniTotal >= 2u ? item.activeOmniPart : 0u);
  show(Screen::BookInspector);
}

void GamesActivity::applyInspectorRating(uint8_t stars) {
  const uint32_t today = x4c::rtcTodayEpochDay();
  const bool isOmniPart = (inspectorItem.omniTotal >= 2u && inspectorItem.activeOmniPart >= 1u);
  const uint32_t targetHash = isOmniPart
                                  ? x4c::computeOmnibusPartHash(inspectorItem.bookHash, inspectorItem.activeOmniPart)
                                  : inspectorItem.bookHash;
  const std::string& targetTitle =
      (isOmniPart && !inspectorItem.coverTitle.empty()) ? inspectorItem.coverTitle : inspectorItem.title;
  inkcards::BookLedger ledger;
  (void)x4c::loadBookLedger(ledger);
  const bool changed = isOmniPart
                           ? ledger.setOmnibusPartRating(targetHash, targetTitle.c_str(), stars)
                           : ledger.setRating(targetHash, targetTitle.c_str(), stars, today);
  if (changed) {
    if (isOmniPart && inspectorItem.activeOmniPart <= inkcards::kMaxOmnibusSubBooks) {
      inspectorOmniRatings[inspectorItem.activeOmniPart - 1u] = stars;
    }
    if (x4c::batteryAllowsWrite()) {
      (void)x4c::saveBookLedger(ledger);
    }
    inspectorItem.rating = stars;
    for (auto& s : shelfItems) {
      if (s.bookHash == inspectorItem.bookHash) s.rating = stars;
    }
    for (auto& s : shelfVisible) {
      if (s.bookHash == inspectorItem.bookHash) s.rating = stars;
    }
  }
}

void GamesActivity::refreshDiagnosticsAssets(bool scanFreeSpace) {
  diagSlotsOk = 0;
  diagLightSlotsOk = 0;
  for (int s = 1; s <= SleepActivity::artCount(); ++s) {
    const std::string dp = "/screensavers/slot" + std::to_string(s) + ".bin";
    HalFile df;
    if (Storage.openFileForRead("DIAG", dp, df) && df && df.size() == 48000u) ++diagSlotsOk;
    x4c::safeClose(df);
  }
  const char* const kLeafPaths[2] = {"/screensavers/home_leaf.bin", "/screensavers/light/home_leaf.bin"};
  for (const char* lp : kLeafPaths) {
    HalFile lf;
    if (Storage.openFileForRead("DIAG", lp, lf) && lf && lf.size() == 7952u) ++diagLightSlotsOk;
    x4c::safeClose(lf);
  }
  diagRefsOk = 0;
  for (int r = 1; r <= 4; ++r) {
    const std::string rp = "/refsheets/ref" + std::to_string(r) + ".bin";
    HalFile rf;
    if (Storage.openFileForRead("DIAG", rp, rf) && rf && rf.size() == 48000u) ++diagRefsOk;
    x4c::safeClose(rf);
  }
  diagFontsCount = 0;
  HalFile fdir = Storage.open("/Fonts");
  if (!fdir || !fdir.isDirectory()) {
    x4c::safeClose(fdir);
    fdir = Storage.open("/fonts");
  }
  if (fdir && fdir.isDirectory()) {
    auto isFontFile = [](const char* n) -> bool {
      return endsWithCi(n, ".xtf") || endsWithCi(n, ".ttf") || endsWithCi(n, ".otf") || endsWithCi(n, ".cpfont");
    };
    for (HalFile entry = fdir.openNextFile(); entry; entry = fdir.openNextFile()) {
      char fbuf[128] = {};
      entry.getName(fbuf, sizeof(fbuf));
      const bool isDir = entry.isDirectory();
      x4c::safeClose(entry);
      if (fbuf[0] == '\0' || fbuf[0] == '.') continue;
      if (!isDir) {
        if (isFontFile(fbuf)) ++diagFontsCount;
        continue;
      }
      const std::string subPath = std::string("/Fonts/") + fbuf;
      HalFile sdir = Storage.open(subPath.c_str());
      if (!sdir || !sdir.isDirectory()) {
        x4c::safeClose(sdir);
        const std::string subLow = std::string("/fonts/") + fbuf;
        sdir = Storage.open(subLow.c_str());
      }
      if (sdir && sdir.isDirectory()) {
        for (HalFile sub = sdir.openNextFile(); sub; sub = sdir.openNextFile()) {
          char sbuf[128] = {};
          sub.getName(sbuf, sizeof(sbuf));
          const bool sIsDir = sub.isDirectory();
          x4c::safeClose(sub);
          if (!sIsDir && sbuf[0] != '.' && isFontFile(sbuf)) ++diagFontsCount;
        }
      }
      x4c::safeClose(sdir);
    }
  }
  x4c::safeClose(fdir);
  if (scanFreeSpace) {
    const uint64_t totalB = Storage.sdTotalBytes();
    uint64_t usedB = 0u;
    if (totalB > 0u && Storage.sdUsedBytes(usedB) && totalB >= usedB) {
      diagSdFreeMB = (totalB - usedB) / (1024u * 1024u);
      diagSdFreeValid = true;
    } else {
      diagSdFreeMB = 0u;
      diagSdFreeValid = false;
    }
  }
  diagAssetsLoaded = true;
}

void GamesActivity::runSelfTest() {
  if (!x4c::batteryAllowsWrite()) {
    selfTestResult = "SKIP: Low batt (<10%)";
    return;
  }
  uint8_t probe[12] = {'X', '4', 'C', 'T', 1u, 2u, 3u, 4u, 0u, 0u, 0u, 0u};
  const uint32_t crc = inkcards::crc32Bytes(probe, 8u);
  inkcards::writeU32Le(&probe[8], crc);
  if (!x4c::writeAtomicVerified("DIAG", kSelfTestTmp, nullptr, probe, sizeof(probe), &verifyRawProbeCrc, true)) {
    selfTestResult = "FAIL: SD write/CRC error";
    return;
  }
  std::vector<uint8_t> back;
  const bool ok = x4c::readFileAll("DIAG", kSelfTestTmp, back, 64u) && back.size() == sizeof(probe) &&
                  inkcards::crc32Bytes(back.data(), 8u) == inkcards::readU32Le(&back[8]);
  Storage.remove(kSelfTestTmp);
  if (ok) refreshDiagnosticsAssets(true);
  selfTestResult = ok ? "PASS: SD CRC32 round-trip OK" : "FAIL: CRC32 mismatch";
}

void GamesActivity::show(Screen s) {
  screen = s;
  if (s == Screen::SleepGallery) {
    sleepPreviewIdx = std::max(0, std::min(SleepActivity::artCount() - 1, sleepMgrSel));
  } else if (s == Screen::Diagnostics && !diagAssetsLoaded) {
    refreshDiagnosticsAssets(false);
  }
  requestUpdate();
}

void GamesActivity::returnFromSubScreen() {
  if (screen == Screen::ReadShelf) {
    activityManager.goHome(HomeMenuItem::FILE_BROWSER);
  } else if (screen == Screen::MorningEdition) {
    activityManager.goHome(HomeMenuItem::FILE_TRANSFER);
  } else {
    activityManager.popActivity();
  }
}

void GamesActivity::onEnter() {
  Activity::onEnter();
  movesSinceFullRefresh = 0;
  forceFullRefreshNext = false;
  (void)x4c::loadSystemPrefs(prefs);
  SleepActivity::setSleepMask(prefs.sleepArtMask);
  SleepActivity::setPinnedArt(prefs.pinnedSleepSlot);
  SleepActivity::setSleepPolarityMode(prefs.sleepPolarityMode);
  sleepPreviewIdx = static_cast<int>(SleepActivity::currentArtIndex());
  sleepMgrSel = sleepPreviewIdx;

  directSubScreen = true;
  switch (launchMode) {
    case LaunchMode::MorningEdition:
      morningSel = 0;
      loadMorningEditions();
      show(Screen::MorningEdition);
      return;
    case LaunchMode::HighlightsView:
      loadHighlights();
      show(Screen::HighlightsView);
      return;
    case LaunchMode::FieldNotesView:
      loadFieldNotes();
      show(Screen::FieldNotesView);
      return;
    case LaunchMode::RatingsLog:
      loadRatingsLog();
      show(Screen::RatingsLog);
      return;
    case LaunchMode::SleepManager:
      show(Screen::SleepManager);
      return;
    case LaunchMode::Diagnostics:
      refreshDiagnosticsAssets(false);
      show(Screen::Diagnostics);
      return;
    case LaunchMode::ReadShelf:
    default:
      x4c::warmUiPlates(prefs.themeId == 1u);
      loadReadShelf();
      show(Screen::ReadShelf);
      return;
  }
}

void GamesActivity::onExit() { Activity::onExit(); }

void GamesActivity::loop() {
  if (screen == Screen::ReadShelf && !shelfVisible.empty() &&
      mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, 650)) {
    shelfSuppressSelectRelease = true;
    openBookInspector(shelfVisible[static_cast<size_t>(shelfSel)], Screen::ReadShelf);
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::PageBack)) {
    switch (screen) {
      case Screen::BookInspector:
        if (inspectorQuoteTop > 0u) {
          --inspectorQuoteTop;
          requestUpdate();
        }
        return;
      case Screen::ReadShelf:
        if (!shelfVisible.empty()) {
          const int n = static_cast<int>(shelfVisible.size());
          shelfSel = (shelfSel + n - 1) % n;
          s_lastShelfSel = shelfSel;
          requestUpdate();
        }
        return;
      case Screen::RatingsLog:
        if (!ratingsLog.empty()) {
          if (ratingPickerOpen) {
            const bool hasPath = !ratingsLog[static_cast<size_t>(ratingsSel)].path.empty();
            const int optCount = hasPath ? 8 : 6;
            ratingPickerSel = (ratingPickerSel + optCount - 1) % optCount;
          } else {
            const int n = static_cast<int>(ratingsLog.size());
            ratingsSel = (ratingsSel + n - 1) % n;
          }
          requestUpdate();
        }
        return;
      case Screen::FieldNotesView:
        if (fieldNoteOpen) {
          fieldNoteOpen = false;
          requestUpdate();
        } else if (!fieldNotes.empty()) {
          const int n = static_cast<int>(fieldNotes.size());
          fieldNoteSel = (fieldNoteSel + n - 1) % n;
          requestUpdate();
        }
        return;
      case Screen::SleepGallery:
        return show(Screen::SleepManager);
      case Screen::SleepManager: {
        const int artN = SleepActivity::artCount();
        if (artN > 0) sleepMgrSel = (sleepMgrSel + artN - 1) % artN;
        requestUpdate();
        return;
      }
      case Screen::MorningEdition:
        if (!morningEditions.empty()) {
          const int n = static_cast<int>(morningEditions.size());
          morningSel = (morningSel + n - 1) % n;
          refreshMorningHeadlines();
          requestUpdate();
        }
        return;
      case Screen::Diagnostics:
        prefs.refreshCadenceIdx = static_cast<uint8_t>((prefs.refreshCadenceIdx + 3u) % 4u);
        savePrefs();
        requestUpdate();
        return;
      case Screen::HighlightsView: {
        constexpr size_t kStep = 420u;
        if (highlightsOffset > 0u) {
          highlightsOffset = highlightsOffset >= kStep ? (highlightsOffset - kStep) : 0u;
          while (highlightsOffset > 0u &&
                 inkcards::isUtf8Continuation(static_cast<unsigned char>(highlightsContent[highlightsOffset]))) {
            --highlightsOffset;
          }
          requestUpdate();
        }
        return;
      }
    }
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::PageForward)) {
    switch (screen) {
      case Screen::BookInspector:
        if (inspectorQuoteTop + 1u < inspectorQuotes.size()) {
          ++inspectorQuoteTop;
          requestUpdate();
        }
        return;
      case Screen::ReadShelf:
        if (!shelfVisible.empty()) {
          const int n = static_cast<int>(shelfVisible.size());
          shelfSel = (shelfSel + 1) % n;
          s_lastShelfSel = shelfSel;
          requestUpdate();
        }
        return;
      case Screen::RatingsLog:
        if (!ratingsLog.empty()) {
          if (ratingPickerOpen) {
            const bool hasPath = !ratingsLog[static_cast<size_t>(ratingsSel)].path.empty();
            const int optCount = hasPath ? 8 : 6;
            ratingPickerSel = (ratingPickerSel + 1) % optCount;
          } else {
            const int n = static_cast<int>(ratingsLog.size());
            ratingsSel = (ratingsSel + 1) % n;
          }
          requestUpdate();
        }
        return;
      case Screen::FieldNotesView:
        if (fieldNoteOpen) {
          constexpr size_t kStep = 420u;
          if (fieldNoteOffset + kStep < fieldNoteContent.size()) {
            fieldNoteOffset += kStep;
            while (fieldNoteOffset < fieldNoteContent.size() &&
                   inkcards::isUtf8Continuation(static_cast<unsigned char>(fieldNoteContent[fieldNoteOffset]))) {
              ++fieldNoteOffset;
            }
            requestUpdate();
          }
        } else if (!fieldNotes.empty()) {
          const int n = static_cast<int>(fieldNotes.size());
          fieldNoteSel = (fieldNoteSel + 1) % n;
          requestUpdate();
        }
        return;
      case Screen::MorningEdition:
        if (!morningEditions.empty()) {
          const int n = static_cast<int>(morningEditions.size());
          morningSel = (morningSel + 1) % n;
          refreshMorningHeadlines();
          requestUpdate();
        }
        return;
      case Screen::HighlightsView: {
        constexpr size_t kStep = 420u;
        if (highlightsOffset + kStep < highlightsContent.size()) {
          highlightsOffset += kStep;
          while (highlightsOffset < highlightsContent.size() &&
                 inkcards::isUtf8Continuation(static_cast<unsigned char>(highlightsContent[highlightsOffset]))) {
            ++highlightsOffset;
          }
          requestUpdate();
        }
        return;
      }
      case Screen::SleepManager: {
        const int artN = SleepActivity::artCount();
        if (artN > 0) sleepMgrSel = (sleepMgrSel + 1) % artN;
        requestUpdate();
        return;
      }
      case Screen::Diagnostics:
        prefs.refreshCadenceIdx = static_cast<uint8_t>((prefs.refreshCadenceIdx + 1u) % 4u);
        savePrefs();
        return requestUpdate();
      default:
        break;
    }
  }

  const int slot = releasedSlotFor(mappedInput);
  if (slot < 0) return;

  switch (screen) {
    case Screen::BookInspector:
      if (slot == 0) return show(inspectorReturnScreen);
      if (slot == 1) {
        if (!inspectorItem.path.empty()) activityManager.goToReader(inspectorItem.path);
        return;
      }
      if (slot == 2) {
        bool nowQ = false;
        (void)x4c::toggleUpNextPath(inspectorItem.path, nowQ);
        inspectorItem.upNext = nowQ;
        for (auto& s : shelfItems) {
          if (s.path == inspectorItem.path) s.upNext = nowQ;
        }
        for (auto& s : shelfVisible) {
          if (s.path == inspectorItem.path) s.upNext = nowQ;
        }
        return requestUpdate();
      }
      {
        const uint8_t nextStars = (inspectorItem.rating == 0u) ? 5u : static_cast<uint8_t>(inspectorItem.rating - 1u);
        applyInspectorRating(nextStars);
        return requestUpdate();
      }

    case Screen::ReadShelf:
      if (slot == 0) return returnFromSubScreen();
      if (slot == 1 && shelfSuppressSelectRelease) {
        shelfSuppressSelectRelease = false;
        return;
      }
      if (slot == 2) {
        shelfFilterMode = static_cast<uint8_t>((shelfFilterMode + 1u) % 3u);
        rebuildShelfView();
        return requestUpdate();
      }
      if (slot == 3) {
        (void)activityManager.goToLibrary();
        return;
      }
      if (shelfVisible.empty()) return;
      s_lastShelfSel = shelfSel;
      activityManager.goToReader(shelfVisible[static_cast<size_t>(shelfSel)].path);
      return;

    case Screen::MorningEdition:
      if (slot == 0) return returnFromSubScreen();
      if (slot == 1) {
        if (!morningEditions.empty() && morningSel >= 0 &&
            morningSel < static_cast<int>(morningEditions.size())) {
          const auto& selEd = morningEditions[static_cast<size_t>(morningSel)];
          markMorningEditionSeen(selEd.dateIso);
          activityManager.goToReader(selEd.fullPath);
        }
        return;
      }
      if (!morningEditions.empty()) {
        const int n = static_cast<int>(morningEditions.size());
        morningSel = (morningSel + (slot == 2 ? n - 1 : 1)) % n;
        refreshMorningHeadlines();
      }
      return requestUpdate();

    case Screen::HighlightsView: {
      constexpr size_t kStep = 420u;
      if (slot == 0) return returnFromSubScreen();
      if (slot == 1) {
        if (highlightsOffset == 0u) return;
        highlightsOffset = 0u;
        return requestUpdate();
      }
      const size_t prev = highlightsOffset;
      if (slot == 2) {
        highlightsOffset = highlightsOffset >= kStep ? (highlightsOffset - kStep) : 0u;
        while (highlightsOffset > 0u &&
               inkcards::isUtf8Continuation(static_cast<unsigned char>(highlightsContent[highlightsOffset]))) {
          --highlightsOffset;
        }
      } else if (highlightsOffset + kStep < highlightsContent.size()) {
        highlightsOffset += kStep;
        while (highlightsOffset < highlightsContent.size() &&
               inkcards::isUtf8Continuation(static_cast<unsigned char>(highlightsContent[highlightsOffset]))) {
          ++highlightsOffset;
        }
      }
      if (highlightsOffset == prev) return;
      return requestUpdate();
    }

    case Screen::FieldNotesView: {
      constexpr size_t kStep = 420u;
      if (fieldNoteOpen) {
        if (slot == 0 || slot == 1) {
          fieldNoteOpen = false;
          return requestUpdate();
        }
        const size_t prev = fieldNoteOffset;
        if (slot == 2) {
          fieldNoteOffset = fieldNoteOffset >= kStep ? (fieldNoteOffset - kStep) : 0u;
          while (fieldNoteOffset > 0u &&
                 inkcards::isUtf8Continuation(static_cast<unsigned char>(fieldNoteContent[fieldNoteOffset]))) {
            --fieldNoteOffset;
          }
        } else if (fieldNoteOffset + kStep < fieldNoteContent.size()) {
          fieldNoteOffset += kStep;
          while (fieldNoteOffset < fieldNoteContent.size() &&
                 inkcards::isUtf8Continuation(static_cast<unsigned char>(fieldNoteContent[fieldNoteOffset]))) {
            ++fieldNoteOffset;
          }
        }
        if (fieldNoteOffset == prev) return;
        return requestUpdate();
      }
      if (slot == 0) return returnFromSubScreen();
      if (fieldNotes.empty()) return;
      if (slot == 1) {
        openSelectedFieldNote();
        return requestUpdate();
      }
      const int n = static_cast<int>(fieldNotes.size());
      fieldNoteSel = (fieldNoteSel + (slot == 2 ? n - 1 : 1)) % n;
      return requestUpdate();
    }

    case Screen::RatingsLog:
      if (ratingPickerOpen && !ratingsLog.empty()) {
        const auto& le = ratingsLog[static_cast<size_t>(ratingsSel)];
        const bool hasPath = !le.path.empty();
        const int optCount = hasPath ? 8 : 6;
        if (slot == 0) {
          ratingPickerOpen = false;
          return requestUpdate();
        }
        if (slot == 1) {
          if (ratingPickerSel >= 0 && ratingPickerSel <= 4) {
            applySelectedRating(static_cast<uint8_t>(5 - ratingPickerSel));
          } else if (ratingPickerSel == 5) {
            applySelectedRating(0u);
          } else if (ratingPickerSel == 6 && hasPath) {
            const std::string pth = le.path;
            ratingPickerOpen = false;
            activityManager.goToReader(pth);
            return;
          } else if (ratingPickerSel == 7 && hasPath) {
            ShelfItem si;
            si.path = le.path;
            si.title = le.title;
            si.bookHash = le.parentHash != 0u ? le.parentHash : le.bookHash;
            si.progress = le.progress;
            si.minutes = le.minutes;
            si.rating = le.rating;
            si.omniDone = le.omniDone;
            si.omniTotal = le.omniTotal;
            si.activeOmniPart = le.omniPart;
            ratingPickerOpen = false;
            openBookInspector(si, Screen::RatingsLog);
            return;
          }
          return requestUpdate();
        }
        ratingPickerSel = (ratingPickerSel + (slot == 2 ? optCount - 1 : 1)) % optCount;
        return requestUpdate();
      }
      if (slot == 0) return returnFromSubScreen();
      if (ratingsLog.empty()) return;
      if (slot == 1) {
        const uint8_t cur = ratingsLog[static_cast<size_t>(ratingsSel)].rating;
        ratingPickerSel = (cur >= 1u && cur <= 5u) ? static_cast<int>(5u - cur) : 0;
        ratingPickerOpen = true;
        return requestUpdate();
      }
      {
        const int n = static_cast<int>(ratingsLog.size());
        ratingsSel = (ratingsSel + (slot == 2 ? n - 1 : 1)) % n;
      }
      return requestUpdate();

    case Screen::SleepManager: {
      if (slot == 0) return returnFromSubScreen();
      if (slot == 1) {
        const uint16_t bit = static_cast<uint16_t>(1u << static_cast<unsigned>(sleepMgrSel));
        const uint16_t nextMask = static_cast<uint16_t>(prefs.sleepArtMask ^ bit);
        const uint16_t finalMask = (nextMask & inkcards::kSleepArtFullMask) == 0u
                                       ? bit
                                       : static_cast<uint16_t>(nextMask & inkcards::kSleepArtFullMask);
        if (finalMask == prefs.sleepArtMask) return;
        prefs.sleepArtMask = finalMask;
        SleepActivity::setSleepMask(prefs.sleepArtMask);
        savePrefs();
      } else if (slot == 2) {
        if (prefs.sleepPolarityMode == inkcards::kSleepModePin &&
            prefs.pinnedSleepSlot == static_cast<uint8_t>(sleepMgrSel)) {
          prefs.sleepPolarityMode = inkcards::kSleepModeCycle;
          prefs.pinnedSleepSlot = inkcards::kSleepSlotUnpinned;
        } else {
          prefs.sleepPolarityMode = inkcards::kSleepModePin;
          prefs.pinnedSleepSlot = static_cast<uint8_t>(sleepMgrSel);
        }
        SleepActivity::setSleepPolarityMode(prefs.sleepPolarityMode);
        SleepActivity::setPinnedArt(prefs.pinnedSleepSlot);
        savePrefs();
      } else {
        sleepPreviewIdx = sleepMgrSel;
        forceFullRefreshNext = true;
        return show(Screen::SleepGallery);
      }
      return requestUpdate();
    }

    case Screen::SleepGallery: {
      const int artN = SleepActivity::artCount();
      if (slot == 0) return show(Screen::SleepManager);
      if (slot == 1) {
        SleepActivity::setArtIndex(static_cast<uint8_t>(sleepPreviewIdx));
        prefs.sleepPolarityMode = inkcards::kSleepModePin;
        prefs.pinnedSleepSlot = static_cast<uint8_t>(sleepPreviewIdx);
        SleepActivity::setSleepPolarityMode(prefs.sleepPolarityMode);
        SleepActivity::setPinnedArt(prefs.pinnedSleepSlot);
        savePrefs();
        return show(Screen::SleepManager);
      }
      sleepPreviewIdx = (sleepPreviewIdx + (slot == 2 ? artN - 1 : 1)) % artN;
      forceFullRefreshNext = true;
      return requestUpdate();
    }

    case Screen::Diagnostics:
      if (slot == 0) return returnFromSubScreen();
      if (slot == 1) {
        runSelfTest();
      } else if (slot == 2) {
        prefs.themeId = (prefs.themeId == 1u) ? 0u : 1u;
        SETTINGS.screenInverted = (prefs.themeId == 1u) ? 1 : 0;
        savePrefs();
        forceFullRefreshNext = true;
      } else {
        forceFullRefreshNext = true;
      }
      return requestUpdate();
  }
}

void GamesActivity::render(RenderLock&&) {
  const auto p = x4c::makePalette(prefs.themeId);
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  const int footerH = (screen == Screen::ReadShelf) ? 52 : UITheme::getInstance().getMetrics().buttonHintsHeight;
  const int pad = x4c::kEdgeMargin;
  const int innerW = screenW - 2 * pad;
  const char* hint[4] = {"", "", "", ""};
  auto set = [&hint](const char* a, const char* b, const char* c, const char* d) {
    hint[0] = a, hint[1] = b, hint[2] = c, hint[3] = d;
  };

  if (screen == Screen::SleepGallery) {
    display.setInverted(false);
    const bool isPort = SleepActivity::isArtPortrait(static_cast<uint8_t>(sleepPreviewIdx));
    const auto prevOrientation = renderer.getOrientation();
    renderer.setOrientation(isPort ? GfxRenderer::Orientation::Portrait
                                   : GfxRenderer::Orientation::LandscapeCounterClockwise);
    SleepActivity::drawArt(renderer, static_cast<uint8_t>(sleepPreviewIdx));
    const int gw = renderer.getScreenWidth();
    const int gh = renderer.getScreenHeight();
    const int sn = sleepPreviewIdx + 1;
    const std::string tag = (sn < 10 ? "0" : "") + std::to_string(sn) + "/" +
                            std::to_string(SleepActivity::artCount()) + "  " +
                            SleepActivity::artName(static_cast<uint8_t>(sleepPreviewIdx));
    renderer.fillRect(0, 0, gw, 36, p.bg);
    renderer.fillRect(0, 35, gw, 1, p.ink);
    renderer.drawCenteredText(SMALL_FONT_ID, 10, tag.c_str(), p.ink, EpdFontFamily::BOLD);
    const char* galFoot[4] = {"Back", "Pin", "Prev", "Next"};
    x4c::drawFooterBar(renderer, gw, gh, footerH, galFoot, p, SMALL_FONT_ID);
    renderer.displayBuffer(HalDisplay::HALF_REFRESH);
    ++fullRefreshes;
    renderer.setOrientation(prevOrientation);
    return;
  }

  display.setInverted(false);
  renderer.clearScreen(p.bgByte);
  int y = x4c::kHeaderH + 16;

  switch (screen) {
    case Screen::FieldNotesView: {
      if (fieldNoteOpen && fieldNoteSel >= 0 && fieldNoteSel < static_cast<int>(fieldNotes.size())) {
        const auto& note = fieldNotes[static_cast<size_t>(fieldNoteSel)];
        x4c::drawStatusBar(renderer, screenW, "NOTES", note.name.c_str(), nullptr, nullptr, false, 0u, p,
                           UI_10_FONT_ID, SMALL_FONT_ID);
        const int lh = renderer.getLineHeight(UI_10_FONT_ID);
        const std::string slice = fieldNoteOffset < fieldNoteContent.size()
                                      ? inkcards::utf8Truncate(fieldNoteContent.substr(fieldNoteOffset), 900u)
                                      : "";
        const auto lines = renderer.wrappedText(UI_10_FONT_ID, slice.c_str(), innerW, 24);
        for (const auto& ln : lines) {
          if (y + lh > screenH - footerH - 12) break;
          renderer.drawText(UI_10_FONT_ID, pad, y, ln.c_str(), p.ink);
          y += lh;
        }
        set("Back", "List", "Prev", "Next");
        break;
      }
      x4c::drawStatusBar(renderer, screenW, "SYSTEM", "// NOTES", nullptr, nullptr, false, 0u, p,
                         UI_10_FONT_ID, SMALL_FONT_ID);
      if (fieldNotes.empty()) {
        x4c::drawCardFrame(renderer, pad, y + 12, innerW, 110, p, false);
        renderer.drawCenteredText(UI_10_FONT_ID, y + 40, "No field notes yet", p.ink, EpdFontFamily::BOLD);
        renderer.drawCenteredText(SMALL_FONT_ID, y + 72, "Add .md or .txt files to /notes/", p.ink);
        set("Back", "", "", "");
        break;
      }
      const int rowH = 52;
      const int first = (fieldNoteSel / 10) * 10;
      for (int i = first; i < static_cast<int>(fieldNotes.size()) && i < first + 10; ++i) {
        x4c::drawIndexRow(renderer, pad, y, innerW, rowH, i + 1, fieldNotes[static_cast<size_t>(i)].name.c_str(),
                          nullptr, i == fieldNoteSel, p, UI_10_FONT_ID, SMALL_FONT_ID);
        y += rowH;
      }
      set("Back", "Open", "Up", "Down");
      break;
    }

    case Screen::RatingsLog: {
      if (ratingPickerOpen && ratingsSel >= 0 && ratingsSel < static_cast<int>(ratingsLog.size())) {
        const auto& le = ratingsLog[static_cast<size_t>(ratingsSel)];
        const bool hasPath = !le.path.empty();
        std::string partTag;
        if (le.omniPart >= 1u && le.omniTotal >= 2u) {
          partTag = "P" + std::to_string(static_cast<unsigned>(le.omniPart)) + "/" +
                    std::to_string(static_cast<unsigned>(le.omniTotal));
        }
        x4c::drawStatusBar(renderer, screenW, "SYSTEM", "// RATE BOOK", nullptr,
                           partTag.empty() ? nullptr : partTag.c_str(), false, 0u, p,
                           UI_10_FONT_ID, SMALL_FONT_ID);
        const auto tLines = renderer.wrappedText(UI_12_FONT_ID, le.title.c_str(), innerW - 28, 2);
        const int cardH = (tLines.size() > 1u) ? 112 : 96;
        x4c::drawCardFrame(renderer, pad, y, innerW, cardH, p, false);
        int ty = y + 14;
        const int tLh = renderer.getLineHeight(UI_12_FONT_ID);
        for (const auto& ln : tLines) {
          renderer.drawText(UI_12_FONT_ID, pad + 14, ty, ln.c_str(), p.ink, EpdFontFamily::BOLD);
          ty += tLh;
        }
        std::string subTxt;
        if (le.omniPart >= 1u && le.omniTotal >= 2u) {
          subTxt = "Omnibus Part " + std::to_string(static_cast<unsigned>(le.omniPart)) + " of " +
                   std::to_string(static_cast<unsigned>(le.omniTotal));
        } else if (le.rating >= 1u && le.rating <= 5u) {
          subTxt = "Current rating: " + std::to_string(static_cast<unsigned>(le.rating)) + "/5 stars";
        } else {
          subTxt = "Select a rating (1-5 stars)";
        }
        const int subY = std::max(y + 52, ty + 4);
        renderer.drawText(SMALL_FONT_ID, pad + 14, subY, subTxt.c_str(), p.ink);
        y += cardH + 12;

        static const char* const kRateLabels[8] = {
            "5 Stars", "4 Stars", "3 Stars", "2 Stars", "1 Star", "Clear Rating", "Open Book", "Inspect Book",
        };
        static const char* const kRateBadges[8] = {
            "*****", "****", "***", "**", "*", "--", "READ", "INFO",
        };
        const int optCount = hasPath ? 8 : 6;
        const int rowH = 48;
        for (int i = 0; i < optCount; ++i) {
          x4c::drawIndexRow(renderer, pad, y, innerW, rowH, i + 1, kRateLabels[i], kRateBadges[i],
                            i == ratingPickerSel, p, UI_10_FONT_ID, SMALL_FONT_ID);
          y += rowH;
        }
        set("Back", ratingPickerSel == 6 ? "Open" : (ratingPickerSel == 7 ? "Inspect" : "Save"), "Up", "Down");
        break;
      }
      std::string countTag = std::to_string(ratingsLog.size());
      x4c::drawStatusBar(renderer, screenW, "SYSTEM", "// RATINGS", nullptr, countTag.c_str(), false, 0u, p,
                         UI_10_FONT_ID, SMALL_FONT_ID);
      if (ratingsLog.empty()) {
        x4c::drawCardFrame(renderer, pad, y + 12, innerW, 110, p, false);
        renderer.drawCenteredText(UI_10_FONT_ID, y + 40, "No rated or finished books", p.ink, EpdFontFamily::BOLD);
        renderer.drawCenteredText(SMALL_FONT_ID, y + 72, "Hold a book in 01 BOOKS to rate or finish.", p.ink);
        set("Back", "", "", "");
        break;
      }
      const int rowH = 54;
      const int first = (ratingsSel / 10) * 10;
      for (int i = first; i < static_cast<int>(ratingsLog.size()) && i < first + 10; ++i) {
        const auto& le = ratingsLog[static_cast<size_t>(i)];
        std::string badge;
        if (le.rating >= 1u && le.rating <= 5u) badge += std::to_string(le.rating) + "* ";
        if (le.omniPart >= 1u && le.omniTotal >= 2u) {
          badge += "P" + std::to_string(static_cast<unsigned>(le.omniPart)) + "/" +
                   std::to_string(static_cast<unsigned>(le.omniTotal)) + " ";
        } else if (le.omniTotal >= 2u) {
          badge += std::to_string(le.omniDone) + "/" + std::to_string(le.omniTotal) + " ";
        } else if (le.finished) {
          badge += "DONE ";
        }
        if (le.minutes == 0u) {
          badge += "<1m";
        } else {
          if (le.minutesEstimated) badge += "~";
          badge += inkcards::ReadingStats::formatDuration(le.minutes);
        }
        x4c::drawIndexRow(renderer, pad, y, innerW, rowH, i + 1, le.title.c_str(), badge.c_str(),
                          i == ratingsSel, p, UI_10_FONT_ID, SMALL_FONT_ID);
        y += rowH;
      }
      set("Back", "Rate", "Up", "Down");
      break;
    }

    case Screen::MorningEdition: {
      std::string countBadge;
      if (morningEditions.size() > 1u) {
        countBadge = std::to_string(morningSel + 1) + "/" + std::to_string(morningEditions.size());
      }
      x4c::drawStatusBar(renderer, screenW, "PRESS", "// MORNING ED.",
                         countBadge.empty() ? nullptr : countBadge.c_str(), nullptr, true,
                         powerManager.getBatteryPercentage(), p, UI_10_FONT_ID, SMALL_FONT_ID);
      if (morningEditions.empty()) {
        renderer.drawText(UI_10_FONT_ID, pad, y + 24, "No editions found on SD.", p.ink, EpdFontFamily::BOLD);
        renderer.drawText(SMALL_FONT_ID, pad, y + 54, "Drop Morning_Edition_YYYY-MM-DD.epub into /MorningEdition/",
                          p.ink, EpdFontFamily::REGULAR);
        set("Back", "", "", "");
        break;
      }
      y = x4c::kHeaderH + 8;
      const int rowH = 38;
      const int maxRows = 2;
      const int start = morningSel >= maxRows ? (morningSel - maxRows + 1) : 0;
      for (int i = start; i < static_cast<int>(morningEditions.size()) && i < start + maxRows; ++i) {
        const auto& ed = morningEditions[static_cast<size_t>(i)];
        const char* badge = (i == 0) ? "LATEST" : (ed.archived ? "ARCH" : "ISSUE");
        x4c::drawIndexRow(renderer, pad, y, innerW, rowH, i + 1, ed.label.c_str(), badge, i == morningSel, p,
                          UI_10_FONT_ID, SMALL_FONT_ID);
        y += rowH;
      }

      const auto& selEd = morningEditions[static_cast<size_t>(morningSel)];
      const int pressLh = renderer.getLineHeight(PRESS_FONT_ID);
      const int pressStep = pressLh;
      const int smallLh = renderer.getLineHeight(SMALL_FONT_ID);
      const int ui10Lh = renderer.getLineHeight(UI_10_FONT_ID);
      const int ui12Lh = renderer.getLineHeight(UI_12_FONT_ID);

      // SD-streamed engraved broadsheet stack plate (448x608) with spotless cleared printing bed
      // (29,83)-(384,548) matching tools/build_press_plates.py & tools/sim/verify_bitter_ui.py.
      constexpr int kPlateW = 448;
      constexpr int kPlateH = 608;
      constexpr int kBedX0 = 29;
      constexpr int kBedY0 = 83;
      constexpr int kBedX1 = 384;
      constexpr int kBedY1 = 548;
      const int plateX = (screenW - kPlateW) / 2;  // 16
      const int plateY = 136;
      const char* paperPath =
          p.night ? "/screensavers/morning_paper.bin" : "/screensavers/light/morning_paper.bin";
      const bool drewPaperPlate =
          x4c::streamPlateBin(renderer, paperPath, plateX, plateY, kPlateW, kPlateH, p.ink, p.night);

      int cardX = plateX;
      int cardY = plateY;
      int cardW = kPlateW;
      int cardH = kPlateH;
      int innerX = plateX + kBedX0 + 4;
      int innerCardW = (kBedX1 - kBedX0) - 8;  // 347
      int earY = plateY + kBedY0;
      int bedBottomY = plateY + kBedY1 - 4;
      int foldX0 = plateX + kBedX0 + 2;
      int foldX1 = plateX + kBedX1 - 2;

      if (!drewPaperPlate) {
        // Fallback procedural 3-sheet fanned stack when SD plate is missing.
        cardX = 20;
        cardY = y + 8;
        cardW = screenW - 2 * cardX - 8;
        cardH = std::max(300, screenH - footerH - cardY - 18);
        for (int sx = cardX + 9; sx < cardX + 9 + cardW; ++sx) {
          for (int sy = cardY + cardH + 6; sy < cardY + cardH + 9; ++sy) {
            if (((sx + sy) & 1) == 0) renderer.drawPixel(sx, sy, p.ink);
          }
        }
        for (int sy = cardY + 9; sy < cardY + cardH + 9; ++sy) {
          for (int sx = cardX + cardW + 6; sx < cardX + cardW + 9; ++sx) {
            if (((sx + sy) & 1) == 0) renderer.drawPixel(sx, sy, p.ink);
          }
        }
        renderer.fillRect(cardX + 6, cardY + 6, cardW, cardH, p.bg);
        renderer.drawRect(cardX + 6, cardY + 6, cardW, cardH, 1, p.ink);
        renderer.fillRect(cardX + 3, cardY + 3, cardW, cardH, p.bg);
        renderer.drawRect(cardX + 3, cardY + 3, cardW, cardH, 1, p.ink);
        renderer.fillRect(cardX, cardY, cardW, cardH, p.bg);
        renderer.drawRect(cardX, cardY, cardW, cardH, 2, p.ink);

        innerX = cardX + 12;
        innerCardW = cardW - 24;
        renderer.fillRect(innerX, cardY + 11, innerCardW, 3, p.ink);
        renderer.fillRect(innerX, cardY + 16, innerCardW, 1, p.ink);
        earY = cardY + 20;
        bedBottomY = cardY + cardH - 10;
        foldX0 = cardX + 2;
        foldX1 = cardX + cardW - 2;
      }

      // Framed front-page ear boxes in crisp 6pt Bitter + centered diamond printer ornament
      const int earH = pressLh + 2;
      const char* leftEar = "TUCSON, AZ";
      const int lEarTw = renderer.getTextWidth(PRESS_FONT_ID, leftEar);
      const int lEarW = lEarTw + 10;
      renderer.drawRect(innerX, earY, lEarW, earH, 1, p.ink);
      renderer.drawText(PRESS_FONT_ID, innerX + 5, earY + 1, leftEar, p.ink);

      const uint16_t doy = x4c::morningEditionDayOfYear(selEd.dateIso);
      std::string rightEar = selEd.archived ? "ARCHIVE" : (morningSel == 0 ? "FINAL ED." : "DAILY ED.");
      if (doy > 0u) rightEar = "NO. " + std::to_string(doy) + " · " + (selEd.archived ? "ARCH" : "FINAL");
      const int rEarTw = renderer.getTextWidth(PRESS_FONT_ID, rightEar.c_str());
      const int rEarW = rEarTw + 10;
      const int rEarX = innerX + innerCardW - rEarW;
      renderer.drawRect(rEarX, earY, rEarW, earH, 1, p.ink);
      renderer.drawText(PRESS_FONT_ID, rEarX + 5, earY + 1, rightEar.c_str(), p.ink);

      const int earGapL = innerX + lEarW + 8;
      const int earGapR = rEarX - 8;
      if (earGapR - earGapL >= 28) {
        const int earCx = (earGapL + earGapR) / 2;
        const int earCy = earY + earH / 2;
        renderer.fillRect(earGapL, earCy, std::max(4, earCx - earGapL - 8), 1, p.ink);
        drawPrinterDiamond(renderer, earCx, earCy, 3, p.ink);
        renderer.fillRect(earCx + 9, earCy, std::max(4, earGapR - (earCx + 9)), 1, p.ink);
      }

      // Broadsheet masthead flanked by diamond ornaments
      const int mastY = earY + earH + 1;
      const char* mastText = "THE MORNING EDITION";
      const int mastW = renderer.getTextWidth(UI_12_FONT_ID, mastText, EpdFontFamily::BOLD);
      const int mastX = innerX + std::max(0, (innerCardW - mastW) / 2);
      renderer.drawText(UI_12_FONT_ID, mastX, mastY, mastText, p.ink, EpdFontFamily::BOLD);
      if (mastX - innerX >= 18) {
        drawPrinterDiamond(renderer, mastX - 10, mastY + ui12Lh / 2, 3, p.ink);
        drawPrinterDiamond(renderer, mastX + mastW + 10, mastY + ui12Lh / 2, 3, p.ink);
      }

      // Double-ruled dateline folio strip (1px top, thick-thin 2px+1px bottom)
      const int dlRuleY = mastY + ui12Lh + 1;
      renderer.fillRect(innerX, dlRuleY, innerCardW, 1, p.ink);
      std::string dlText = cachedEdDateline;
      if (dlText.empty()) {
        dlText = selEd.label;
        if (cachedEdStoryCount > 0) dlText += "  ·  " + std::to_string(cachedEdStoryCount) + " STORIES";
      }
      const std::string dlShown = renderer.truncatedText(PRESS_FONT_ID, dlText.c_str(), innerCardW - 8);
      const int dlW = renderer.getTextWidth(PRESS_FONT_ID, dlShown.c_str());
      renderer.drawText(PRESS_FONT_ID, innerX + std::max(0, (innerCardW - dlW) / 2), dlRuleY + 2, dlShown.c_str(),
                        p.ink);
      const int dlBotY = dlRuleY + pressLh + 3;
      renderer.fillRect(innerX, dlBotY, innerCardW, 2, p.ink);
      renderer.fillRect(innerX, dlBotY + 3, innerCardW, 1, p.ink);

      int curY = dlBotY + 6;
      const std::string wxClean = x4c::stripMorningWeatherCity(cachedEdWeather);
      if (!wxClean.empty()) {
        const std::string wxShown = renderer.truncatedText(PRESS_FONT_ID, wxClean.c_str(), innerCardW - 40);
        const int wxW = renderer.getTextWidth(PRESS_FONT_ID, wxShown.c_str());
        const int wxX = innerX + std::max(0, (innerCardW - wxW) / 2);
        renderer.drawText(PRESS_FONT_ID, wxX, curY, wxShown.c_str(), p.ink);
        if (wxX - innerX >= 22) {
          const int wxMidY = curY + pressLh / 2;
          renderer.fillRect(wxX - 20, wxMidY, 14, 1, p.ink);
          renderer.fillRect(wxX + wxW + 6, wxMidY, 14, 1, p.ink);
        }
        curY += pressLh + 2;
        renderer.fillRect(innerX, curY, innerCardW, 1, p.ink);
        curY += 5;
      } else {
        curY += 2;
      }

      const int hCount = static_cast<int>(cachedHeadlines.size());
      if (hCount > 0) {
        // Refined editorial kicker box (1px frame + 3px left accent bar, light interior) + wire credit
        const int kickerH = pressLh + 2;
        const int kTw = renderer.getTextWidth(PRESS_FONT_ID, "LEAD STORY");
        const int kBoxW = kTw + 14;
        renderer.drawRect(innerX, curY, kBoxW, kickerH, 1, p.ink);
        renderer.fillRect(innerX, curY, 3, kickerH, p.ink);
        renderer.drawText(PRESS_FONT_ID, innerX + 8, curY + 1, "LEAD STORY", p.ink);

        std::string rightCredit = cachedEdKicker;
        if (rightCredit.empty() && cachedEdStoryCount > 0) {
          rightCredit = std::to_string(cachedEdStoryCount) + " ITEMS";
        }
        if (!rightCredit.empty()) {
          const int availCrW = innerCardW - kBoxW - 10;
          if (availCrW > 40) {
            const std::string crShown = renderer.truncatedText(PRESS_FONT_ID, rightCredit.c_str(), availCrW);
            const int crW = renderer.getTextWidth(PRESS_FONT_ID, crShown.c_str());
            renderer.drawText(PRESS_FONT_ID, innerX + innerCardW - crW, curY + 1, crShown.c_str(), p.ink);
          }
        }
        curY += kickerH + 4;

        // Lead headline (Bitter 10pt Bold, tight editorial leading)
        const int leadStep = std::max(22, ui10Lh - 1);
        const int targetFoldY = drewPaperPlate ? (plateY + 295) : (curY + 100);
        const auto leadLines =
            renderer.wrappedText(UI_10_FONT_ID, cachedHeadlines[0].c_str(), innerCardW, 3);
        for (const auto& ln : leadLines) {
          if (curY + leadStep > targetFoldY - 4) break;
          renderer.drawText(UI_10_FONT_ID, innerX, curY, ln.c_str(), p.ink, EpdFontFamily::BOLD);
          curY += leadStep;
        }

        // Real lead-deck excerpt right above the fold (1 or 2 lines of crisp 6pt Bitter)
        if (!cachedEdLeadDeck.empty()) {
          const int availDeckH = targetFoldY - (curY + 2);
          const int deckMaxLines = (availDeckH >= 29) ? 2 : (availDeckH >= 16 ? 1 : 0);
          if (deckMaxLines > 0) {
            curY += 2;
            const auto deckLines = renderer.wrappedText(PRESS_FONT_ID, cachedEdLeadDeck.c_str(), innerCardW, deckMaxLines);
            for (const auto& dln : deckLines) {
              if (curY + 14 > targetFoldY - 1) break;
              renderer.drawText(PRESS_FONT_ID, innerX, curY, dln.c_str(), p.ink);
              curY += 14;
            }
          }
        }

        // Horizontal paper fold crease aligned directly with plate fold notches (plateY + 295 = 431)
        const int maxFoldY = bedBottomY - 180;
        const int foldY = std::min(maxFoldY, drewPaperPlate ? std::max(curY + 3, plateY + 295) : (curY + 6));
        for (int fx = foldX0; fx < foldX1; fx += 7) {
          const int segW = std::min(3, foldX1 - fx);
          renderer.fillRect(fx, foldY, segW, 1, p.ink);
        }
        for (int fx = foldX0 + 2; fx < foldX1; fx += 4) {
          renderer.drawPixel(fx, foldY + 2, p.ink);
        }
        curY = foldY + 6;

        // Below-the-fold 2-column broadsheet grid (54% briefing / 46% stoic & directory)
        const int bodyH = bedBottomY - curY;
        if (bodyH >= 48) {
          const bool hasRightRail = (!cachedEdStoic.empty() || !cachedEdSections.empty());
          const int colGap = hasRightRail ? 12 : 0;
          const int leftColW = hasRightRail ? ((innerCardW - colGap) * 54 / 100) : innerCardW;
          const int rightColX = innerX + leftColW + colGap;
          const int rightColW = innerCardW - leftColW - colGap;

          // Left column: THE BRIEFING (8pt header + up to 4 stories in crisp 6pt Bitter)
          renderer.drawText(SMALL_FONT_ID, innerX, curY, "THE BRIEFING", p.ink);
          renderer.fillRect(innerX, curY + smallLh + 1, leftColW, 2, p.ink);
          renderer.fillRect(innerX, curY + smallLh + 4, leftColW, 1, p.ink);
          int ly = curY + smallLh + 9;
          const int maxBriefLines = 3;
          for (int hi = 1; hi < hCount && hi <= 4; ++hi) {
            const auto bLines =
                renderer.wrappedText(PRESS_FONT_ID, cachedHeadlines[static_cast<size_t>(hi)].c_str(),
                                     leftColW - 10, maxBriefLines);
            if (bLines.empty()) continue;
            const int minNeededH = std::min(2, static_cast<int>(bLines.size())) * pressStep;
            if (ly + minNeededH > bedBottomY) break;
            drawPrinterDiamond(renderer, innerX + 3, ly + pressLh / 2, 2, p.ink);
            for (const auto& bln : bLines) {
              if (ly + pressStep > bedBottomY) break;
              renderer.drawText(PRESS_FONT_ID, innerX + 10, ly, bln.c_str(), p.ink);
              ly += pressStep;
            }
            if (hi < hCount - 1 && hi < 4 && ly + 10 + pressStep * 2 <= bedBottomY) {
              ly += 4;
              const int dashW = std::max(28, (leftColW * 36) / 100);
              renderer.fillRect(innerX + (leftColW - dashW) / 2, ly, dashW, 1, p.ink);
              ly += 5;
            }
          }

          if (hasRightRail && rightColW >= 80) {
            // Vertical column rule
            renderer.fillRect(innerX + leftColW + colGap / 2, curY, 1, bodyH, p.ink);
            int ry = curY;
            const int secRowStep = pressLh;
            const int insideReserve = cachedEdSections.empty()
                                          ? 0
                                          : (smallLh + 7 + static_cast<int>(cachedEdSections.size()) * secRowStep + 4);

            if (!cachedEdStoic.empty()) {
              const int boxInnerW = rightColW - 12;
              const auto sTitleLines = renderer.wrappedText(PRESS_FONT_ID, cachedEdStoic.c_str(), boxInnerW, 2);
              const bool showAttr = !cachedEdStoicAttr.empty();
              const int attrH = showAttr ? pressStep : 0;
              const int baseBoxH = (smallLh + 5) + 4 + static_cast<int>(sTitleLines.size()) * pressStep + attrH + 5;
              std::vector<std::string> qLines;
              int qH = 0;
              if (!cachedEdStoicQuote.empty() && ry + baseBoxH + pressStep * 2 + 4 + insideReserve <= bedBottomY) {
                qLines = renderer.wrappedText(PRESS_FONT_ID, cachedEdStoicQuote.c_str(), boxInnerW, 2);
                if (!qLines.empty()) qH = static_cast<int>(qLines.size()) * pressStep + 4;
              } else if (!cachedEdStoicQuote.empty() && ry + baseBoxH + pressStep + 4 + insideReserve <= bedBottomY) {
                qLines = renderer.wrappedText(PRESS_FONT_ID, cachedEdStoicQuote.c_str(), boxInnerW, 1);
                if (!qLines.empty()) qH = static_cast<int>(qLines.size()) * pressStep + 4;
              }
              const int boxH = baseBoxH + qH;
              if (ry + boxH <= bedBottomY - 4) {
                // Double-bordered light-header DAILY STOIC editorial card
                renderer.drawRect(rightColX, ry, rightColW, boxH, 1, p.ink);
                renderer.drawRect(rightColX + 2, ry + 2, rightColW - 4, boxH - 4, 1, p.ink);
                const char* stoicHdr = "DAILY STOIC";
                const int shW = renderer.getTextWidth(SMALL_FONT_ID, stoicHdr);
                renderer.drawText(SMALL_FONT_ID, rightColX + std::max(4, (rightColW - shW) / 2), ry + 3, stoicHdr,
                                  p.ink);
                renderer.fillRect(rightColX + 5, ry + smallLh + 3, rightColW - 10, 1, p.ink);
                int sy = ry + smallLh + 7;
                for (const auto& sln : sTitleLines) {
                  renderer.drawText(PRESS_FONT_ID, rightColX + 6, sy, sln.c_str(), p.ink);
                  sy += pressStep;
                }
                if (!qLines.empty()) {
                  sy += 1;
                  renderer.fillRect(rightColX + 20, sy, std::max(24, rightColW - 40), 1, p.ink);
                  sy += 3;
                  for (const auto& qln : qLines) {
                    renderer.drawText(PRESS_FONT_ID, rightColX + 6, sy, qln.c_str(), p.ink);
                    sy += pressStep;
                  }
                }
                if (showAttr) {
                  const std::string attrShown = renderer.truncatedText(PRESS_FONT_ID, cachedEdStoicAttr.c_str(), boxInnerW);
                  const int aw = renderer.getTextWidth(PRESS_FONT_ID, attrShown.c_str());
                  renderer.drawText(PRESS_FONT_ID, rightColX + rightColW - 6 - aw, sy, attrShown.c_str(), p.ink);
                }
                ry += boxH + 6;
              }
            }
            if (!cachedEdSections.empty() && ry + smallLh + secRowStep <= bedBottomY) {
              renderer.drawText(SMALL_FONT_ID, rightColX, ry, "INSIDE", p.ink);
              renderer.fillRect(rightColX, ry + smallLh + 1, rightColW, 2, p.ink);
              renderer.fillRect(rightColX, ry + smallLh + 4, rightColW, 1, p.ink);
              ry += smallLh + 7;
              for (size_t si = 0u; si < cachedEdSections.size(); ++si) {
                if (ry + pressLh > bedBottomY) break;
                const std::string cnt = (si < cachedEdSectionCounts.size()) ? cachedEdSectionCounts[si] : "";
                const int cntW = cnt.empty() ? 0 : renderer.getTextWidth(PRESS_FONT_ID, cnt.c_str());
                const int maxNameW = cnt.empty() ? rightColW : std::max(40, rightColW - cntW - 10);
                const std::string secShown =
                    renderer.truncatedText(PRESS_FONT_ID, cachedEdSections[si].c_str(), maxNameW);
                renderer.drawText(PRESS_FONT_ID, rightColX, ry, secShown.c_str(), p.ink);
                if (!cnt.empty()) {
                  const int nameW = renderer.getTextWidth(PRESS_FONT_ID, secShown.c_str());
                  const int cntX = rightColX + rightColW - cntW;
                  drawDotLeader(renderer, rightColX + nameW + 4, cntX - 4, ry + pressLh - 5, p.ink);
                  renderer.drawText(PRESS_FONT_ID, cntX, ry, cnt.c_str(), p.ink);
                }
                ry += secRowStep;
              }
            }
          }
        }
      } else {
        renderer.drawCenteredText(UI_10_FONT_ID, curY + 24, "Open issue to read today's briefing", p.ink,
                                  EpdFontFamily::REGULAR);
      }
      set("Back", "Read", "Up", "Down");
      break;
    }

    case Screen::SleepManager: {
      const int artN = SleepActivity::artCount();
      x4c::drawStatusBar(renderer, screenW, "SLEEP", "// PLATES",
                         prefs.sleepPolarityMode == inkcards::kSleepModePin ? "PIN" : "CYCLE", nullptr, false, 0u, p,
                         UI_10_FONT_ID, SMALL_FONT_ID);
      const int rowH = 52;
      for (int i = 0; i < artN; ++i) {
        const bool enabled = (prefs.sleepArtMask & (1u << static_cast<unsigned>(i))) != 0u;
        const bool pinned = (prefs.sleepPolarityMode == inkcards::kSleepModePin &&
                             prefs.pinnedSleepSlot == static_cast<uint8_t>(i));
        const char* tag = pinned ? "PIN" : (enabled ? "ON" : "OFF");
        x4c::drawIndexRow(renderer, pad, y, innerW, rowH, i + 1, SleepActivity::artName(static_cast<uint8_t>(i)), tag,
                          i == sleepMgrSel, p, UI_10_FONT_ID, SMALL_FONT_ID);
        y += rowH;
      }
      y += 12;
      renderer.drawText(SMALL_FONT_ID, pad, y, "Side keys: Up/Down · Custom BMPs override defaults.", p.ink);
      set("Back", "Toggle", "Pin", "Preview");
      break;
    }

    case Screen::Diagnostics: {
      x4c::drawStatusBar(renderer, screenW, "SYSTEM", "// DIAG", x4c::kVersionUpper, themeLabel(prefs.themeId), false,
                         0u, p, UI_10_FONT_ID, SMALL_FONT_ID);
      x4c::drawIndexRow(renderer, pad, y, innerW, 46, 1, "Active Theme", themeLabel(prefs.themeId), false, p,
                        UI_10_FONT_ID, SMALL_FONT_ID);
      y += 48;
      x4c::drawIndexRow(renderer, pad, y, innerW, 46, 2, "Free Heap",
                        (std::to_string(ESP.getFreeHeap() / 1024u) + " KB").c_str(), false, p, UI_10_FONT_ID,
                        SMALL_FONT_ID);
      y += 48;
      x4c::drawIndexRow(renderer, pad, y, innerW, 46, 3, "Uptime", formatHhMmSs(millis() / 1000u).c_str(), false, p,
                        UI_10_FONT_ID, SMALL_FONT_ID);
      y += 48;
      x4c::drawIndexRow(renderer, pad, y, innerW, 46, 4, "Panel Refreshes",
                        ("P" + std::to_string(x4c::partialRefreshCount()) + " F" +
                         std::to_string(x4c::fullRefreshCount()))
                            .c_str(),
                        false, p, UI_10_FONT_ID, SMALL_FONT_ID);
      y += 48;
      x4c::drawIndexRow(renderer, pad, y, innerW, 46, 5, "Safe Mode", SleepActivity::isSafeMode() ? "ON" : "OFF", false,
                        p, UI_10_FONT_ID, SMALL_FONT_ID);
      y += 48;
      const uint16_t rowCad = inkcards::SystemPrefs::cadenceTurns(prefs.refreshCadenceIdx);
      const std::string rowCadLbl = rowCad == 0u ? "OFF" : (std::to_string(rowCad) + " TURNS");
      x4c::drawIndexRow(renderer, pad, y, innerW, 46, 6, "Refresh Cadence (Side)", rowCadLbl.c_str(), false, p,
                        UI_10_FONT_ID, SMALL_FONT_ID);
      y += 60;

      x4c::drawCardFrame(renderer, pad, y, innerW, 114, p, false);
      x4c::drawPillTag(renderer, SMALL_FONT_ID, pad + 14, y + 12, "SD ASSET HEALTH", p.ink, p.bg, 7, 2);
      const std::string slotLine = "Slots: " + std::to_string(diagSlotsOk) + "/12  Leaf: " +
                                   std::to_string(diagLightSlotsOk) + "/2  Ref: " + std::to_string(diagRefsOk) + "/4";
      renderer.drawText(SMALL_FONT_ID, pad + 14, y + 42, slotLine.c_str(), p.ink);
      std::string freeStr = "SD: (Test)";
      if (diagSdFreeValid) {
        if (diagSdFreeMB >= 1024u) {
          freeStr = "SD: " + std::to_string(diagSdFreeMB / 1024u) + "." +
                    std::to_string(((diagSdFreeMB % 1024u) * 10u) / 1024u) + "GB";
        } else {
          freeStr = "SD: " + std::to_string(diagSdFreeMB) + "MB";
        }
      }
      const int16_t bDelta = SleepActivity::lastSleepBattDelta();
      const std::string fwLine = freeStr + "  Fnt:" + std::to_string(diagFontsCount) +
                                 "  d" + std::to_string(bDelta) + "%  " + x4c::kVersionStr + "/T" +
                                 std::to_string(prefs.themeId);
      const std::string fwShown = renderer.truncatedText(SMALL_FONT_ID, fwLine.c_str(), innerW - 28);
      const std::string resShown = renderer.truncatedText(SMALL_FONT_ID, selfTestResult.c_str(), innerW - 28);
      renderer.drawText(SMALL_FONT_ID, pad + 14, y + 66, fwShown.c_str(), p.ink);
      renderer.drawText(SMALL_FONT_ID, pad + 14, y + 90, resShown.c_str(), p.ink);
      const int vigTop = y + 124;
      const int vigSpace = (screenH - footerH - 8) - vigTop;
      if (vigSpace >= 124) {
        const char* sysVigPath =
            p.night ? "/screensavers/system_vignette.bin" : "/screensavers/light/system_vignette.bin";
        (void)x4c::streamPlateBin(renderer, sysVigPath, (screenW - 160) / 2, vigTop + (vigSpace - 120) / 2, 160, 120,
                                  p.ink, p.night);
      }
      set("Back", "Test SD", "Theme", "Scrub");
      break;
    }

    case Screen::HighlightsView: {
      x4c::drawStatusBar(renderer, screenW, "HIGHLIGHTS", "// .MD", nullptr, nullptr, false, 0u, p, UI_10_FONT_ID,
                         SMALL_FONT_ID);
      const int lh = renderer.getLineHeight(UI_10_FONT_ID);
      const std::string slice = highlightsOffset < highlightsContent.size()
                                    ? inkcards::utf8Truncate(highlightsContent.substr(highlightsOffset), 900u)
                                    : "";
      const auto lines = renderer.wrappedText(UI_10_FONT_ID, slice.c_str(), innerW, 24);
      for (const auto& ln : lines) {
        if (y + lh > screenH - footerH - 12) break;
        renderer.drawText(UI_10_FONT_ID, pad, y, ln.c_str(), p.ink);
        y += lh;
      }
      set("Back", "Top", "Prev", "Next");
      break;
    }

    case Screen::ReadShelf: {
      const char* fTag = shelfFilterMode == 1u ? "// READING" : (shelfFilterMode == 2u ? "// READ" : "// SHELF");
      const char* fWord = shelfFilterMode == 1u ? "READING" : (shelfFilterMode == 2u ? "READ" : "SHELF");
      std::string countBadge;
      if (!shelfVisible.empty()) {
        countBadge = std::to_string(shelfSel + 1) + "/" + std::to_string(shelfVisible.size());
      }
      x4c::drawStatusBar(renderer, screenW, "BOOKS", fTag, countBadge.empty() ? nullptr : countBadge.c_str(), nullptr,
                         true, powerManager.getBatteryPercentage(), p, UI_10_FONT_ID, SMALL_FONT_ID);
      if (shelfVisible.empty()) {
        const std::string emptyTitle = std::string("No books in ") + fWord;
        x4c::drawCardFrame(renderer, pad, std::max(80, screenH / 3 - 40), innerW, 112, p, false);
        renderer.drawCenteredText(UI_10_FONT_ID, std::max(112, screenH / 3 - 8), emptyTitle.c_str(), p.ink,
                                  EpdFontFamily::BOLD);
        renderer.drawCenteredText(SMALL_FONT_ID, std::max(148, screenH / 3 + 28), "Press Filter or Index", p.ink);
        set("Back", "", "Filter", "Index");
        break;
      }

      // 6 distinct antique engraved 3D books (shelf_book[_1.._5].bin), real matching side previews
      // (home_book[_1.._5].bin), carved oak shelf (shelf_wood.bin), and matching woodcut spines (spine_0..5.bin).
      const int totalBooks = static_cast<int>(shelfVisible.size());
      const auto& cur = shelfVisible[static_cast<size_t>(shelfSel)];
      const bool curDone = cur.progress >= 99;
      const char* woodPlatePath =
          p.night ? "/screensavers/shelf_wood.bin" : "/screensavers/light/shelf_wood.bin";

      auto editionHashFor = [](const ShelfItem& bkItem, uint8_t* outActPart = nullptr) -> uint32_t {
        const uint8_t actPart =
            bkItem.omniTotal >= 2u
                ? (bkItem.activeOmniPart > 0u
                       ? bkItem.activeOmniPart
                       : x4c::computeActiveOmnibusPart(
                             bkItem.omniDone, bkItem.omniTotal,
                             static_cast<uint8_t>(std::max(0, std::min(100, bkItem.progress)))))
                : 0u;
        if (outActPart != nullptr) *outActPart = actPart;
        return (bkItem.omniTotal >= 2u && actPart > 0u)
                   ? (bkItem.bookHash + static_cast<uint32_t>(actPart - 1u))
                   : bkItem.bookHash;
      };

      auto drawEngravedBook = [&](const ShelfItem& bkItem, int bx, int by, int bw, int bh, bool isHero) {
        const int plateW = isHero ? 208 : 152;
        const int plateH = isHero ? 304 : 224;
        const int px = bx + (bw - plateW) / 2;
        const int py = by + std::max(0, (bh - plateH) / 2);
        uint8_t actPart = 0u;
        const uint32_t coverHash = editionHashFor(bkItem, &actPart);
        const char* varPath = x4c::bookPlatePath(p.night, isHero, coverHash);
        const char* basePath = isHero
                                   ? (p.night ? "/screensavers/shelf_book.bin" : "/screensavers/light/shelf_book.bin")
                                   : (p.night ? "/screensavers/home_book.bin" : "/screensavers/light/home_book.bin");
        const x4c::BookPlateTitleBed bed =
            isHero ? x4c::shelfBookTitleBed(coverHash) : x4c::homeBookTitleBed(coverHash);
        const x4c::BookPlateTitleBed bed0 =
            isHero ? x4c::shelfBookTitleBed(0u) : x4c::homeBookTitleBed(0u);
        const int tagCy = isHero ? (py + 206) : (py + 152);

        const std::string& plateTitle = !bkItem.coverTitle.empty() ? bkItem.coverTitle : bkItem.title;
        const uint8_t iconIdx = x4c::selectBookIconIndex(plateTitle.c_str(), bkItem.author.c_str(), coverHash);
        const x4c::BookPlateIconSpot spot =
            isHero ? x4c::shelfBookIconSpot(coverHash) : x4c::homeBookIconSpot(coverHash);
        const x4c::BookPlateIconSpot spot0 =
            isHero ? x4c::shelfBookIconSpot(0u) : x4c::homeBookIconSpot(0u);
        if (x4c::streamPlateBin(renderer, varPath, px, py, plateW, plateH, p.ink, p.night)) {
          const bool tInk = x4c::bookPlateUsesBlackTitle(coverHash);
          x4c::drawTitleOnBookPlate(renderer, plateTitle.c_str(), px + bed.cx, py + bed.cy, bed.w, bed.h, bed.slope,
                                    true, tInk);
          if (bkItem.coverTitle.empty() && bkItem.omniTotal >= 2u && actPart > 0u) {
            x4c::drawOmnibusTagOnBookPlate(renderer, actPart, bkItem.omniTotal, px + bed.cx, tagCy, bed.slope, tInk);
          } else {
            x4c::drawBookCoverEmblem(renderer, bkItem.bookHash, bkItem.omniTotal >= 2u ? actPart : 0u, iconIdx,
                                     px + spot.cx, py + spot.cy, isHero, spot.slope, tInk, spot.useMedallion);
          }
          return;
        }
        if ((coverHash % x4c::kBookEditionCount) != 0u &&
            x4c::streamPlateBin(renderer, basePath, px, py, plateW, plateH, p.ink, p.night)) {
          x4c::drawTitleOnBookPlate(renderer, plateTitle.c_str(), px + bed0.cx, py + bed0.cy, bed0.w, bed0.h,
                                    bed0.slope, true, false);
          if (bkItem.coverTitle.empty() && bkItem.omniTotal >= 2u && actPart > 0u) {
            x4c::drawOmnibusTagOnBookPlate(renderer, actPart, bkItem.omniTotal, px + bed0.cx, tagCy, bed0.slope, false);
          } else {
            x4c::drawBookCoverEmblem(renderer, bkItem.bookHash, bkItem.omniTotal >= 2u ? actPart : 0u, iconIdx,
                                     px + spot0.cx, py + spot0.cy, isHero, spot0.slope, false, spot0.useMedallion);
          }
          return;
        }
        const std::string bdg = bkItem.progress >= 99
                                    ? std::string("DONE")
                                    : (bkItem.progress == 0 ? std::string("NEW")
                                                            : (std::to_string(bkItem.progress) + "%"));
        x4c::drawHardcoverBook(renderer, bx, by, bw, bh, plateTitle.c_str(),
                               bkItem.author.empty() ? nullptr : bkItem.author.c_str(), bdg.c_str(),
                               coverHash, p, UI_10_FONT_ID, SMALL_FONT_ID, !isHero, bkItem.progress);
      };

      const int heroW = 228;
      const int heroH = 312;
      const int heroX = (screenW - heroW) / 2;
      const int heroY = 50;
      if (totalBooks > 1) {
        // Real peeking previews of the actual previous and next volumes (no cover BMPs).
        const auto savedClip = renderer.getClipRect();
        const int heroPlateL = heroX + (heroW - 208) / 2;   // 136
        const int heroPlateR = heroPlateL + 208;            // 344
        const auto& prevBk = shelfVisible[static_cast<size_t>((shelfSel + totalBooks - 1) % totalBooks)];
        renderer.setClipRect(0, 74, std::max(1, heroPlateL - 10), 252);
        drawEngravedBook(prevBk, -34, 92, 152, 224, false);
        renderer.setClipRect(savedClip[0], savedClip[1], savedClip[2], savedClip[3]);

        const auto& nextBk = shelfVisible[static_cast<size_t>((shelfSel + 1) % totalBooks)];
        renderer.setClipRect(heroPlateR + 10, 74, std::max(1, screenW - (heroPlateR + 10)), 252);
        drawEngravedBook(nextBk, heroPlateR + 12, 92, 152, 224, false);
        renderer.setClipRect(savedClip[0], savedClip[1], savedClip[2], savedClip[3]);
      }
      drawEngravedBook(cur, heroX, heroY, heroW, heroH, true);

      // Active book title, quiet metadata, and crisp segmented tick progress bar matching BOOKWORM Home.
      const std::string& curHeroTitle = !cur.coverTitle.empty() ? cur.coverTitle : cur.title;
      const std::string shownHeroTitle =
          renderer.truncatedText(UI_12_FONT_ID, curHeroTitle.c_str(), innerW - 24, EpdFontFamily::BOLD);
      renderer.drawCenteredText(UI_12_FONT_ID, 366, shownHeroTitle.c_str(), p.ink, EpdFontFamily::BOLD);
      std::string teleLine;
      const bool hasPartProg = (cur.omniTotal >= 2u && cur.partProgress >= 0);
      const int shownProg = hasPartProg ? cur.partProgress : cur.progress;
      const uint32_t shownMins = hasPartProg ? cur.partMinutes : cur.minutes;
      const uint32_t shelfEta =
          inkcards::estimateRemainingMinutes(shownMins, static_cast<uint8_t>(std::clamp(shownProg, 0, 100)));
      if (curDone && !hasPartProg) {
        teleLine = "FINISHED";
        if (cur.minutes > 0u) teleLine += " · " + inkcards::ReadingStats::formatDuration(cur.minutes);
      } else if (shownProg == 0 && shownMins == 0u) {
        teleLine = "NEW · Hold Select: Info";
      } else {
        teleLine = std::to_string(shownProg) + "%";
        if (shownMins > 0u) teleLine += " · " + inkcards::ReadingStats::formatDuration(shownMins);
        if (shelfEta > 0u) teleLine += " · " + inkcards::ReadingStats::formatDuration(shelfEta) + " left";
      }
      if (cur.omniTotal >= 2u) {
        const uint8_t curActPart =
            cur.activeOmniPart > 0u
                ? cur.activeOmniPart
                : x4c::computeActiveOmnibusPart(cur.omniDone, cur.omniTotal,
                                                static_cast<uint8_t>(std::max(0, std::min(100, cur.progress))));
        const unsigned shownPart = static_cast<unsigned>(curActPart > 0u ? curActPart : cur.omniDone);
        teleLine += " · Bk " + std::to_string(shownPart) + "/" + std::to_string(cur.omniTotal);
      } else if (!cur.author.empty() && shelfEta == 0u) {
        teleLine += " · " + cur.author;
      }
      if (cur.upNext) teleLine += " · NEXT";
      const std::string shownMeta =
          renderer.truncatedText(SMALL_FONT_ID, teleLine.c_str(), innerW - 16, EpdFontFamily::REGULAR);
      renderer.drawCenteredText(SMALL_FONT_ID, 400, shownMeta.c_str(), p.ink, EpdFontFamily::REGULAR);

      const int pbW = std::min(308, innerW - 36);
      const int pbX = (screenW - pbW) / 2;
      constexpr int kPbY = 428;
      constexpr int kPbH = 12;
      renderer.drawRect(pbX, kPbY, pbW, kPbH, 1, p.ink);
      const int pInW = pbW - 6;
      const int pSegs = std::max(1, (pInW + 2) / 6);
      const int pFilled = (shownProg > 0) ? std::max(1, (pSegs * std::min(100, shownProg) + 50) / 100) : 0;
      for (int s = 0; s < pSegs; ++s) {
        const int sx = pbX + 3 + s * 6;
        if (sx + 4 > pbX + pbW - 2) break;
        if (s < pFilled) {
          renderer.fillRect(sx, kPbY + 3, 4, kPbH - 6, p.ink);
        } else {
          for (int dy = 0; dy < kPbH - 6; dy += 2) {
            for (int dx = 0; dx < 4; dx += 2) {
              renderer.drawPixel(sx + dx + ((dy / 2) & 1), kPbY + 3 + dy, p.ink);
            }
          }
        }
      }

      // Authentic SD-streamed carved oak wooden bookshelf plank & scrolled corbels (480x80 @ y=668..748)
      // with procedural fallback if shelf_wood.bin is missing from SD.
      const int plankW = std::min(428, screenW - 52);
      const int plankL = (screenW - plankW) / 2;
      constexpr int kWoodPlateY = 668;
      constexpr int kPlankSeatY = 682;
      constexpr int kPlankFrontTopY = 686;
      constexpr int kPlankFaceH = 22;
      constexpr int kPlankBottomY = kPlankFrontTopY + kPlankFaceH;
      constexpr int kActiveLift = 14;
      constexpr int kSpineW = 48;
      constexpr int kSpineGap = 4;
      constexpr int kMaxSpines = 7;

      const int winCount = std::min(totalBooks, kMaxSpines);
      int winStart = shelfSel - (winCount / 2);
      if (winStart < 0) winStart = 0;
      if (winStart + winCount > totalBooks) winStart = totalBooks - winCount;

      const int totalShelfW = winCount * kSpineW + std::max(0, winCount - 1) * kSpineGap;
      const int shelfStartX = (screenW - totalShelfW) / 2;

      const bool drewWoodPlate =
          x4c::streamPlateBin(renderer, woodPlatePath, 0, kWoodPlateY, 480, 80, p.ink, p.night);
      if (!drewWoodPlate) {
        renderer.fillRect(plankL, kPlankFrontTopY, plankW, kPlankFaceH, p.bg);
        renderer.drawRect(plankL, kPlankFrontTopY, plankW, kPlankFaceH, 2, p.ink);
        renderer.fillRect(plankL + 4, kPlankBottomY, plankW - 2, 2, p.ink);
      }

      if (totalBooks > 1) {
        const bool hasLeft = (winStart > 0);
        const bool hasRight = (winStart + winCount < totalBooks);
        for (int ar = 0; ar < 7; ++ar) {
          if (hasLeft) {
            renderer.fillRect(22 - 3 + ar, 640 - ar, 1, ar * 2 + 1, p.ink);
          } else if (ar == 0 || ar == 6 || (ar & 1) == 0) {
            renderer.drawPixel(22 - 3 + ar, 640 - ar, p.ink);
            renderer.drawPixel(22 - 3 + ar, 640 + ar, p.ink);
          }
          if (hasRight) {
            renderer.fillRect(screenW - 22 + 3 - ar, 640 - ar, 1, ar * 2 + 1, p.ink);
          } else if (ar == 0 || ar == 6 || (ar & 1) == 0) {
            renderer.drawPixel(screenW - 22 + 3 - ar, 640 - ar, p.ink);
            renderer.drawPixel(screenW - 22 + 3 - ar, 640 + ar, p.ink);
          }
        }
      }

      struct SpineLayout {
        int bkIdx = 0;
        int x = 0;
        int w = 0;
        int h = 0;
        int bottomY = 0;
        int topY = 0;
        bool active = false;
      };
      SpineLayout layouts[kMaxSpines];
      int curSpX = shelfStartX;
      for (int sIdx = 0; sIdx < winCount; ++sIdx) {
        const int bkIdx = winStart + sIdx;
        const auto& sp = shelfVisible[static_cast<size_t>(bkIdx)];
        const bool isActive = (bkIdx == shelfSel);
        const uint32_t edHash = editionHashFor(sp);
        const int spH = 140 + static_cast<int>((edHash >> 4) % 13u);
        const int bottomY = isActive ? (kPlankSeatY - kActiveLift) : kPlankSeatY;
        layouts[sIdx] = SpineLayout{bkIdx, curSpX, kSpineW, spH, bottomY, bottomY - spH, isActive};
        curSpX += kSpineW + kSpineGap;
      }

      auto drawSpine = [&](const SpineLayout& lay, int listIdx) {
        (void)listIdx;
        const auto& sp = shelfVisible[static_cast<size_t>(lay.bkIdx)];
        const int spX = lay.x;
        const int spY = lay.topY;
        const int spW = lay.w;
        const int spH = lay.h;
        const int spBot = lay.bottomY;
        const bool isActive = lay.active;

        // Subtle cast shadow along right edge when active spine is pulled up off the oak shelf.
        if (isActive) {
          for (int sy = spY + 6; sy <= spBot; ++sy) {
            if ((sy & 1) == 0) {
              renderer.drawPixel(spX + spW + 1, sy, p.ink);
              renderer.drawPixel(spX + spW + 3, sy, p.ink);
            } else {
              renderer.drawPixel(spX + spW + 2, sy, p.ink);
            }
          }
        }

        const uint32_t edHash = editionHashFor(sp);
        const char* spPath = x4c::spinePlatePath(p.night, edHash);
        const bool drewPlate = x4c::streamSpinePlateBin(renderer, spPath, spX, spY, spH, p.ink, p.night);
        if (!drewPlate) {
          // Minimal fallback spine if SD plate files are missing.
          const bool fFill = isActive ? p.ink : p.bg;
          renderer.fillRect(spX, spY, spW, spH, fFill);
          renderer.drawRect(spX, spY, spW, spH, isActive ? 2 : 1, p.ink);
        }

        // Physical text polarity inside the spotless middle cartouche of each engraved spine edition:
        // Ivory vellum (1) and botanical parchment (5) use black ink; dark editions (0/2/3/4) use white ink.
        const bool textInk = drewPlate ? x4c::bookPlateUsesBlackTitle(edHash) : (isActive ? p.bg : p.ink);

        const int titleTopY = spY + 52;
        const int titleBottomY = spBot - 52;
        if (titleBottomY - titleTopY >= 14) {
          const std::string& spineSrcTitle = !sp.coverTitle.empty() ? sp.coverTitle : sp.title;
          const std::string spTitle = formatSpineTitle(spineSrcTitle);
          x4c::drawVerticalTitleOnSpine(renderer, spTitle.c_str(), spX + (spW / 2), titleTopY, titleBottomY,
                                        textInk);
        }

        // Quiet progress hairline right along the bottom tail band of each standing book.
        if (sp.progress > 0) {
          const int barX = spX + 8;
          const int barW = spW - 16;
          const int barY = spBot - 6;
          renderer.fillRect(barX, barY, barW, 3, textInk ? false : true);
          const int pfw = std::max(2, ((barW - 2) * std::min(100, sp.progress)) / 100);
          renderer.fillRect(barX + 1, barY + 1, pfw, 1, textInk);
        }

        // Clear pointer notch seated on the carved oak front edge under the active book.
        if (isActive) {
          const int triCx = spX + spW / 2;
          for (int row = 0; row < 8; ++row) {
            renderer.fillRect(triCx - row - 1, kPlankFrontTopY + 3 + row, row * 2 + 3, 1, p.bg);
            renderer.fillRect(triCx - row, kPlankFrontTopY + 3 + row, row * 2 + 1, 1, p.ink);
          }
        }
      };

      for (int sIdx = 0; sIdx < winCount; ++sIdx) {
        const auto& lay = layouts[sIdx];
        if (lay.active) {
          for (int sy = kPlankSeatY - 3; sy <= kPlankSeatY + 2; ++sy) {
            for (int sx = lay.x + 2; sx < lay.x + lay.w; ++sx) {
              if (((sx + sy) & 1) == 0 || sy >= kPlankSeatY) renderer.drawPixel(sx, sy, p.ink);
            }
          }
        } else {
          renderer.fillRect(lay.x + 1, kPlankSeatY, lay.w + 2, 2, p.ink);
        }
      }
      for (int sIdx = winCount - 1; sIdx >= 0; --sIdx) {
        if (!layouts[sIdx].active) drawSpine(layouts[sIdx], sIdx);
      }
      for (int sIdx = 0; sIdx < winCount; ++sIdx) {
        if (layouts[sIdx].active) drawSpine(layouts[sIdx], sIdx);
      }

      set("Back", "Open", "Filter", "Index");
      break;
    }

    case Screen::BookInspector: {
      const int pressLh = renderer.getLineHeight(PRESS_FONT_ID);
      const int smallLh = renderer.getLineHeight(SMALL_FONT_ID);
      const int ui12Lh = renderer.getLineHeight(UI_12_FONT_ID);
      x4c::drawStatusBar(renderer, screenW, "BOOKS", "// INSPECT",
                         inspectorItem.upNext ? "UP NEXT" : nullptr, nullptr, false, 0u, p,
                         UI_10_FONT_ID, SMALL_FONT_ID);

      // Top metadata card
      const int metaH = 148;
      x4c::drawCardFrame(renderer, pad, y, innerW, metaH, p, true);
      const uint8_t fbIcon =
          x4c::selectBookIconIndex(inspectorItem.title.c_str(), inspectorItem.author.c_str(), inspectorItem.bookHash);
      x4c::drawBookCoverEmblem(renderer, inspectorItem.bookHash,
                               inspectorItem.omniTotal >= 2u ? inspectorItem.activeOmniPart : 0u, fbIcon,
                               pad + 38, y + 66, false, 0.0f, p.ink, false);
      const int tx = pad + 76;
      const int tw = innerW - 90;
      const std::string& dispTitle = !inspectorItem.coverTitle.empty() ? inspectorItem.coverTitle : inspectorItem.title;
      const auto tLines = renderer.wrappedText(UI_12_FONT_ID, dispTitle.c_str(), tw, 2);
      int ty = y + 12;
      for (const auto& ln : tLines) {
        renderer.drawText(UI_12_FONT_ID, tx, ty, ln.c_str(), p.ink, EpdFontFamily::BOLD);
        ty += ui12Lh - 2;
      }
      if (!inspectorItem.author.empty()) {
        const std::string authShown = renderer.truncatedText(SMALL_FONT_ID, inspectorItem.author.c_str(), tw);
        renderer.drawText(SMALL_FONT_ID, tx, ty + 2, authShown.c_str(), p.ink);
      }
      const bool hasPart = (inspectorItem.omniTotal >= 2u && inspectorItem.partProgress >= 0);
      const int showPct = hasPart ? inspectorItem.partProgress : inspectorItem.progress;
      const uint32_t showMins = hasPart ? inspectorItem.partMinutes : inspectorItem.minutes;
      const uint32_t eta = inkcards::estimateRemainingMinutes(showMins, static_cast<uint8_t>(std::clamp(showPct, 0, 100)));
      std::string statStr = std::to_string(showPct) + "%";
      if (showMins > 0u) statStr += " · " + inkcards::ReadingStats::formatDuration(showMins);
      if (eta > 0u) statStr += " · " + inkcards::ReadingStats::formatDuration(eta) + " left";
      const std::string statShown = renderer.truncatedText(PRESS_FONT_ID, statStr.c_str(), tw);
      renderer.drawText(PRESS_FONT_ID, tx, y + metaH - 52, statShown.c_str(), p.ink);

      std::string starsStr = "Rating: ";
      if (inspectorItem.rating >= 1u && inspectorItem.rating <= 5u) {
        starsStr.append(inspectorItem.rating, '*');
        starsStr += " (" + std::to_string(inspectorItem.rating) + "/5)";
      } else {
        starsStr += "Unrated";
      }
      renderer.drawText(PRESS_FONT_ID, tx, y + metaH - 34, starsStr.c_str(), p.ink);
      x4c::drawSegmentedBar(renderer, tx, y + metaH - 16, tw, 8, static_cast<uint32_t>(showPct), 100u, 16, p.ink);
      y += metaH + 12;

      // Optional omnibus volume breakdown card
      if (inspectorItem.omniTotal >= 2u && !inspectorOmniTitles.empty()) {
        const int maxVols = std::min<int>(static_cast<int>(inspectorOmniTitles.size()), 6);
        const int omniH = smallLh + 14 + maxVols * (pressLh + 2) + 8;
        x4c::drawCardFrame(renderer, pad, y, innerW, omniH, p, false);
        renderer.drawText(SMALL_FONT_ID, pad + 12, y + 8, "OMNIBUS VOLUMES", p.ink, EpdFontFamily::BOLD);
        renderer.fillRect(pad + 12, y + smallLh + 10, innerW - 24, 1, p.ink);
        int oy = y + smallLh + 16;
        for (int vi = 0; vi < maxVols; ++vi) {
          const uint8_t partNo = static_cast<uint8_t>(vi + 1);
          const bool isActive = (partNo == inspectorItem.activeOmniPart);
          const bool isDone = (inspectorItem.activeOmniPart > 0u && partNo < inspectorItem.activeOmniPart) ||
                              (partNo <= inspectorItem.omniDone);
          const char* mark = isActive ? "[>] " : (isDone ? "[x] " : "[ ] ");
          std::string row = std::string(mark) + inspectorOmniTitles[static_cast<size_t>(vi)];
          const uint8_t vr = (vi < static_cast<int>(inkcards::kMaxOmnibusSubBooks)) ? inspectorOmniRatings[vi] : 0u;
          std::string rTag = (vr > 0u) ? (std::to_string(vr) + "*") : "";
          const int rw = rTag.empty() ? 0 : renderer.getTextWidth(PRESS_FONT_ID, rTag.c_str());
          const std::string rowShown = renderer.truncatedText(PRESS_FONT_ID, row.c_str(), innerW - 28 - rw - 8);
          renderer.drawText(PRESS_FONT_ID, pad + 12, oy, rowShown.c_str(), p.ink);
          if (!rTag.empty()) {
            renderer.drawText(PRESS_FONT_ID, pad + innerW - 12 - rw, oy, rTag.c_str(), p.ink);
          }
          oy += pressLh + 2;
        }
        y += omniH + 12;
      }

      // Per-book highlights card (scrollable with Side Up/Down)
      const int availH = (screenH - footerH - 12) - y;
      if (availH >= 80) {
        x4c::drawCardFrame(renderer, pad, y, innerW, availH, p, false);
        const std::string hlHdr = "HIGHLIGHTS (" + std::to_string(inspectorQuotes.size()) + ")";
        renderer.drawText(SMALL_FONT_ID, pad + 12, y + 8, hlHdr.c_str(), p.ink, EpdFontFamily::BOLD);
        renderer.fillRect(pad + 12, y + smallLh + 10, innerW - 24, 1, p.ink);
        int hy = y + smallLh + 16;
        if (inspectorQuotes.empty()) {
          renderer.drawText(PRESS_FONT_ID, pad + 12, hy + 4,
                            "No saved highlights yet. Hold Left while reading to capture a passage.", p.ink);
        } else {
          const int maxHy = y + availH - 10;
          for (size_t qi = inspectorQuoteTop; qi < inspectorQuotes.size(); ++qi) {
            if (hy + pressLh > maxHy) break;
            const auto qLines = renderer.wrappedText(PRESS_FONT_ID, inspectorQuotes[qi].c_str(), innerW - 24, 3);
            for (const auto& qln : qLines) {
              if (hy + pressLh > maxHy) break;
              renderer.drawText(PRESS_FONT_ID, pad + 12, hy, qln.c_str(), p.ink);
              hy += pressLh;
            }
            hy += 6;
            if (hy + 2 < maxHy && qi + 1u < inspectorQuotes.size()) {
              renderer.fillRect(pad + 28, hy - 3, innerW - 56, 1, p.ink);
            }
          }
        }
      }
      set("Back", "Read", inspectorItem.upNext ? "Unpin" : "Up Next", "Rate");
      break;
    }

    case Screen::SleepGallery:
      break;
  }

  x4c::drawFooterBar(renderer, screenW, screenH, footerH, hint, p, SMALL_FONT_ID);
  const int effCad = static_cast<int>(inkcards::SystemPrefs::cadenceTurns(prefs.refreshCadenceIdx));
  if (forceFullRefreshNext || (effCad > 0 && movesSinceFullRefresh >= effCad)) {
    forceFullRefreshNext = false;
    movesSinceFullRefresh = 0;
    ++fullRefreshes;
    x4c::noteDisplayRefresh(true);
    renderer.displayBuffer(HalDisplay::FULL_REFRESH);
  } else {
    ++movesSinceFullRefresh;
    ++partialRefreshes;
    x4c::noteDisplayRefresh(false);
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
  }
}
