#include "render/resources/ShaderManager.h"

#include "core/Logger.h"
#include "core/Json.h"
#include "render/RhiUtils.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <format>
#include <mutex>
#include <optional>
#include <set>
#include <utility>

namespace
{
namespace fs = std::filesystem;

const fs::path kShaderDirectory{RENDERLAB_SHADER_DIRECTORY};
const fs::path kShaderSourceDirectory = kShaderDirectory / "source";
const fs::path kShaderCacheDirectory = kShaderDirectory / "cache";

std::optional<std::string> readFile(const fs::path& file)
{
    std::ifstream input(file, std::ios::binary | std::ios::ate);
    if (!input)
        return std::nullopt;
    const auto size = input.tellg();
    if (size < 0)
        return std::nullopt;

    std::string bytes(static_cast<size_t>(size), '\0');
    input.seekg(0);
    if (!input.read(bytes.data(), static_cast<std::streamsize>(bytes.size())))
        return std::nullopt;
    return bytes;
}

bool writeFile(const fs::path& file, std::string_view bytes)
{
    std::error_code error;
    fs::create_directories(file.parent_path(), error);
    if (error)
        return false;

    static std::atomic<uint64_t> nextTemporary{};
    auto temporary = file;
    temporary += std::format(".{}.{}.tmp", std::chrono::steady_clock::now().time_since_epoch().count(),
        nextTemporary.fetch_add(1, std::memory_order_relaxed));
    std::ofstream output(temporary, std::ios::binary | std::ios::noreplace);
    if (!output)
        return false;

    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    output.close();
    if (output)
    {
        fs::rename(temporary, file, error);
        if (!error)
            return true;
    }
    fs::remove(temporary, error);
    return false;
}

void removeCacheFile(const fs::path& file)
{
    std::error_code error;
    fs::remove(file, error);
    CHECK(!error, "failed to remove shader cache '{}': {}", file.string(), error.message());
}

uint64_t hashIdentity(std::string_view text)
{
    constexpr uint64_t kFnvOffset = 14695981039346656037ull;
    constexpr uint64_t kFnvPrime  = 1099511628211ull;
    uint64_t hash = kFnvOffset;
    for (const unsigned char byte : text)
        hash = (hash ^ byte) * kFnvPrime;
    return hash;
}

std::string_view blobBytes(ISlangBlob& blob)
{
    return {static_cast<const char*>(blob.getBufferPointer()), blob.getBufferSize()};
}

std::string bytecodeKey(ISlangBlob& key)
{
    static const auto kCompiler = std::format("{:016x}", hashIdentity(spGetBuildTagString()));
    constexpr std::string_view kHex = "0123456789abcdef";
    std::string name = kCompiler;
    for (const unsigned char byte : blobBytes(key))
    {
        name += kHex[byte >> 4];
        name += kHex[byte & 0xf];
    }
    return name;
}

fs::path bytecodeFile(std::string_view key)
{
    return kShaderCacheDirectory / "bytecode" / (std::string{key} + ".bin");
}

class ShaderBytecodeCache final : public rhi::IPersistentCache
{
public:
    SLANG_NO_THROW SlangResult SLANG_MCALL queryInterface(const SlangUUID& uuid, void** object) override
    {
        if (uuid == ISlangUnknown::getTypeGuid() || uuid == rhi::IPersistentCache::getTypeGuid())
        {
            *object = static_cast<rhi::IPersistentCache*>(this);
            addRef();
            return SLANG_OK;
        }
        *object = nullptr;
        return SLANG_E_NO_INTERFACE;
    }

    SLANG_NO_THROW uint32_t SLANG_MCALL addRef() override { return ++references; }

    SLANG_NO_THROW uint32_t SLANG_MCALL release() override
    {
        const auto remaining = --references;
        if (remaining == 0)
            delete this;
        return remaining;
    }

    SLANG_NO_THROW SlangResult SLANG_MCALL queryCache(ISlangBlob* key, ISlangBlob** data) override
    {
        const auto name = bytecodeKey(*key);
        const std::lock_guard lock(mutex);
        *data = nullptr;
        if (retired.contains(name))
            return SLANG_E_NOT_FOUND;

        const auto bytes = readFile(bytecodeFile(name));
        if (!bytes || bytes->empty())
            return SLANG_E_NOT_FOUND;
        *data = slang_createBlob(bytes->data(), bytes->size());
        return *data ? SLANG_OK : SLANG_FAIL;
    }

    SLANG_NO_THROW SlangResult SLANG_MCALL writeCache(ISlangBlob* key, ISlangBlob* data) override
    {
        const auto name = bytecodeKey(*key);
        const std::lock_guard lock(mutex);
        return retired.contains(name) || writeFile(bytecodeFile(name), blobBytes(*data)) ? SLANG_OK : SLANG_FAIL;
    }

    void retire(std::span<const std::string> keys)
    {
        const std::lock_guard lock(mutex);
        for (const auto& key : keys)
        {
            removeCacheFile(bytecodeFile(key));
            // A pipeline can still finish compiling on a worker after its cache has been invalidated.
            retired.insert(key);
        }
    }

