#pragma once

#include <cstdint>
#include <filesystem>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <initializer_list>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace pbrt
{
struct Parameter
{
    std::string              type;
    std::vector<std::string> values;
};

// Parameters belong to an external file. Type and value checks happen here.
struct Parameters
{
    std::string                                   location;
    std::map<std::string, Parameter, std::less<>> values;

    [[nodiscard]] const Parameter*      find(std::string_view name) const;
    [[nodiscard]] std::string           getString(std::string_view name, std::string_view defaultValue = "") const;
    [[nodiscard]] float                 getFloat(std::string_view name, float defaultValue) const;
    [[nodiscard]] bool                  getBool(std::string_view name, bool defaultValue) const;
    [[nodiscard]] glm::vec3             getRgb(std::string_view name, glm::vec3 defaultValue) const;
    [[nodiscard]] std::vector<float>    getFloats(std::string_view name, std::string_view type) const;
    [[nodiscard]] std::vector<uint32_t> getIndices(std::string_view name) const;
    void                                checkSupported(std::initializer_list<std::string_view> supported) const;
    void                                warnIgnored(std::initializer_list<std::string_view> ignored) const;
};

struct Entity
{
    std::string           type;
    Parameters            parameters;
    std::filesystem::path directory;
};

using MaterialRef = std::variant<std::monostate, uint32_t, std::string>;

struct Shape
{
    Entity                entity;
    glm::mat4             transform{1.0f};
    MaterialRef           material;
    std::optional<Entity> areaLight;
    bool                  reverseOrientation = false;
};

struct ParsedScene
{
    Entity                                       camera{"perspective", {}};
    glm::mat4                                    worldFromCamera{1.0f};
    std::vector<Entity>                          materials;
    std::map<std::string, uint32_t, std::less<>> namedMaterials;
    std::map<std::string, Entity, std::less<>>   textures;
    std::vector<Shape>                           shapes;
};

[[nodiscard]] ParsedScene parseScene(const std::filesystem::path& path);
}  // namespace pbrt
