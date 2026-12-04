#pragma once

#include <slang-rhi.h>

#include "render/RenderContext.h"
#include "render/RhiUtils.h"
#include "render/resources/ShaderBinder.h"
#include "render/resources/ShaderManager.h"

#include <string>
#include <string_view>
#include <utility>

class GpuScene;

class ComputeProgram
{
public:
    struct Desc
    {
        std::string source;
        std::string entry                            = "computeMain";
        void (*validateLayout)(rhi::IShaderProgram&) = nullptr;
    };

    ComputeProgram(rhi::IDevice& device, Desc desc, ShaderDefines defines = {});

    void addDefine(std::string_view name, std::string_view value) { linkRequired |= setShaderDefine(defines, name, value); }
    void addDefines(const ShaderDefines& nextDefines) { linkRequired |= setShaderDefines(defines, nextDefines); }
    [[nodiscard]] rhi::IComputePipeline* getPipeline(ShaderManager& shaders);

    template <class Bind>
    void dispatch(RenderContext& context, DispatchExtent threads, Bind&& bind)
    {
        dispatchImpl(context, nullptr, nullptr, threads.value, false, std::forward<Bind>(bind));
    }

    template <class Bind>
    void dispatch(
        RenderContext& context, GpuScene& scene, rhi::IAccelerationStructure* tlas, DispatchExtent threads, Bind&& bind
    )
    {
        dispatchImpl(context, &scene, tlas, threads.value, false, std::forward<Bind>(bind));
    }

    template <class Bind>
    void dispatchGroups(RenderContext& context, DispatchExtent groups, Bind&& bind)
    {
        dispatchImpl(context, nullptr, nullptr, groups.value, true, std::forward<Bind>(bind));
    }

    template <class Bind>
    void dispatchGroups(
        RenderContext& context, GpuScene& scene, rhi::IAccelerationStructure* tlas, DispatchExtent groups, Bind&& bind
    )
    {
        dispatchImpl(context, &scene, tlas, groups.value, true, std::forward<Bind>(bind));
    }

private:
    struct DispatchPass
    {
        rhi::IComputePassEncoder* encoder;
        rhi::IComputePipeline*    pipeline;
        rhi::IShaderObject*       object;
    };

    [[nodiscard]] DispatchPass beginDispatch(
        RenderContext& context, GpuScene* scene, rhi::IAccelerationStructure* tlas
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
        const auto [pass, pipeline, object] = beginDispatch(context, scene, tlas);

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
