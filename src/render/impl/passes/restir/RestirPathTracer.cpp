#include "render/impl/passes/restir/RestirPathTracer.h"

#include <slang-rhi/shader-cursor.h>
#include "render/GpuScene.h"
#include "render/RenderContext.h"
#include "render/graph/RenderPassStandardFlags.h"
#include "render/resources/ShaderLayout.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

namespace
{
constexpr char       kShaderFile[]           = "passes/restir/restir.slang";
constexpr char       kVBuffer[]              = "vbuffer";
constexpr char       kOutputColor[]          = "color";
constexpr char       kOutputImage[]          = "outputImage";
constexpr char       kReservoirHistory[]     = "reservoirHistory";
constexpr char       kTemporalReservoirs[]   = "temporalReservoirs";
constexpr char       kPreviousReservoirs[]   = "previousReservoirs";
constexpr char       kPreviousVBuffer[]      = "previousVbuffer";
constexpr auto       kOutputFormat           = rhi::Format::RGBA32Float;
constexpr uint32_t   kMaxRayPayloadSize      = 4 * sizeof(uint32_t);
constexpr uint32_t   kMaxRayRecursion        = 1;
constexpr uint32_t   kUniformSampleGenerator = 1;
constexpr uint32_t   kTemporalPass           = 0;
constexpr uint32_t   kSpatialPass            = 1;

constexpr rhi::SubresourceRange kVBufferSubresource{.layer = 0, .layerCount = 1, .mip = 0, .mipCount = 1};

enum class LightGroup : uint32_t
{
    None        = 0,
    Emissive    = 1,
    Analytic    = 2,
    Environment = 3,
};

// Matches the structured buffer layout in restir.slang.
struct alignas(8) LightSampleRef
{
    LightGroup group;
    uint32_t   lightIndex;
    glm::vec2  uv;
};

struct ReservoirHistory
{
    LightSampleRef selectedLight;
    float          targetPdf;
    float          weightSum;
    uint32_t       sampleCount;
    uint32_t       padding;
};

static_assert(sizeof(LightSampleRef) == 16);
static_assert(offsetof(LightSampleRef, lightIndex) == 4);
static_assert(offsetof(LightSampleRef, uv) == 8);
static_assert(sizeof(ReservoirHistory) == 32);
static_assert(offsetof(ReservoirHistory, targetPdf) == 16);
static_assert(offsetof(ReservoirHistory, weightSum) == 20);
static_assert(offsetof(ReservoirHistory, sampleCount) == 24);

const RenderPassReflection::Field kPorts[]{
    {
        .name = kVBuffer,
        .resource = rhi::TextureDesc{
            .size = {0, 0, 1},
            .usage = rhi::TextureUsage::ShaderResource | rhi::TextureUsage::CopySource,
        },
        .visibility = RenderPassReflection::Visibility::Input,
    },
    {
        .name = kOutputColor,
        .resource = rhi::TextureDesc{.format = kOutputFormat, .usage = rhi::TextureUsage::UnorderedAccess},
        .visibility = RenderPassReflection::Visibility::Output,
        .textureMatch = RenderPassReflection::TextureMatch::Extent,
    },
};

void validateShaderLayout(rhi::IShaderProgram& program)
{
    const ShaderLayout layout(program);
    CHECK(
        layout.storageImageFormat(kOutputImage) == kOutputFormat,
        "storage image format differs for '{}'",
        kOutputImage
    );
}
}  // namespace

RestirPathTracer::RestirPathTracer(rhi::ComPtr<rhi::IDevice> device) :
    RenderPass(std::move(device), {.type = kType, .ports = kPorts})
{
}

RenderPassReflection RestirPathTracer::reflect(const ResourceCache::DefaultProperties& defaults)
{
    auto reflection = RenderPass::reflect(defaults);
    reflection.addInternal(kTemporalReservoirs, rhi::BufferDesc{
        .size = size_t(defaults.dims.x) * defaults.dims.y * sizeof(ReservoirHistory),
        .elementSize = sizeof(ReservoirHistory),
        .usage = rhi::BufferUsage::UnorderedAccess,
    });
    reflection.addInternal(kReservoirHistory, rhi::BufferDesc{
        .size = size_t(defaults.dims.x) * defaults.dims.y * sizeof(ReservoirHistory),
        .elementSize = sizeof(ReservoirHistory),
        .usage = rhi::BufferUsage::UnorderedAccess | rhi::BufferUsage::CopySource,
    });
    reflection.addInternal(kPreviousReservoirs, rhi::BufferDesc{
        .size = size_t(defaults.dims.x) * defaults.dims.y * sizeof(ReservoirHistory),
        .elementSize = sizeof(ReservoirHistory),
        .usage = rhi::BufferUsage::ShaderResource | rhi::BufferUsage::CopyDestination,
    });

    return reflection;
}

