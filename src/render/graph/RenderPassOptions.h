#pragma once

#include "core/Json.h"

#include <map>
#include <rfl/from_generic.hpp>
#include <rfl/to_generic.hpp>
#include <string>
#include <string_view>
#include <utility>

class RenderPassOptions
{
public:
    using ReflectionType = std::map<std::string, rfl::Generic, std::less<>>;

    RenderPassOptions() = default;
    explicit RenderPassOptions(ReflectionType overrides) : overrides(std::move(overrides)) {}

    [[nodiscard]] const ReflectionType& reflection() const { return overrides; }

    template <class Settings>
    [[nodiscard]] Settings get(std::string_view name) const
    {
        const auto found = overrides.find(name);
        if (found == overrides.end())
            return {};

        auto settings = rfl::
            from_generic<Settings, rfl::NoExtraFields, rfl::NoOptionals, rfl::EnumNamesOnly, rfl::AddTagsToVariants>(
                found->second
            );
        CHECK(settings.has_value(), "invalid pass settings '{}': {}", name, settings.error().what());

        return std::move(*settings);
    }

    template <class Settings>
    void set(std::string_view name, const Settings& settings)
    {
        if (settings == Settings{})
        {
            overrides.erase(std::string{name});

            return;
        }

        overrides.insert_or_assign(
            std::string{name},
            rfl::to_generic<rfl::NoOptionals, rfl::AddTagsToVariants>(settings)
        );
    }

    bool operator==(const RenderPassOptions&) const = default;

private:
    ReflectionType overrides;
};

namespace rfl::parsing
{
template <class Reader, class Writer, class Processors>
struct Parser<Reader, Writer, RenderPassOptions, Processors>
{
    // Override values are already serialized. Generic's internal variant must stay untagged.
    using ValueParser = Parser<Reader, Writer, RenderPassOptions::ReflectionType, rfl::Processors<>>;

    static rfl::Result<RenderPassOptions> read(const Reader& reader, const auto& value)
    {
        return ValueParser::read(reader, value)
            .transform([](RenderPassOptions::ReflectionType overrides)
                       { return RenderPassOptions{std::move(overrides)}; });
    }

    template <class Parent>
    static void write(const Writer& writer, const RenderPassOptions& options, const Parent& parent)
    {
        ValueParser::write(writer, options.reflection(), parent);
    }
};
}  // namespace rfl::parsing
