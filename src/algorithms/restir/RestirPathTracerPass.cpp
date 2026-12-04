#include "algorithms/restir/RestirPathTracerPass.h"

#include "render/GpuScene.h"
#include "render/RhiUtils.h"
#include "render/graph/RenderPassStandardFlags.h"
#include "render/resources/ShaderLayout.h"

#include <string>
#include <utility>

namespace
{
constexpr char     kTemporalShader[]       = "algorithms/restir/DI/temporal.slang";
constexpr char     kSpatialShader[]        = "algorithms/restir/DI/spatial.slang";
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

constexpr rhi::SubresourceRange kVBufferSubresource{.layer = 0, .layerCount = 1, .mip = 0, .mipCount = 1};

void validateReservoirLayout(rhi::IShaderProgram& program)
{
    const ShaderLayout layout(program);
    CHECK(layout.typeStride("Reservoir") == kReservoirStride);
}

void validateSpatialLayout(rhi::IShaderProgram& program)
{
    validateReservoirLayout(program);
    CHECK(ShaderLayout(program).storageImageFormat(kOutputImage) == kOutputFormat);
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
    reflection.addBuffer(kTemporalReservoirs, pixelCount, kReservoirStride);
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

    requireStorageFormat(*device, kOutputFormat);
    sampleSeed = 0;
}

void RestirPathTracerPass::setScene(GpuScene* nextScene)
{
    temporalProgram.reset();
    spatialProgram.reset();
    sampleSeed = 0;
    scene      = nextScene;
    if (!scene)
        return;

    RayTracingProgram::Desc desc{
        .source                  = kTemporalShader,
        .maxRecursion            = kMaxRayRecursion,
        .maxRayPayloadSize       = kMaxRayPayloadSize,
        .maxAttributeSizeInBytes = SceneAccelerationStructures::kTriangleAttributeSize,
        .validateLayout          = validateReservoirLayout,
    };
    const ShaderDefines defines{{"SAMPLE_GENERATOR_TYPE", std::to_string(kUniformSampleGenerator)}};
    temporalProgram.emplace(*device, desc, defines);

    desc.source         = kSpatialShader;
    desc.validateLayout = validateSpatialLayout;
    spatialProgram.emplace(*device, std::move(desc), defines);
}

void RestirPathTracerPass::onSceneUpdates(RenderContext*, SceneUpdateFlags updates)
{
    // Camera motion is handled by temporal reprojection, not a full history reset.
    if ((updates & kSceneShadingUpdates) != SceneUpdateFlags::None)
        sampleSeed = 0;
}

void RestirPathTracerPass::execute(RenderContext* context, const RenderData& renderData)
{
    if (renderData.getRefreshFlags() != RenderPassRefreshFlags::None)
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

    const auto dims            = renderData.getDefaultTextureDims();
    const auto lightingDefines = scene->getLightingDefines();
    auto*      vbuffer         = renderData.getTexture(kVBuffer);

    temporalProgram->addDefines(lightingDefines);
    temporalProgram->dispatch(*context, *scene, dims, [&](ShaderBinder& var)
    {
        var["uniforms"]["sampleSeed"]              = sampleSeed;
        var["uniforms"]["localAnalyticLightCount"] = scene->localAnalyticLightCount();
        var[kVBuffer]                              = vbuffer;
        var[kPreviousVBuffer]                      = renderData.getTexture(kPreviousVBuffer);
        var.bindBuffers(renderData, {kPreviousReservoirs, kTemporalReservoirs});
    });

    commands.globalBarrier();

    spatialProgram->addDefines(lightingDefines);
    spatialProgram->dispatch(*context, *scene, dims, [&](ShaderBinder& var)
    {
        var["uniforms"]["sampleSeed"] = sampleSeed;
        var[kVBuffer]                 = vbuffer;
        var[kOutputImage]             = renderData.getTexture(kColor);
        var.bindBuffers(renderData, {kTemporalReservoirs, kReservoirHistory});
    });

    auto* reservoirHistory = renderData.getBuffer(kReservoirHistory);
    commands.copyBuffer(
        renderData.getBuffer(kPreviousReservoirs), 0, reservoirHistory, 0, reservoirHistory->getDesc().size
    );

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
