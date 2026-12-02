#pragma once

#include <glm/vec2.hpp>
#include <slang-rhi.h>

#include "render/DispatchGroups.h"
#include "render/RenderContext.h"
#include "render/resources/ShaderBinder.h"
#include "render/resources/ShaderManager.h"

#include <string>
#include <string_view>

class GpuScene;

class ComputeProgram
{
public:
    struct Desc
    {
        std::string source;
        std::string entry                          = "computeMain";
        void (*validateLayout)(rhi::IShaderProgram&) = nullptr;
    };

    ComputeProgram(rhi::IDevice& device, Desc desc, ShaderDefines defines = {});

    void addDefine(std::string_view name, std::string_view value);
    void addDefines(const ShaderDefines& nextDefines);
    [[nodiscard]] rhi::IComputePipeline* getPipeline(ShaderManager& shaders);

    template <class Bind>
    void dispatch(RenderContext& context, rhi::Extent3D threads, Bind&& bind)
    {
        dispatchImpl(context, nullptr, nullptr, threads, false, std::forward<Bind>(bind));
    }

    template <class Bind>
    void dispatch(RenderContext& context, glm::uvec2 dims, Bind&& bind)
    {
        dispatchImpl(context, nullptr, nullptr, {dims.x, dims.y, 1}, false, std::forward<Bind>(bind));
    }

    template <class Bind>
    void dispatch(
        RenderContext& context, GpuScene& scene, rhi::IAccelerationStructure* tlas, rhi::Extent3D threads, Bind&& bind
    )
    {
        dispatchImpl(context, &scene, tlas, threads, false, std::forward<Bind>(bind));
    }

    template <class Bind>
    void dispatch(
        RenderContext& context, GpuScene& scene, rhi::IAccelerationStructure* tlas, glm::uvec2 dims, Bind&& bind
    )
    {
        dispatchImpl(context, &scene, tlas, {dims.x, dims.y, 1}, false, std::forward<Bind>(bind));
    }

    template <class Bind>
    void dispatchGroups(RenderContext& context, rhi::Extent3D groups, Bind&& bind)
    {
        dispatchImpl(context, nullptr, nullptr, groups, true, std::forward<Bind>(bind));
    }

    template <class Bind>
    void dispatchGroups(
        RenderContext& context, GpuScene& scene, rhi::IAccelerationStructure* tlas, rhi::Extent3D groups, Bind&& bind
    )
    {
        dispatchImpl(context, &scene, tlas, groups, true, std::forward<Bind>(bind));
    }

private:
    rhi::IComputePassEncoder* beginDispatch(
        RenderContext&               context,
        GpuScene*                    scene,
        rhi::IAccelerationStructure* tlas,
        rhi::IComputePipeline*&      outPipeline,
        rhi::IShaderObject*&         outObject
    );

    template <class Bind>
    void dispatchImpl(
        RenderContext&               context,
        GpuScene*                    scene,
        rhi::IAccelerationStructure* tlas,
        rhi::Extent3D                extent,
        bool                         isGroupCount,
        Bind&&                       bind
    )
    {
        rhi::IComputePipeline* pipeline = nullptr;
        rhi::IShaderObject*    object   = nullptr;
        auto*                  pass     = beginDispatch(context, scene, tlas, pipeline, object);

        ShaderBinder binder(object);
        bind(binder);

        const auto groups = isGroupCount ? extent : ::dispatchGroups(pipeline, extent);
        pass->dispatchCompute(groups.width, groups.height, groups.depth);
        pass->end();
    }

    rhi::IDevice&                      device;
    Desc                               desc;
    ShaderDefines                      defines;
    rhi::ComPtr<rhi::IComputePipeline> activePipeline;
    bool                               linkRequired = true;
};
