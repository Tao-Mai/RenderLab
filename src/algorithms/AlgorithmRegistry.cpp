#include "algorithms/AlgorithmRegistry.h"

#include "algorithms/bdpt/BdptPass.h"
#include "algorithms/control_variates/ImageSpaceControlVariatesPass.h"
#include "algorithms/gdmlt/GdMltGraph.h"
#include "algorithms/minimal/MinimalPathTracerPass.h"
#include "algorithms/path_reuse/PathReusePass.h"
#include "algorithms/photon/PhotonMappingPass.h"
#include "algorithms/pssmlt/PssMltGraph.h"
#include "algorithms/restir/RestirPathTracerPass.h"
#include "algorithms/shared/AlgorithmGraph.h"

#include <utility>

std::shared_ptr<RenderGraph> buildAlgorithmGraph(
    RenderGraphType type, rhi::ComPtr<rhi::IDevice> device, const RenderGraphSettings& settings
)
{
    switch (type)
    {
    case RenderGraphType::Minimal:
        return buildSinglePassAlgorithmGraph<MinimalPathTracerPass>(
            std::move(device), settings, {.passName = "pathTracer", .usesVBuffer = true}
        );

    case RenderGraphType::Restir:
        return buildSinglePassAlgorithmGraph<RestirPathTracerPass>(
            std::move(device), settings, {.passName = "pathTracer", .usesVBuffer = true}
        );

    case RenderGraphType::Bdpt:
        return buildSinglePassAlgorithmGraph<BdptPass>(
            std::move(device), settings, {.passName = "bdpt"}
        );

    case RenderGraphType::PhotonMapping:
        return buildSinglePassAlgorithmGraph<PhotonMappingPass>(
            std::move(device), settings, {.passName = "photonMapping"}
        );

    case RenderGraphType::PathReuse:
        return buildSinglePassAlgorithmGraph<PathReusePass>(
            std::move(device), settings, {.passName = "pathReuse", .usesVBuffer = true}
        );

    case RenderGraphType::GdMlt:
        return buildGdMltGraph(std::move(device), settings);

    case RenderGraphType::ImageSpaceControlVariates:
        return buildSinglePassAlgorithmGraph<ImageSpaceControlVariatesPass>(
            std::move(device), settings, {.passName = "controlVariates", .internalAccumulate = true}
        );

    case RenderGraphType::PSSMLT:
        return buildPssMltGraph(std::move(device), settings);
    }

    std::unreachable();
}
