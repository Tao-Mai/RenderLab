#pragma once

#include <glm/vec2.hpp>
#include <slang-rhi.h>
#include "render/RenderContext.h"
#include "render/resources/ShaderBinder.h"
#include "render/resources/ShaderManager.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

class GpuScene;

class RayTracingProgram
{
public:
    struct Desc
    {
        std::string source;
        uint32_t    maxRecursion;
        uint32_t    maxRayPayloadSize;
        uint32_t    maxAttributeSizeInBytes;
        void (*validateLayout)(rhi::IShaderProgram&) = nullptr;
        bool        useVisibilityRays                = true;
    };

    struct Version
    {
        rhi::ComPtr<rhi::IRayTracingPipeline> pipeline;
        rhi::ComPtr<rhi::IShaderTable>        shaderTable;
        rhi::ComPtr<rhi::IShaderObject>       shaderObject;
    };

    RayTracingProgram(rhi::IDevice& device, Desc desc, ShaderDefines defines = {});

    void addDefine(std::string_view name, std::string_view value);
    void addDefines(const ShaderDefines& nextDefines);
    [[nodiscard]] const Version& getActiveVersion(ShaderManager& shaders);

    template <class Bind>
    void dispatch(RenderContext& context, GpuScene& scene, rhi::Extent3D extent, Bind&& bind)
    {
        const auto&  version = getActiveVersion(*context.shaderManager);
        ShaderBinder binder(version.shaderObject.get());
        bind(binder);
        submit(context, scene, version, extent);
    }

    template <class Bind>
    void dispatch(RenderContext& context, GpuScene& scene, glm::uvec2 dims, Bind&& bind)
    {
        dispatch(context, scene, {dims.x, dims.y, 1}, std::forward<Bind>(bind));
    }

private:
    static void submit(RenderContext& context, GpuScene& scene, const Version& version, rhi::Extent3D extent);

    rhi::IDevice& device;
    Desc          desc;
    ShaderDefines defines;
    Version       activeVersion;
    bool          linkRequired = true;
};
