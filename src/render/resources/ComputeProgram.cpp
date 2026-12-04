#include "render/resources/ComputeProgram.h"

#include "core/Logger.h"
#include "render/GpuScene.h"
#include "render/RhiUtils.h"

#include <utility>

ComputeProgram::ComputeProgram(rhi::IDevice& device, Desc desc, ShaderDefines defines) :
    device(device), desc(std::move(desc)), defines(std::move(defines))
{
}

rhi::IComputePipeline* ComputeProgram::getPipeline(ShaderManager& shaders)
{
    if (linkRequired)
    {
        auto* program = shaders.getProgram(desc.source, {desc.entry}, defines);
        if (desc.validateLayout)
            desc.validateLayout(*program);

        rhi::ComPtr<rhi::IComputePipeline> pipeline;
        rhiCheck(device.createComputePipeline({.program = program}, pipeline.writeRef()));
        activePipeline = std::move(pipeline);
        linkRequired   = false;
    }

    return activePipeline.get();
}

ComputeProgram::DispatchPass ComputeProgram::beginDispatch(
    RenderContext& context, GpuScene* scene, rhi::IAccelerationStructure* tlas
)
{
    auto* pipeline = getPipeline(*context.shaderManager);
    auto* pass     = context.commands->beginComputePass();
    CHECK(pass);

    auto* object = pass->bindPipeline(pipeline);
    CHECK(object);

    if (scene)
        scene->bindSceneData(*object, tlas);

    return {pass, pipeline, object};
}
