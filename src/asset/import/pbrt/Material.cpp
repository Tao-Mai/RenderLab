/***************************************************************************
 # Copyright (c) 2015-23, NVIDIA CORPORATION. All rights reserved.
 #
 # Redistribution and use in source and binary forms, with or without
 # modification, are permitted provided that the following conditions
 # are met:
 #  * Redistributions of source code must retain the above copyright
 #    notice, this list of conditions and the following disclaimer.
 #  * Redistributions in binary form must reproduce the above copyright
 #    notice, this list of conditions and the following disclaimer in the
 #    documentation and/or other materials provided with the distribution.
 #  * Neither the name of NVIDIA CORPORATION nor the names of its
 #    contributors may be used to endorse or promote products derived
 #    from this software without specific prior written permission.
 #
 # THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS "AS IS" AND ANY
 # EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 # IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 # PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE COPYRIGHT OWNER OR
 # CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
 # EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 # PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
 # PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY
 # OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 # (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 # OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 **************************************************************************/
// Adapted to RenderLab from Falcor d3739467 PBRTImporter (default StandardMaterial path).
#include "asset/import/pbrt/Material.h"

#include "core/Logger.h"

#include <cmath>
#include <glm/gtc/packing.hpp>

namespace pbrt
{
namespace
{
    // Falcor PBRTImporter.cpp, StandardMaterial path (usePBRTMaterials = false).
    float getRoughness(const Parameters& parameters)
    {
        const float roughness  = parameters.getFloat("roughness", 0.0f);
        const float uRoughness = parameters.getFloat("uroughness", roughness);
        const float vRoughness = parameters.getFloat("vroughness", roughness);
        CHECK(uRoughness >= 0.0f && vRoughness >= 0.0f, "{}: negative roughness", parameters.location);

        // Falcor d3739467 broadcasts u + v into float2, then averages the two
        // components. Preserve that behavior, including its extra roughness.
        float alpha = uRoughness + vRoughness;
        if (parameters.getBool("remaproughness", true))
            alpha = std::sqrt(alpha);

        return std::sqrt(alpha);
    }

