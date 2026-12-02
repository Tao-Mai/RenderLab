#include "algorithms/restir/RestirPathTracerPass.h"

#include "render/GpuScene.h"
#include "render/RhiUtils.h"
#include "render/graph/RenderPassStandardFlags.h"
#include "render/resources/ShaderLayout.h"

#include <string>
#include <utility>

namespace
{
constexpr char     kShaderFile[]           = "algorithms/restir/shaders/restir.slang";
constexpr char     kVBuffer[]              = "vbuffer";
constexpr char     kColor[]                = "color";
constexpr char     kOutputImage[]          = "outputImage";
constexpr char     kReservoirHistory[]     = "reservoirHistory";
constexpr char     kTemporalReservoirs[]   = "temporalReservoirs";
constexpr char     kPreviousReservoirs[]   = "previousReservoirs";
constexpr char     kPreviousVBuffer[]      = "previousVbuffer";
constexpr auto     kOutputFormat           = rhi::Format::RGBA32Float;
constexpr uint32_t kReservoirStride        = 32;
constexpr uint32_t kMaxRayPayloadSize      = 4 * sizeof(uint32_t);
constexpr uint32_t kMaxRayRecursion        = 1;
constexpr uint32_t kUniformSampleGenerator = 1;
constexpr uint32_t kTemporalPass           = 0;
constexpr uint32_t kSpatialPass            = 1;

constexpr rhi::SubresourceRange kVBufferSubresource{.layer = 0, .layerCount = 1, .mip = 0, .mipCount = 1};

void validateShaderLayout(rhi::IShaderProgram& program)
{
    const ShaderLayout layout(program);
    CHECK(layout.storageImageFormat(kOutputImage) == kOutputFormat);
    CHECK(layout.typeStride("Reservoir") == kReservoirStride);
}
}  // namespace

RestirPathTracerPass::RestirPathTracerPass(rhi::ComPtr<rhi::IDevice> device) :
    RenderPass(std::move(device), {.type = kType})
{
}

RenderPassReflection RestirPathTracerPass::reflect(const ResourceCache::DefaultProperties& defaults)
{
    const size_t pixelCount = size_t(defaults.dims.x) * defaults.dims.y;

    RenderPassReflection reflection;
    reflection.addTextureInput(kVBuffer, rhi::Format::Undefined, rhi::TextureUsage::CopySource);
    reflection.addColorOutput(kColor, kOutputFormat);
    reflection.addBuffer(kTemporalReservoirs, pixelCount, kReservoirStride, rhi::BufferUsage::UnorderedAccess);
    reflection.addBuffer(
        kReservoirHistory,
        pixelCount,
        kReservoirStride,
        rhi::BufferUsage::UnorderedAccess | rhi::BufferUsage::CopySource
    );
    reflection.addBuffer(
        kPreviousReservoirs,
        pixelCount,
        kReservoirStride,
        rhi::BufferUsage::ShaderResource | rhi::BufferUsage::CopyDestination
    );

    return reflection;
}

void RestirPathTracerPass::compile(RenderContext*, const CompileData& compileData)
{
    auto previousVBufferDesc         = compileData.getTextureDesc(kVBuffer);
    previousVBufferDesc.usage        = rhi::TextureUsage::ShaderResource | rhi::TextureUsage::CopyDestination;
    previousVBufferDesc.defaultState = rhi::ResourceState::ShaderResource;
    compileData.addInternalTexture(kPreviousVBuffer, previousVBufferDesc);

    requireStorageFormat(*mpDevice, kOutputFormat);
    sampleSeed = 0;
}

void RestirPathTracerPass::setScene(GpuScene* scene)
{
    tracer.reset();
    sampleSeed = 0;
    mpScene    = scene;
    if (!mpScene)
        return;

    RayTracingProgram::Desc desc{
        .source                  = kShaderFile,
        .maxRecursion            = kMaxRayRecursion,
        .maxRayPayloadSize       = kMaxRayPayloadSize,
        .maxAttributeSizeInBytes = SceneAccelerationStructures::kTriangleAttributeSize,
        .validateLayout          = validateShaderLayout,
    };
    tracer.emplace(*mpDevice, std::move(desc), ShaderDefines{{"SAMPLE_GENERATOR_TYPE", std::to_string(kUniformSampleGenerator)}});
}

void RestirPathTracerPass::onSceneUpdates(RenderContext*, SceneUpdateFlags updates)
{
    // Camera motion is handled by temporal reprojection, not a full history reset.
    if ((updates & kSceneShadingUpdates) != SceneUpdateFlags::None)
        sampleSeed = 0;
}

void RestirPathTracerPass::execute(RenderContext* context, const RenderData& renderData)
{
    const auto& dictionary = renderData.getDictionary();
    const auto  refresh    = dictionary.find(kRenderPassRefreshFlags);
    if (refresh != dictionary.end() && refresh->second != std::to_underlying(RenderPassRefreshFlags::None))
        sampleSeed = 0;

    if (!prepareSceneOrClear(*context, renderData, {kColor}))
        return;

    auto& commands = *context->commands;
    if (sampleSeed == 0)
    {
        commands.clearBuffer(renderData.getBuffer(kPreviousReservoirs));
        uint32_t invalidHit[4]{};
        commands.clearTextureUint(renderData.getTexture(kPreviousVBuffer), rhi::kEntireTexture, invalidHit);
    }

    const auto dims                    = renderData.getDefaultTextureDims();
    const auto localAnalyticLightCount = mpScene->localAnalyticLightCount();

    tracer->addDefines(mpScene->getLightingDefines());
    const auto bindCommon = [&](ShaderBinder& var, uint32_t spatialPass)
    {
        var["uniforms"]["sampleSeed"]              = sampleSeed;
        var["uniforms"]["spatialPass"]             = spatialPass;
        var["uniforms"]["localAnalyticLightCount"] = localAnalyticLightCount;
        var[kVBuffer]                              = renderData.getTexture(kVBuffer);
        var[kPreviousVBuffer]                      = renderData.getTexture(kPreviousVBuffer);
        var[kOutputImage]                          = renderData.getTexture(kColor);
        var.bindBuffers(renderData, {kReservoirHistory, kTemporalReservoirs, kPreviousReservoirs});
    };

    tracer->dispatch(*context, *mpScene, dims, [&](ShaderBinder& var) { bindCommon(var, kTemporalPass); });

    // Spatial reuse reads the completed temporal reservoirs and writes a separate history buffer.
    commands.globalBarrier();
    tracer->dispatch(*context, *mpScene, dims, [&](ShaderBinder& var) { bindCommon(var, kSpatialPass); });

    auto* reservoirHistory = renderData.getBuffer(kReservoirHistory);
    commands.copyBuffer(
        renderData.getBuffer(kPreviousReservoirs), 0, reservoirHistory, 0, reservoirHistory->getDesc().size
    );

    auto* vbuffer = renderData.getTexture(kVBuffer);
    commands.copyTexture(
        renderData.getTexture(kPreviousVBuffer),
        kVBufferSubresource,
        {},
        vbuffer,
        kVBufferSubresource,
        {},
        vbuffer->getDesc().size
    );

    ++sampleSeed;
}
