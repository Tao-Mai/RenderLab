#include "algorithms/shared/gradient_reconstruction/GradientReconstructionPass.h"

#include "render/RhiUtils.h"
#include "render/graph/RenderPassSettings.h"

#include <utility>

namespace
{
constexpr auto  kFormat     = rhi::Format::RGBA32Float;
constexpr float kRelaxation = 1.6f;
}  // namespace

GradientReconstructionPass::GradientReconstructionPass(rhi::ComPtr<rhi::IDevice> targetDevice) :
    GradientReconstructionPass(
        std::move(targetDevice),
        pass_settings::bind<&GradientReconstructionPass::settings, &GradientReconstructionPass::drawSettings>(
            "gradientReconstruction"
        )
    )
{
}

GradientReconstructionPass::GradientReconstructionPass(
    rhi::ComPtr<rhi::IDevice> targetDevice, SettingsBinding settingsBinding
) :
    RenderPass(
        std::move(targetDevice),
        {
            .type     = "GradientReconstruction",
            .settings = settingsBinding,
        }
    ),
    initializeProgram(
        *device, {.source = "algorithms/shared/gradient_reconstruction/shaders/poisson_initialize.slang"}
    ),
    weightsProgram(*device, {.source = "algorithms/shared/gradient_reconstruction/shaders/poisson_weights.slang"}),
    solveProgram(*device, {.source = "algorithms/shared/gradient_reconstruction/shaders/poisson_solve.slang"}),
    composeProgram(*device, {.source = "algorithms/shared/gradient_reconstruction/shaders/poisson_compose.slang"})
{
}

void GradientReconstructionPass::setSettings(const GradientReconstructionSettings& nextSettings)
{
    nextSettings.validate();
    settings = nextSettings;
}

bool GradientReconstructionPass::drawSettings(
    Gui::Widgets&                   widgets,
    GradientReconstructionSettings& edited,
    const GradientReconstructionPass&
)
{
    bool changed = widgets.slider("Primal weight (alpha)", edited.alpha, 0.01f, 4.0f);
    changed |= drawSolverControls(widgets, edited);

    return changed;
}

bool GradientReconstructionPass::drawSolverControls(Gui::Widgets& widgets, GradientReconstructionSettings& edited)
{
    bool changed = widgets.dropdown("Reconstruction", edited.reconstruction, {"L2", "L1 (IRLS)", "Primal"});
    widgets.tooltip("L2 fits squared residuals. L1 reduces gradient outliers. Primal shows the sampled image.");
    changed |= widgets.slider(
        "Solver iterations",
        edited.solverIterations,
        1u,
        GradientReconstructionSettings::kMaxSolverIterations
    );
    if (edited.reconstruction == GradientReconstruction::L1)
    {
        changed |= widgets.slider(
            "IRLS iterations",
            edited.irlsIterations,
            1u,
            GradientReconstructionSettings::kMaxIrlsIterations
        );
        changed |= widgets.slider("IRLS epsilon", edited.irlsEpsilon, 0.00001f, 0.1f);
    }

    return changed;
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
    requireStorageFormat(*device, kFormat, true);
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
                data,
                {"primal",
                 "gradientX",
                 "gradientY",
                 "solution",
                 "primalWeights",
                 "horizontalWeights",
                 "verticalWeights"}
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