    void activate(std::span<const std::string> keys)
    {
        const std::lock_guard lock(mutex);
        for (const auto& key : keys)
            retired.erase(key);
    }

private:
    std::atomic<uint32_t> references{1};
    std::mutex mutex;
    std::set<std::string, std::less<>> retired;
};

ShaderBytecodeCache& bytecodeCache()
{
    static const auto kCache = []
    {
        rhi::ComPtr<ShaderBytecodeCache> cache;
        cache.attach(new ShaderBytecodeCache);
        return cache;
    }();
    return *kCache.get();
}

std::vector<std::string> cachedBytecodeKeys(std::span<const std::string> keys)
{
    std::vector<std::string> result;
    for (const auto& name : keys)
        if (!name.empty() && std::ranges::all_of(name, [](char digit)
            { return (digit >= '0' && digit <= '9') || (digit >= 'a' && digit <= 'f'); }))
            result.push_back(name);

    return result;
}

rhi::ComPtr<slang::ISession> createSourceSession(slang::IGlobalSession& globalSession, const ShaderDefines& defines)
{
    const auto source = kShaderSourceDirectory.string();
    const auto output = kShaderDirectory.parent_path().string();
    // Slang records the generated module source relative to the build output directory.
    const std::array searchPaths{source.c_str(), output.c_str()};

    std::vector<slang::PreprocessorMacroDesc> macros;
    macros.reserve(defines.size());
    for (const auto& [name, value] : defines)
        macros.push_back({name.c_str(), value.c_str()});

    slang::TargetDesc target;
    target.format                      = SLANG_SPIRV;
    target.profile                     = globalSession.findProfile("spirv_1_4");
    target.forceGLSLScalarBufferLayout = true;

    slang::SessionDesc desc;
    desc.targets                 = &target;
    desc.targetCount             = 1;
    desc.defaultMatrixLayoutMode = SLANG_MATRIX_LAYOUT_COLUMN_MAJOR;
    desc.searchPaths             = searchPaths.data();
    desc.searchPathCount         = searchPaths.size();
    desc.preprocessorMacros      = macros.data();
    desc.preprocessorMacroCount  = macros.size();
    rhi::ComPtr<slang::ISession> session;
    rhiCheck(globalSession.createSession(desc, session.writeRef()));

    return session;
}

fs::path prepareCompileFile(
    const fs::path& sourceFile, std::string_view source, std::span<const std::string> includes, std::string_view cacheName
)
{
    if (includes.empty())
        return sourceFile;

    const auto  compileFile = kShaderCacheDirectory / "modules" / (std::string{cacheName} + ".slang");
    std::string input;
    for (const auto& include : includes)
        input.append("#include \"").append(include).append("\"\n");
    input.append("#include \"").append(source).append("\"\n");

    if (readFile(compileFile) != input)
        CHECK(writeFile(compileFile, input), "failed to write Slang source '{}'", compileFile.string());

    return compileFile;
}

rhi::ComPtr<rhi::IShaderProgram> linkAndCreateProgram(
    rhi::IDevice&              device,
    slang::ISession&           session,
    slang::IModule&            module,
    std::string_view           sourceLabel,
    std::span<const std::string> entries,
    std::string_view           filename,
    std::vector<std::string>&  outEntryKeys
)
{
    std::vector<rhi::ComPtr<slang::IEntryPoint>> entryPoints;
    std::vector<slang::IComponentType*>          components{&module};
    entryPoints.reserve(entries.size());
    components.reserve(1 + entries.size());
    for (const auto& entryName : entries)
    {
        auto& entry = entryPoints.emplace_back();
        rhiCheck(module.findEntryPointByName(entryName.c_str(), entry.writeRef()));
        components.push_back(entry);
    }

    rhi::ComPtr<ISlangBlob>            diagnostics;
    rhi::ComPtr<slang::IComponentType> composite;
    rhiCheck(session.createCompositeComponentType(
        components.data(), components.size(), composite.writeRef(), diagnostics.writeRef()
    ));

    rhi::ComPtr<slang::IComponentType> linked;
    const auto                         linkResult = composite->link(linked.writeRef(), diagnostics.writeRef());
    CHECK(
        SLANG_SUCCEEDED(linkResult),
        "failed to link '{}': {}",
        filename,
        diagnostics ? static_cast<const char*>(diagnostics->getBufferPointer()) : ""
    );

    outEntryKeys.clear();
    outEntryKeys.reserve(entries.size());
    for (size_t index = 0; index < entries.size(); ++index)
    {
        rhi::ComPtr<ISlangBlob> entryKey;
        linked->getEntryPointHash(static_cast<SlangInt>(index), 0, entryKey.writeRef());
        outEntryKeys.push_back(bytecodeKey(*entryKey.get()));
    }
    bytecodeCache().activate(outEntryKeys);

    const std::string       label{sourceLabel};
    rhi::ShaderProgramDesc  programDesc;
    programDesc.label            = label.c_str();
    programDesc.slangGlobalScope = linked;

    rhi::ComPtr<rhi::IShaderProgram> shader;
    rhiCheck(device.createShaderProgram(programDesc, shader.writeRef()));

    return shader;
}
}  // namespace