void RestirPathTracer::compile(RenderContext*, const CompileData& compileData)
{
    auto previousVBufferDesc = compileData.getTextureDesc(kVBuffer);
    previousVBufferDesc.usage = rhi::TextureUsage::ShaderResource | rhi::TextureUsage::CopyDestination;
    previousVBufferDesc.defaultState = rhi::ResourceState::ShaderResource;
    compileData.addInternalTexture(kPreviousVBuffer, previousVBufferDesc);

    rhi::FormatSupport support;
    rhiCheck(mpDevice->getFormatSupport(kOutputFormat, &support));
    CHECK(rhi::is_set(support, rhi::FormatSupport::ShaderUavStore),
          "RestirPathTracer requires RGBA32Float storage writes");
    sampleSeed = 0;
}

void RestirPathTracer::setScene(GpuScene* scene)
{
    tracer.reset();
    sampleSeed = 0;
    mpScene     = scene;
    if (!mpScene)
        return;

    ShaderDefines defines{
        {"HAS_ENV", "0"},
        {"SAMPLE_GENERATOR_TYPE", std::to_string(kUniformSampleGenerator)},
    };

    RayTracingProgram::Desc desc{
        .source                  = kShaderFile,
        .maxRecursion            = kMaxRayRecursion,
        .maxRayPayloadSize       = kMaxRayPayloadSize,
        .maxAttributeSizeInBytes = SceneAccelerationStructures::kTriangleAttributeSize,
        .validateLayout          = validateShaderLayout,
    };
    tracer.emplace(*mpDevice, std::move(desc), std::move(defines));
}

void RestirPathTracer::onSceneUpdates(RenderContext*, SceneUpdateFlags updates)
{
    // Camera motion is handled by temporal reprojection, not a full history reset.
    if ((updates & kSceneShadingUpdates) != SceneUpdateFlags::None)
        sampleSeed = 0;
}

void RestirPathTracer::execute(RenderContext* context, const RenderData& renderData)
{
    auto& dictionary = renderData.getDictionary();
    const auto refresh = dictionary.find(kRenderPassRefreshFlags);
    if (refresh != dictionary.end() && refresh->second != std::to_underlying(RenderPassRefreshFlags::None))
        sampleSeed = 0;

    auto& commands = *context->commands;

    if (!mpScene)
    {
        float clearColor[4]{};
        commands.clearTextureFloat(renderData.getTexture(kOutputColor), rhi::kEntireTexture, clearColor);
        return;
    }

    if (sampleSeed == 0)
    {
        commands.clearBuffer(renderData.getBuffer(kPreviousReservoirs));
        uint32_t invalidHit[4]{};
        commands.clearTextureUint(renderData.getTexture(kPreviousVBuffer), rhi::kEntireTexture, invalidHit);
    }

    auto& scene = *mpScene;
    scene.prepareEmissiveLights(commands);

    tracer->addDefine("USE_ANALYTIC_LIGHTS", scene.useAnalyticLights() ? "1" : "0");
    tracer->addDefine("USE_EMISSIVE_LIGHTS", scene.useEmissiveLights() ? "1" : "0");
    tracer->addDefine("HAS_ENV", scene.hasEnvironment() ? "1" : "0");

    const auto& version = tracer->getActiveVersion(*context->shaderManager);
    const rhi::ShaderCursor root(version.shaderObject);

    const auto uniforms = root["uniforms"].getDereferenced();
    rhiCheck(uniforms["sampleSeed"].setData(sampleSeed));
    const auto localAnalyticLightCount = scene.localAnalyticLightCount();
    rhiCheck(uniforms["localAnalyticLightCount"].setData(localAnalyticLightCount));
    rhiCheck(root[kVBuffer].setBinding(renderData.getTexture(kVBuffer)));
    rhiCheck(root[kPreviousVBuffer].setBinding(renderData.getTexture(kPreviousVBuffer)));
    rhiCheck(root[kOutputImage].setBinding(renderData.getTexture(kOutputColor)));
    rhiCheck(root[kReservoirHistory].setBinding(renderData.getBuffer(kReservoirHistory)));
    rhiCheck(root[kTemporalReservoirs].setBinding(renderData.getBuffer(kTemporalReservoirs)));
    rhiCheck(root[kPreviousReservoirs].setBinding(renderData.getBuffer(kPreviousReservoirs)));

    const auto dims = renderData.getDefaultTextureDims();
    rhiCheck(uniforms["spatialPass"].setData(kTemporalPass));
    scene.raytrace(commands, *version.pipeline, *version.shaderTable, *version.shaderObject, {dims.x, dims.y, 1});

    // Spatial reuse reads the completed temporal reservoirs and writes a separate history buffer.
    commands.globalBarrier();
    rhiCheck(uniforms["spatialPass"].setData(kSpatialPass));
    scene.raytrace(commands, *version.pipeline, *version.shaderTable, *version.shaderObject, {dims.x, dims.y, 1});

    auto* reservoirHistory = renderData.getBuffer(kReservoirHistory);
    commands.copyBuffer(
        renderData.getBuffer(kPreviousReservoirs), 0, reservoirHistory, 0, reservoirHistory->getDesc().size);

    auto* vbuffer = renderData.getTexture(kVBuffer);
    commands.copyTexture(
        renderData.getTexture(kPreviousVBuffer), kVBufferSubresource, {},
        vbuffer, kVBufferSubresource, {}, vbuffer->getDesc().size);

    ++sampleSeed;
}
