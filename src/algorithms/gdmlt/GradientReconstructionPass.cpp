#include "algorithms/gdmlt/GradientReconstructionPass.h"

#include "render/RhiUtils.h"
#include "render/graph/RenderPassSettings.h"

#include <utility>

namespace
{
constexpr auto  kFormat     = rhi::Format::RGBA32Float;
constexpr float kRelaxation = 1.6f;
}  // namespace

GradientReconstructionPass::GradientReconstructionPass(rhi::ComPtr<rhi::IDevice> device) :
    RenderPass(
        std::move(device),
        {
            .type     = "GradientReconstruction",
            .settings = pass_settings::bind<
                &GradientReconstructionPass::settings,
                &RenderPassOptions::gdMlt,
                &GradientReconstructionPass::drawSettings>(),
        }
    ),
    initializeProgram(*mpDevice, {.source = "algorithms/gdmlt/shaders/poisson_initialize.slang"}),
    weightsProgram(*mpDevice, {.source = "algorithms/gdmlt/shaders/poisson_weights.slang"}),
    solveProgram(*mpDevice, {.source = "algorithms/gdmlt/shaders/poisson_solve.slang"}),
    composeProgram(*mpDevice, {.source = "algorithms/gdmlt/shaders/poisson_compose.slang"})
{
}

RenderPassReflection GradientReconstructionPass::reflect(const ResourceCache::DefaultProperties&)
{
    RenderPassReflection reflection;
    for (const auto* name : {"primal", "gradientX", "gradientY", "direct"})
        reflection.addTextureInput(name, kFormat);
    reflection.addColorOutput("color", kFormat);
    for (const auto* name : {"primalWeights", "horizontalWeights", "verticalWeights", "solution"})
        reflection.addStorageTexture(name, kFormat, rhi::TextureUsage::None);

    return reflection;
}

void GradientReconstructionPass::compile(RenderContext*, const CompileData&)
{
    requireStorageFormat(*mpDevice, kFormat, true);
}

void GradientReconstructionPass::execute(RenderContext* context, const RenderData& data)
{
    const auto dims = data.getDefaultTextureDims();

    initializeProgram.dispatch(
        *context,
        dims,
        [&](ShaderBinder& var)
        {
            var["params"]["frameDim"] = dims;
            var.bindTextures(data, {"primal", "solution"});
        }
    );

    if (settings.reconstruction != GradientReconstruction::Primal)
    {
        const uint32_t outerIterations =
            settings.reconstruction == GradientReconstruction::L1 ? settings.irlsIterations : 1;
        const auto bindSystem = [&](ShaderBinder& var)
        {
            var["params"]["frameDim"] = dims;
            var["params"]["alpha"]    = settings.alpha;
            var.bindTextures(
                data, {"primal", "gradientX", "gradientY", "solution", "primalWeights", "horizontalWeights", "verticalWeights"}
            );
        };

        for (uint32_t outer = 0; outer < outerIterations; ++outer)
        {
            weightsProgram.dispatch(
                *context,
                dims,
                [&](ShaderBinder& var)
                {
                    bindSystem(var);
                    var["params"]["robust"]  = uint32_t(settings.reconstruction == GradientReconstruction::L1);
                    var["params"]["epsilon"] = settings.irlsEpsilon;
                }
            );

            for (uint32_t iteration = 0; iteration < settings.solverIterations; ++iteration)
            {
                for (uint32_t parity : {0u, 1u})
                {
                    solveProgram.dispatch(
                        *context,
                        dims,
                        [&](ShaderBinder& var)
                        {
                            bindSystem(var);
                            var["params"]["parity"]     = parity;
                            var["params"]["relaxation"] = kRelaxation;
                        }
                    );
                }
            }
        }
    }

    composeProgram.dispatch(
        *context,
        dims,
        [&](ShaderBinder& var)
        {
            var["params"]["frameDim"] = dims;
            var.bindTextures(data, {"solution", "direct", "color"});
        }
    );
}
