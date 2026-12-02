#pragma once

#include "render/impl/postprocess/ExposurePass/ExposurePassSettings.h"
#include "render/impl/postprocess/FalcorPostProcess/FalcorPostProcessConfig.h"
#include "render/impl/postprocess/ToneMappingPass/ToneMappingSettings.h"
#include "render/impl/postprocess/bloom/BloomSettings.h"
#include "algorithms/minimal/MinimalPathTracerSettings.h"
#include "algorithms/bdpt/BdptSettings.h"
#include "algorithms/photon/PhotonMappingSettings.h"
#include "algorithms/path_reuse/PathReuseSettings.h"
#include "algorithms/gdmlt/GdMltSettings.h"
#include "algorithms/control_variates/ImageSpaceControlVariatesSettings.h"

struct RenderPassOptions
{
    MinimalPathTracerSettings pathTracer;

    BdptSettings bdpt;

    PhotonMappingSettings photonMapping;

    PathReuseSettings pathReuse;

    GdMltSettings gdMlt;

    ImageSpaceControlVariatesSettings controlVariates;

    ExposurePassSettings exposure;

    BloomSettings bloom;

    ToneMappingSettings toneMapping;

    FalcorPostProcessConfig falcor;

    bool showAnalyticLights = false;

    bool operator==(const RenderPassOptions&) const = default;
};
