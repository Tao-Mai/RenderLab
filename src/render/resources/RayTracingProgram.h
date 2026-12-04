#pragma once

#include <slang-rhi.h>
#include "render/RenderContext.h"
#include "render/RhiUtils.h"
#include "render/resources/ShaderBinder.h"
#include "render/resources/ShaderManager.h"

#include <cstdint>
#include <string>
#include <string_view>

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

    void addDefine(std::string_view name, std::string_view value) { linkRequired |= setShaderDefine(defines, name, value); }
    void addDefines(const ShaderDefines& nextDefines) { linkRequired |= setShaderDefines(defines, nextDefines); }
    [[nodiscard]] const Version& getActiveVersion(ShaderManager& shaders);

    template <class Bind>
    void dispatch(RenderContext& context, GpuScene& scene, DispatchExtent extent, Bind&& bind)
    {
        const auto&  version = getActiveVersion(*context.shaderManager);
        ShaderBinder binder(version.shaderObject.get());
        bind(binder);
        submit(context, scene, version, extent.value);
    }

private:
    static void submit(RenderContext& context, GpuScene& scene, const Version& version, rhi::Extent3D extent);

    rhi::IDevice& device;
    Desc          desc;
    ShaderDefines defines;
    Version       activeVersion;
    bool          linkRequired = true;
};
