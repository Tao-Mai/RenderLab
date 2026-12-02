#pragma once

#include "asset/StandardMaterial.h"
#include "asset/import/pbrt/Scene.h"

namespace pbrt
{
[[nodiscard]] StandardMaterial
createMaterial(const Entity& entity, const std::map<std::string, TextureBinding, std::less<>>& textures);
[[nodiscard]] StandardMaterial createDefaultMaterial();
[[nodiscard]] StandardMaterial createEmissiveMaterial(const Entity& light, const StandardMaterial* surface);
}  // namespace pbrt
