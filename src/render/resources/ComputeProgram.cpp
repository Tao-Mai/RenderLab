#include "render/resources/ComputeProgram.h"

#include "core/Logger.h"
#include "render/GpuScene.h"
#include "render/RhiUtils.h"

#include <utility>

ComputeProgram::ComputeProgram(rhi::IDevice& device, Desc desc, ShaderDefines defines) :
    device(device), desc(std::move(desc)), defines(std::move(defines))
{
}

void ComputeProgram::addDefine(std::string_view name, std::string_view value)
{
    const auto entry = defines.find(name);
    if (entry == defines.end())
        defines.emplace(name, value);
    else if (entry->second != value)
        entry->second = value;
    else
        return;

    linkRequired = true;
}

void ComputeProgram::addDefines(const ShaderDefines& nextDefines)
{
    for (const auto& [name, value] : nextDefines)
        addDefine(name, value);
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

rhi::IComputePassEncoder* ComputeProgram::beginDispatch(
    RenderContext&               context,
    GpuScene*                    scene,
    rhi::IAccelerationStructure* tlas,
    rhi::IComputePipeline*&      outPipeline,
    rhi::IShaderObject*&         outObject
)
{
    outPipeline = getPipeline(*context.shaderManager);

    auto* pass = context.commands->beginComputePass();
    CHECK(pass);

    outObject = pass->bindPipeline(outPipeline);
    CHECK(outObject);

    if (scene)
        scene->bindSceneData(*outObject, tlas);

    return pass;
}
