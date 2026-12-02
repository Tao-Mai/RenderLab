#pragma once

#include <slang-rhi.h>
#include <slang-rhi/shader-cursor.h>

#include "render/RhiUtils.h"

#include <initializer_list>
#include <string_view>
#include <type_traits>

class ShaderBinder
{
public:
    class Field
    {
    public:
        explicit Field(rhi::ShaderCursor cursor) : target(cursor) {}

        [[nodiscard]] Field operator[](std::string_view name) const { return Field(child(name)); }

        [[nodiscard]] rhi::ShaderCursor cursor() const { return target; }

        void operator=(rhi::ITexture* texture) const { rhiCheck(target.setBinding(texture)); }
        void operator=(rhi::IBuffer* buffer) const { rhiCheck(target.setBinding(buffer)); }
        void operator=(rhi::ISampler* sampler) const { rhiCheck(target.setBinding(sampler)); }
        void operator=(rhi::IAccelerationStructure* accel) const { rhiCheck(target.setBinding(accel)); }

        template <class T>
            requires(!std::is_pointer_v<std::decay_t<T>>)
        void operator=(const T& value) const
        {
            const auto destination = dereferenceIfBlock(target);
            rhiCheck(destination.setData(value));
        }

    private:
        [[nodiscard]] static rhi::ShaderCursor dereferenceIfBlock(rhi::ShaderCursor cursor)
        {
            if (!cursor.isValid())
                return cursor;

            const auto kind = cursor.getTypeLayout()->getKind();
            if (kind == slang::TypeReflection::Kind::ConstantBuffer ||
                kind == slang::TypeReflection::Kind::ParameterBlock)
                return cursor.getDereferenced();

            return cursor;
        }

        [[nodiscard]] rhi::ShaderCursor child(std::string_view name) const
        {
            const auto        parent = dereferenceIfBlock(target);
            rhi::ShaderCursor out;
            rhiCheck(parent.getField(name.data(), name.data() + name.size(), out));

            return out;
        }

        rhi::ShaderCursor target;
    };

    explicit ShaderBinder(rhi::IShaderObject* object) : rootObject(object), rootCursor(object) {}
    explicit ShaderBinder(rhi::ShaderCursor cursor) : rootObject(cursor.m_baseObject), rootCursor(cursor) {}

    [[nodiscard]] Field operator[](std::string_view name) const { return Field(rootCursor)[name]; }

    [[nodiscard]] rhi::IShaderObject& object() const { return *rootObject; }
    [[nodiscard]] rhi::ShaderCursor   cursor() const { return rootCursor; }

    template <class Data>
    void bindTextures(const Data& data, std::initializer_list<const char*> names) const
    {
        for (const auto* name : names)
            (*this)[name] = data.getTexture(name);
    }

    template <class Data>
    void bindBuffers(const Data& data, std::initializer_list<const char*> names) const
    {
        for (const auto* name : names)
            (*this)[name] = data.getBuffer(name);
    }

private:
    rhi::IShaderObject* rootObject;
    rhi::ShaderCursor   rootCursor;
};
