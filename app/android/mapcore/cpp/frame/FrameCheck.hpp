// The frame VK facts' checks run over (ENGINE.md's checks): the app's over the APK's bundled Westerkerk (tiles/
// amsterdam.atlas) at the engine references' home (amsterdam.py's main camera: 430 m, bearing 52°, map pitch 52°) on S1
// (1080 × 2400 px at 1080/412), at rest, at the sunny moment of 1 October 2026, 16:00 (the port's sun bits). The twin's
// check (frame/TwinCheck.hpp) settles it without drawing.
#pragma once

#include "style/CameraState.hpp"
#include "style/Theme.hpp"

namespace atlas::frame {

/// The check's camera: the engine references' home on S1 at rest, as the app writes it (no engine mode; the world's
/// choice of pack).
[[nodiscard]] style::CameraState frame_check_camera() noexcept;

/// The check's moment: amsterdam.py's sunny moment of 1 October 2026, 16:00, as Kotlin writes it (tests/style/
/// ThemeTest.cpp's values), its sun the port's bits (sun::bundled_sun).
[[nodiscard]] style::ThemeBlock frame_check_theme() noexcept;

} // namespace atlas::frame
