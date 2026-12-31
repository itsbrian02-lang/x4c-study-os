#pragma once

#include <GfxRenderer.h>

#include <string>

#include "components/themes/BaseTheme.h"

namespace QrUtils {

// Renders a QR code with the given text payload within the specified bounding box.
// When invertForHardwareNight is true, draws dark modules on a padded light quiet zone
// after hardware panel inversion so phone camera scanners remain reliable in Night Ink.
void drawQrCode(const GfxRenderer& renderer, const Rect& bounds, const std::string& textPayload,
                bool invertForHardwareNight = false);

}  // namespace QrUtils
