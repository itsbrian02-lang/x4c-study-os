#include "HalClock.h"

#include <Logging.h>
#include <WiFi.h>
#include <esp_sntp.h>
#include <sys/time.h>
#include <time.h>

HalClock halClock;  // Singleton instance

void HalClock::begin() {
  // The first clock read allocates ESP-IDF's time locks and never frees them. Do it here, before
  // the heap fills up, not in the first XML parse of a book.
  (void)time(nullptr);
  _available = _sdkRtc.begin();
  LOG_INF("CLK", _available ? "SDK RTC found" : "RTC not found");
}

namespace {
// UTC calendar date -> Unix epoch, no timezone involvement (newlib has no
// timegm). Days-from-civil per Howard Hinnant's algorithm.
time_t epochFromUtc(const Rtc::DateTime& dt) {
  int y = dt.year;
  const int m = dt.month;
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153u * static_cast<unsigned>(m + (m > 2 ? -3 : 9)) + 2u) / 5u + dt.day - 1u;
  const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
  const long days = static_cast<long>(era) * 146097L + static_cast<long>(doe) - 719468L;
  return static_cast<time_t>(days) * 86400 + dt.hour * 3600L + dt.minute * 60L + dt.second;
}
}  // namespace

void HalClock::setTimezone(const char* posixTz) {
  setenv("TZ", posixTz && posixTz[0] != '\0' ? posixTz : "UTC0", 1);
  tzset();
  _lastPollMs = 0;  // re-derive local time under the new rule immediately
}

bool HalClock::cachedUtc(time_t& out) const {
  if (!_available) return false;

  const unsigned long now = millis();
  if (_lastPollMs == 0 || (now - _lastPollMs) >= CLOCK_POLL_MS) {
    Rtc::DateTime dt;
    if (_sdkRtc.now(dt)) {
      _cachedUtc = epochFromUtc(dt);
      _hasCachedTime = true;
      _lastReadMs = now;
    } else if (!_hasCachedTime) {
      return false;
    }
    _lastPollMs = now != 0 ? now : 1;  // 0 doubles as the invalidation sentinel
  }
  out = _cachedUtc;
  return true;
}

bool HalClock::utcNow(time_t& out) const {
  time_t cached;
  if (!cachedUtc(cached)) return false;
  const unsigned long age = millis() - _lastReadMs;
  if (age >= 3 * CLOCK_POLL_MS) return false;
  out = cached + static_cast<time_t>(age / 1000);
  return true;
}

bool HalClock::localTime(struct tm& out) const {
  time_t utc;
  if (utcNow(utc)) {
    return localtime_r(&utc, &out) != nullptr;
  }
  if (cachedUtc(utc)) {
    return localtime_r(&utc, &out) != nullptr;
  }
  const time_t sysNow = time(nullptr);
  if (sysNow >= 1577836800 && localtime_r(&sysNow, &out) != nullptr && out.tm_year >= 120) {
    return true;
  }
  return false;
}

bool HalClock::formatTime(char* buf, size_t bufSize, bool use12Hour) const {
  if (bufSize < (use12Hour ? 9u : 6u)) return false;
  struct tm local;
  if (!localTime(local)) return false;

  if (use12Hour) {
    const bool pm = local.tm_hour >= 12;
    int hour12 = local.tm_hour % 12;
    if (hour12 == 0) hour12 = 12;
    snprintf(buf, bufSize, "%d:%02d %s", hour12, local.tm_min, pm ? "PM" : "AM");
  } else {
    snprintf(buf, bufSize, "%02d:%02d", local.tm_hour, local.tm_min);
  }
  return true;
}

