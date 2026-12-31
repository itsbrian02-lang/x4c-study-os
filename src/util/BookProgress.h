#pragma once

#include <string>

// Saved reading percentage, or -1 when unavailable. Never builds reading caches.
// When outSpineIndex is non-null and the book is reflowable (EPUB/TXT/MD), receives its saved spine index (-1 otherwise).
int loadBookProgress(const std::string& path, int* outSpineIndex = nullptr);
