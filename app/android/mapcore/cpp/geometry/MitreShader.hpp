// The app's map's mitred bends' shader code as C++ for stage T (roadjoins): shaders/ground/mitre.slangh after
// base/hlsl.hpp, so that geometry::pack marks the vertices whose bend's mitre moves them (vertex_mitre) by the shader's
// own arithmetic. The tests compile the same text after twin/ground/LineShader.hpp (tests/ground/mitre_shader.hpp);
// mitre.slangh's #pragma once keeps a translation unit to one of the two.
#pragma once

#include "base/hlsl.hpp"

#include <cmath>

namespace atlas::geometry::mitre_shader {

using namespace atlas::hlsl;

[[nodiscard]] inline float sqrt(float x) noexcept { return std::sqrt(x); }

/// Slang's length, as mitre.slangh takes it.
[[nodiscard]] inline float length(float2 v) noexcept { return sqrt(dot(v, v)); }

#include "shaders/ground/mitre.slangh"

} // namespace atlas::geometry::mitre_shader