    glm::vec3 getConductorReflectance(const Parameters& parameters)
    {
        const auto* reflectance  = parameters.find("reflectance");
        const auto* etaParameter = parameters.find("eta");
        const auto* kParameter   = parameters.find("k");
        CHECK(
            !reflectance || (!etaParameter && !kParameter),
            "{}: conductor reflectance cannot be combined with eta/k",
            parameters.location
        );

        glm::vec3 eta;
        glm::vec3 extinction;
        if (reflectance)
        {
            constexpr float kMaximumReflectance = 0.9999f;
            const auto      color               = glm::clamp(
                parameters.getRgb("reflectance", glm::vec3{0.5f}),
                glm::vec3{0},
                glm::vec3{kMaximumReflectance}
            );
            eta        = glm::vec3{1.0f};
            extinction = 2.0f * glm::sqrt(color) / glm::sqrt(1.0f - color);
        }
        else
        {
            CHECK(
                etaParameter && kParameter,
                "{}: conductor requires RGB eta and k or RGB reflectance; spectral/default copper is not supported",
                parameters.location
            );
            eta        = parameters.getRgb("eta", glm::vec3{0});
            extinction = parameters.getRgb("k", glm::vec3{0});
        }

        // Falcor's fresnelDieletricConductor(eta, k, 1), retaining its operation order.
        const auto etaSquared = eta * eta;
        const auto kSquared   = extinction * extinction;
        const auto t0         = etaSquared - kSquared;
        const auto a2PlusB2   = glm::sqrt(t0 * t0 + 4.0f * etaSquared * kSquared);
        const auto t1         = a2PlusB2 + 1.0f;
        const auto a          = glm::sqrt(0.5f * (a2PlusB2 + t0));
        const auto t2         = 2.0f * a;
        const auto rs         = (t1 - t2) / (t1 + t2);
        const auto rp         = rs * (a2PlusB2 / a2PlusB2);

        return 0.5f * (rp + rs);
    }
}  // namespace

StandardMaterial createDefaultMaterial()
{
    StandardMaterial result;
    result.specularParams = glm::vec4{0.0f};
    result.doubleSided    = true;

    return result;
}

StandardMaterial createMaterial(const Entity& entity, const std::map<std::string, TextureBinding, std::less<>>& textures)
{
    const auto&      parameters = entity.parameters;
    StandardMaterial result;
    result.specularParams = glm::vec4{0.0f};

    const auto setReflectance = [&]
    {
        const auto* reflectance = parameters.find("reflectance");
        if (reflectance && reflectance->type == "texture")
        {
            CHECK(reflectance->values.size() == 1, "{}: reflectance requires one texture name", parameters.location);
            const auto found = textures.find(reflectance->values[0]);
            CHECK(found != textures.end(), "{}: undefined texture '{}'", parameters.location, reflectance->values[0]);
            result.baseColorTexture = found->second;
        }
        else
            result.baseColor = glm::vec4{parameters.getRgb("reflectance", glm::vec3{0.5f}), 1.0f};
    };

    if (entity.type == "diffuse")
    {
        parameters.checkSupported({"type", "reflectance", "displacement"});
        setReflectance();
        result.specularParams.g = 1.0f;
        result.doubleSided      = true;
    }
    else if (entity.type == "coateddiffuse")
    {
        parameters.checkSupported({"type", "reflectance", "roughness", "uroughness", "vroughness", "remaproughness",
                                   "thickness", "eta", "maxdepth", "nsamples", "g", "albedo", "displacement"});
        parameters.warnIgnored({"thickness", "eta", "maxdepth", "nsamples", "g", "albedo"});
        setReflectance();
        result.specularParams.g = getRoughness(parameters);
        result.doubleSided = true;
    }
    else if (entity.type == "conductor")
    {
        parameters.checkSupported(
            {"type",
             "eta",
             "k",
             "reflectance",
             "roughness",
             "uroughness",
             "vroughness",
             "remaproughness",
             "displacement"}
        );
        result.baseColor        = glm::vec4{getConductorReflectance(parameters), 1.0f};
        result.specularParams.g = getRoughness(parameters);
        result.specularParams.b = 1.0f;
        result.doubleSided      = true;
    }
    else if (entity.type == "dielectric")
    {
        parameters.checkSupported(
            {"type", "eta", "roughness", "uroughness", "vroughness", "remaproughness", "displacement"}
        );
        result.specularParams.g = getRoughness(parameters);
        const auto* eta         = parameters.find("eta");
        if (eta && eta->type == "rgb")
        {
            const auto rgb           = parameters.getRgb("eta", glm::vec3{1.5f});
            result.indexOfRefraction = (rgb.r + rgb.g + rgb.b) / 3.0f;
        }
        else
            result.indexOfRefraction = parameters.getFloat("eta", 1.5f);
        result.specularTransmission = 1.0f;
    }
    else
        LOG_FATAL("{}: unsupported PBRT material '{}'", parameters.location, entity.type);

    parameters.warnIgnored({"displacement"});

    // Falcor stores surface colors, roughness and IOR as float16. Preserve
    // those values in our float32 asset fields; emission stays float32.
    result.baseColor         = glm::unpackHalf4x16(glm::packHalf4x16(result.baseColor));
    result.specularParams    = glm::unpackHalf4x16(glm::packHalf4x16(result.specularParams));
    result.indexOfRefraction = glm::unpackHalf1x16(glm::packHalf1x16(result.indexOfRefraction));
    result.doubleSided       = result.doubleSided || result.specularTransmission > 0.0f;

    return result;
}

StandardMaterial createEmissiveMaterial(const Entity& light, const StandardMaterial* surface)
{
    const auto& parameters = light.parameters;
    CHECK(light.type == "diffuse", "{}: unsupported PBRT area light '{}'", parameters.location, light.type);
    parameters.checkSupported({"L", "scale", "twosided", "power", "filename"});
    parameters.warnIgnored({"twosided", "power", "filename"});

    StandardMaterial result;
    if (surface)
        result = *surface;
    else
    {
        result.baseColor      = glm::vec4{0, 0, 0, 1};
        result.specularParams = glm::vec4{0.0f};
    }
    result.emissiveColor  = parameters.getRgb("L", glm::vec3{1.0f});
    result.emissiveFactor = 1.0f;
    // Falcor reads scale but does not apply it to area-light radiance.
    (void)parameters.getFloat("scale", 1.0f);

    return result;
}
}  // namespace pbrt
