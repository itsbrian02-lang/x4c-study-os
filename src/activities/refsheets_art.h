// Lightweight SD-backed reference sheet metadata (zero embedded Flash bitmaps).
// Raw 48,000-byte 1bpp plates live in dist/sd_assets/refsheets/ref{1..4}.bin.
#pragma once

#include <cstddef>
#include <cstdint>

constexpr int kRefSheetCount = 4;
constexpr size_t kRefSheetBytes = 48000u;

static constexpr const char* kRefSheetFiles[kRefSheetCount] = {
    "/refsheets/ref1.bin",
    "/refsheets/ref2.bin",
    "/refsheets/ref3.bin",
    "/refsheets/ref4.bin",
};

static constexpr const char* kRefSheetNames[kRefSheetCount] = {
    "Macro Formulas",
    "Algebra Identities",
    "Logic & Biases",
    "Field & NATO",
};
