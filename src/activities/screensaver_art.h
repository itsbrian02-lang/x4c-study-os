// Lightweight SD-backed sleep plate metadata (reclaims 576 KB Flash!).
// Canonical 48,000-byte 1bpp plates live in dist/sd_assets/screensavers/slot{1..12}.bin.
#pragma once

#include <cstddef>
#include <cstdint>

constexpr int kSleepArtWidth = 800;
constexpr int kSleepArtHeight = 480;
constexpr size_t kSleepArtBytes = 48000u;
constexpr int kSleepArtCount = 12;

static constexpr const char* kSleepArtFiles[kSleepArtCount] = {
    "/screensavers/slot1.bin",
    "/screensavers/slot2.bin",
    "/screensavers/slot3.bin",
    "/screensavers/slot4.bin",
    "/screensavers/slot5.bin",
    "/screensavers/slot6.bin",
    "/screensavers/slot7.bin",
    "/screensavers/slot8.bin",
    "/screensavers/slot9.bin",
    "/screensavers/slot10.bin",
    "/screensavers/slot11.bin",
    "/screensavers/slot12.bin",
};

static constexpr const char* kSleepArtNames[kSleepArtCount] = {
    "Sonoran Diamondback",
    "Recycler Rig",
    "Outlaw Firearms",
    "Botanical Leaf",
    "Guitar & Joint",
    "Chess Knight",
    "Cliffside Pine",
    "Books, Skull & Jar",
    "Canyon Campfire",
    "The Sublime Sun",
    "Mario World",
    "LA Galaxy",
};

static constexpr bool kSleepArtPortrait[kSleepArtCount] = {
    true, true, true, true, true, true, true, true, true, true, false, true,
};