rhi::IPersistentCache* ShaderManager::persistentCache() { return &bytecodeCache(); }

void ShaderManager::init(rhi::IDevice* targetDevice) { device = targetDevice; }

void ShaderManager::shutdown() noexcept
{
    variants.clear();
    device = nullptr;
}

rhi::IShaderProgram* ShaderManager::getProgram(
    std::string_view                  source,
    std::vector<std::string>          entries,
    const ShaderDefines&              defines,
    std::span<const std::string_view> includes
)
{
    ProgramKey key{std::string{source}, std::move(entries), defines, {includes.begin(), includes.end()}};
    const auto keyJson    = asset_json::write(key, "shader program key");
    const auto cacheName  = std::format("{}-{:016x}", fs::path(key.source).stem().string(), hashIdentity(keyJson));
    const auto cacheFile  = kShaderCacheDirectory / "modules" / (cacheName + ".bin");
    const auto sourceFile = kShaderSourceDirectory / key.source;
    const auto compileFile = prepareCompileFile(sourceFile, key.source, key.includes, cacheName);

    rhi::ComPtr<slang::ISession> deviceSession;
    rhiCheck(device->getSlangSession(deviceSession.writeRef()));
    auto            session      = createSourceSession(*deviceSession->getGlobalSession(), defines);
    const auto      filename     = compileFile.generic_string();
    std::error_code error;
    const bool      sourceExists = fs::is_regular_file(sourceFile, error);

    if (const auto found = variants.find(key); sourceExists && found != variants.end())
    {
        const auto& current = found->second.back();
        if (session->isBinaryModuleUpToDate(filename.c_str(), current.module))
            return current.shader;
    }

    rhi::ComPtr<ISlangBlob> moduleBlob;
    rhi::ComPtr<ISlangBlob> diagnostics;
    slang::IModule*         module = loadCachedModule(*session, key, cacheFile, filename, sourceExists, moduleBlob);

    const bool compiledFromSource = module == nullptr;
    if (compiledFromSource)
        module = session->loadModule(filename.c_str(), diagnostics.writeRef());
    CHECK(
        module,
        "failed to load Slang module '{}': {}",
        filename,
        diagnostics ? static_cast<const char*>(diagnostics->getBufferPointer()) : ""
    );

    std::vector<std::string> entryKeys;
    auto shader = linkAndCreateProgram(*device, *session, *module, key.source, key.entries, filename, entryKeys);

    if (compiledFromSource)
        saveModuleCache(cacheFile, key, *module, entryKeys, moduleBlob);

    auto& versions = variants[std::move(key)];
    if (!versions.empty())
        versions.back().module.setNull();

    // Existing pipelines can still hold the previous shader and its Slang session.
    return versions.emplace_back(std::move(session), std::move(shader), std::move(moduleBlob)).shader;
}

slang::IModule* ShaderManager::loadCachedModule(
    slang::ISession&         session,
    const ProgramKey&        key,
    const std::filesystem::path& cacheFile,
    const std::string&       filename,
    bool                     sourceExists,
    rhi::ComPtr<ISlangBlob>& outBlob
) const
{
    const auto cached = readFile(cacheFile);
    if (!cached)
        return nullptr;

    std::optional<CacheHeader> header;
    rhi::ComPtr<ISlangBlob>    diagnostics;
    const auto                 split = cached->find('\n');
    if (split != std::string::npos && split + 1 < cached->size())
    {
        if (auto decoded = asset_json::read<CacheHeader>(std::string_view(*cached).substr(0, split)); decoded)
            header.emplace(std::move(*decoded));

        if (header && header->program == key && sourceExists)
        {
            const auto bytes = std::string_view(*cached).substr(split + 1);
            outBlob.attach(slang_createBlob(bytes.data(), bytes.size()));
            if (session.isBinaryModuleUpToDate(filename.c_str(), outBlob))
                if (auto* loaded = session.loadModuleFromIRBlob(
                        header->module.c_str(), filename.c_str(), outBlob, diagnostics.writeRef()
                    ))
                    return loaded;
        }
    }

    if (header)
        bytecodeCache().retire(cachedBytecodeKeys(header->bytecode));
    removeCacheFile(cacheFile);
    outBlob.setNull();

    return nullptr;
}

void ShaderManager::saveModuleCache(
    const std::filesystem::path& cacheFile,
    const ProgramKey&            key,
    slang::IModule&              module,
    const std::vector<std::string>& entryKeys,
    rhi::ComPtr<ISlangBlob>&     outBlob
) const
{
    rhiCheck(module.serialize(outBlob.writeRef()));
    auto contents = asset_json::write(CacheHeader{key, module.getName(), entryKeys}, "shader cache header");
    contents.push_back('\n');
    contents.append(blobBytes(*outBlob.get()));
    CHECK(writeFile(cacheFile, contents), "failed to write shader cache '{}'", cacheFile.string());
}
