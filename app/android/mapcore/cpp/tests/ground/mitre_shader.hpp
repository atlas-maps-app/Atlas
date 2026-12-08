// The app's map's mitred bends' shared shader code as C++ (roadjoins): shaders/ground/mitre.slangh, which
// ground.slang's fill_of and wide_local run on the GPU, compiled after twin/ground/LineShader.hpp
// (frame/FrameBlock.hpp's subset of Slang and its length), so the tests run the shader's own text where the host has no
// Vulkan.
#pragma once

#include "twin/ground/LineShader.hpp"

namespace atlas::shaders {

#include "shaders/ground/mitre.slangh"

} // namespace atlas::shaders