bool HalClock::syncFromNTP() {
  if (!_available) return false;

  if (WiFi.status() != WL_CONNECTED) {
    LOG_ERR("CLK", "WiFi not connected, cannot sync NTP");
    return false;
  }

  LOG_INF("CLK", "Starting NTP sync...");
  // configTzTime overwrites the process TZ with UTC0 for the SNTP exchange;
  // remember the display timezone so it can be restored below.
  const char* tzBefore = getenv("TZ");
  char savedTz[64] = {0};
  if (tzBefore) snprintf(savedTz, sizeof(savedTz), "%s", tzBefore);
  configTzTime("UTC0", "pool.ntp.org", "time.nist.gov");

  // Wait for SNTP sync to complete (up to 5 seconds)
  constexpr int maxAttempts = 50;
  for (int i = 0; i < maxAttempts; i++) {
    if (sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED) {
      time_t now = time(nullptr);
      struct tm timeinfo;
      gmtime_r(&now, &timeinfo);

      Rtc::DateTime dt;
      dt.year = static_cast<uint16_t>(timeinfo.tm_year + 1900);
      dt.month = static_cast<uint8_t>(timeinfo.tm_mon + 1);
      dt.day = static_cast<uint8_t>(timeinfo.tm_mday);
      dt.hour = static_cast<uint8_t>(timeinfo.tm_hour);
      dt.minute = static_cast<uint8_t>(timeinfo.tm_min);
      dt.second = static_cast<uint8_t>(timeinfo.tm_sec);
      dt.weekday = static_cast<uint8_t>(timeinfo.tm_wday);
      const bool ok = _sdkRtc.set(dt);
      if (ok) {
        _cachedUtc = epochFromUtc(dt);
        _hasCachedTime = true;
        _lastReadMs = millis();  // the chip now holds this reading
        _lastPollMs = 0;
        LOG_INF("CLK", "RTC set to %04u-%02u-%02u %02u:%02u:%02u UTC", dt.year, dt.month, dt.day, dt.hour, dt.minute,
                dt.second);
      }
      setTimezone(savedTz);
      return ok;
    }
    delay(100);
  }

  LOG_ERR("CLK", "NTP sync timed out");
  setTimezone(savedTz);
  return false;
}

bool HalClock::setLocalDateTime(int year, int month, int day, int hour, int minute) {
  if (year < 2020 || year > 2099 || month < 1 || month > 12 || hour < 0 || hour > 23 || minute < 0 || minute > 59) {
    return false;
  }
  static constexpr int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  int maxD = kDays[month - 1];
  if (month == 2 && (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0))) maxD = 29;
  if (day < 1 || day > maxD) return false;

  struct tm local = {};
  local.tm_year = year - 1900;
  local.tm_mon = month - 1;
  local.tm_mday = day;
  local.tm_hour = hour;
  local.tm_min = minute;
  local.tm_sec = 0;
  local.tm_isdst = -1;
  const time_t utc = mktime(&local);
  if (utc < 1577836800) return false;

  struct tm utcTm = {};
  if (gmtime_r(&utc, &utcTm) == nullptr) {
    LOG_ERR("CLK", "gmtime_r failed");
    return false;
  }
  Rtc::DateTime dt;
  dt.year = static_cast<uint16_t>(utcTm.tm_year + 1900);
  dt.month = static_cast<uint8_t>(utcTm.tm_mon + 1);
  dt.day = static_cast<uint8_t>(utcTm.tm_mday);
  dt.hour = static_cast<uint8_t>(utcTm.tm_hour);
  dt.minute = static_cast<uint8_t>(utcTm.tm_min);
  dt.second = static_cast<uint8_t>(utcTm.tm_sec);
  dt.weekday = static_cast<uint8_t>(utcTm.tm_wday);

  // Write hardware RTC FIRST so a failed RTC write never leaves system clock out of sync.
  if (_available && !_sdkRtc.set(dt)) {
    LOG_ERR("CLK", "RTC set failed");
    return false;
  }

  struct timeval tv{};
  tv.tv_sec = utc;
  tv.tv_usec = 0;
  if (settimeofday(&tv, nullptr) != 0) {
    LOG_ERR("CLK", "settimeofday failed");
    return false;
  }
  _cachedUtc = utc;
  _hasCachedTime = true;
  _lastReadMs = millis();
  _lastPollMs = 0;
  LOG_INF("CLK", "Manual time set to %04u-%02u-%02u %02u:%02u UTC", dt.year, dt.month, dt.day, dt.hour, dt.minute);
  return true;
}
