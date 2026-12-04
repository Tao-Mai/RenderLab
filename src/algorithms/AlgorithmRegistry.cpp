#include "algorithms/AlgorithmRegistry.h"

#include "algorithms/bdpt/BdptGraph.h"
#include "algorithms/control_variates/ImageSpaceControlVariatesGraph.h"
#include "algorithms/gdmlt/GdMltGraph.h"
#include "algorithms/gdpt/GdptGraph.h"
#include "algorithms/minimal/MinimalPathTracerGraph.h"
#include "algorithms/path_reuse/PathReuseGraph.h"
#include "algorithms/photon/PhotonMappingGraph.h"
#include "algorithms/pssmlt/PssMltGraph.h"
#include "algorithms/restir/PT/RestirPtGraph.h"
#include "algorithms/restir/RestirPathTracerGraph.h"

#include <algorithm>

namespace
{
constexpr AlgorithmGraph kGraphs[]{
    {"Minimal", "Minimal", buildMinimalPathTracerGraph},
    {"Restir", "ReSTIR DI", buildRestirPathTracerGraph},
    {"Bdpt", "BDPT", buildBdptGraph},
    {"PhotonMapping", "Photon Mapping", buildPhotonMappingGraph},
    {"PathReuse", "Path Reuse", buildPathReuseGraph},
    {"GdMlt", "Gradient-Domain MLT", buildGdMltGraph},
    {"ImageSpaceControlVariates", "Image-Space Control Variates", buildImageSpaceControlVariatesGraph},
    {"PSSMLT", "PSSMLT", buildPssMltGraph},
    {"RestirPT", "ReSTIR PT", buildRestirPtGraph},
    {"Gdpt", "Gradient-Domain Path Tracing", buildGdptGraph},
};
}  // namespace

std::span<const AlgorithmGraph> algorithmGraphs() { return kGraphs; }

const AlgorithmGraph* findAlgorithmGraph(std::string_view id)
{
    const auto graphs = algorithmGraphs();
    const auto found  = std::ranges::find(graphs, id, &AlgorithmGraph::id);

    return found == graphs.end() ? nullptr : &*found;
}
