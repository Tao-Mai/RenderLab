#pragma once

#include "core/Json.h"

#include <rfl/from_generic.hpp>
#include <rfl/to_generic.hpp>

// An empty object selects the graph's defaults. An override contains its complete settings.
class GraphParameters
{
public:
    using ReflectionType = rfl::Generic::Object;

    GraphParameters() = default;
    explicit GraphParameters(ReflectionType fields) : fields(std::move(fields)) {}

    [[nodiscard]] const ReflectionType& reflection() const { return fields; }

    template <class Settings>
    [[nodiscard]] Settings get(std::string_view graphName) const
    {
        if (fields.empty())
            return {};

        auto settings = rfl::from_generic<Settings, rfl::NoExtraFields, rfl::NoOptionals, rfl::EnumNamesOnly>(fields);
        CHECK(settings.has_value(), "invalid settings for graph '{}': {}", graphName, settings.error().what());

        return std::move(*settings);
    }

    template <class Settings>
    static GraphParameters from(const Settings& settings)
    {
        if (settings == Settings{})
            return {};

        auto value = rfl::to_generic<rfl::NoOptionals>(settings);

        return GraphParameters{std::get<ReflectionType>(std::move(value.get()))};
    }

    bool operator==(const GraphParameters&) const = default;

private:
    ReflectionType fields;
};

namespace rfl::parsing
{
// The graph has already encoded its values. Preserve the raw JSON object.
template <class Reader, class Writer, class Processors>
    requires(!std::same_as<Processors, rfl::Processors<>>)
struct Parser<Reader, Writer, GraphParameters, Processors> : Parser<Reader, Writer, GraphParameters, rfl::Processors<>>
{
};
}  // namespace rfl::parsing
