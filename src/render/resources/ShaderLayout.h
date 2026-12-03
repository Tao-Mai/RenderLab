#pragma once

#include <slang-rhi.h>

#include <cstddef>
#include <string_view>

class ShaderLayout
{
public:
    explicit ShaderLayout(rhi::IShaderProgram& program);
    [[nodiscard]] rhi::Format storageImageFormat(std::string_view name) const;
    [[nodiscard]] size_t      typeStride(std::string_view name) const;

private:
    [[nodiscard]] slang::VariableLayoutReflection& parameter(std::string_view name) const;

    slang::ProgramLayout* reflection;
};
