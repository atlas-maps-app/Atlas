// The frame VK facts' checks run over (frame/FrameCheck.hpp).
#include "frame/FrameCheck.hpp"

#include "base/pymath/PyMath.hpp"
#include "sun/Buckets.hpp"

#include <cmath>
#include <cstdint>

namespace atlas::frame {

style::CameraState frame_check_camera() noexcept {
    constexpr std::uint32_t width = 1080;
    constexpr std::uint32_t height = 2400;
    constexpr double density = 1080.0 / 412.0;
    style::CameraState c{};
    c.version = style::camera_state_version;
    c.flags = style::camera_flag::rest;
    // 10 m west and 30 m north of the Westerkerk, yaw 52°, 38° down, 430 m
    const double kx = 111320 * pymath::cos(pymath::radians(52.3746));
    c.latitude = 52.3746 + (30.0 / 110540.0);
    c.longitude = 4.8840 - (10.0 / kx);
    c.bearing = 52.0;
    c.pitch = 52.0;
    c.distance = 430.0;
    c.density = density;
    c.width_px = width;
    c.height_px = height;
    c.width_dp = static_cast<std::uint32_t>(std::lround(width / density));
    c.height_dp = static_cast<std::uint32_t>(std::lround(height / density));
    c.principal_x = c.width_dp / 2.0;
    c.principal_y = c.height_dp * 0.48;
    return c;
}

style::ThemeBlock frame_check_theme() noexcept {
    namespace flag = style::theme_flag;
    style::ThemeBlock b{};
    b.version = 1;
    b.flags = flag::weather | flag::shadow_blur | flag::cloud_shadows | flag::water_gradient | flag::wet_set;
    b.year = 2026;
    b.month = 10;
    b.day = 1;
    b.hour = 16;
    b.minute = 0;
    b.moment = style::MomentName::sunny;
    b.weather_code = 2;
    b.sky_top = {.r = 0x7F, .g = 0xA6, .b = 0xDA, .a = 255};
    b.sky_horizon = {.r = 0xDC, .g = 0xE7, .b = 0xF2, .a = 255};
    b.haze = {.r = 0xDF, .g = 0xE6, .b = 0xEE, .a = 255};
    b.sun = {.r = 0xFF, .g = 0xEB, .b = 0xCB, .a = 255};
    b.ambient = {.r = 0x93, .g = 0xA6, .b = 0xCC, .a = 255};
    b.ground = {.r = 0xD6, .g = 0xCF, .b = 0xC2, .a = 255};
    b.road = {.r = 0xC9, .g = 0xC1, .b = 0xB4, .a = 255};
    b.water = {.r = 0x4F, .g = 0x75, .b = 0x90, .a = 255};
    b.water_top = {.r = 0xA6, .g = 0xBF, .b = 0xD4, .a = 255};
    b.water_bottom = {.r = 0x2D, .g = 0x50, .b = 0x6C, .a = 255};
    b.shadow = {.r = 0x27, .g = 0x30, .b = 0x5A, .a = 255};
    b.haze_max = 0.22 * 0.85;
    b.sun_k = 1.0;
    b.amb_k = 0.6;
    b.sky_k = 1.0;
    b.shadow_opacity = 0.32;
    b.shadow_blur = 0.6;
    b.cloud_shadows = 0.42;
    b.sun_vector = {sun::bundled_sun.x, sun::bundled_sun.y, sun::bundled_sun.z};
    b.sun_azimuth = 213.5;
    b.sun_elevation = 16.1;
    b.cloud = 0.42;
    b.cloud_low = 0.1;
    b.wind = 14.0;
    b.gust = 27.0;
    b.wind_direction = 225.0;
    b.temperature = 14.2;
    b.pressure = 1012.5;
    b.visibility = 24000.0;
    b.humidity = 72.0;
    return b;
}

} // namespace atlas::frame
