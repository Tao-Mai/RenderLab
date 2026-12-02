/***************************************************************************
 # Copyright (c) 2015-23, NVIDIA CORPORATION. All rights reserved.
 #
 # Redistribution and use in source and binary forms, with or without
 # modification, are permitted provided that the following conditions
 # are met:
 #  * Redistributions of source code must retain the above copyright
 #    notice, this list of conditions and the following disclaimer.
 #  * Redistributions in binary form must reproduce the above copyright
 #    notice, this list of conditions and the following disclaimer in the
 #    documentation and/or other materials provided with the distribution.
 #  * Neither the name of NVIDIA CORPORATION nor the names of its
 #    contributors may be used to endorse or promote products derived
 #    from this software without specific prior written permission.
 #
 # THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS "AS IS" AND ANY
 # EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 # IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 # PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE COPYRIGHT OWNER OR
 # CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
 # EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 # PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
 # PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY
 # OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 # (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 # OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 **************************************************************************/
// Adapted to RenderLab from Falcor d3739467 PBRTImporter (default StandardMaterial path).
#include "asset/import/pbrt/Scene.h"

#include "core/Logger.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <fstream>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <iterator>
#include <set>
#include <type_traits>

namespace pbrt
{
namespace
{
    template <class T>
    T parseNumber(std::string_view text, const std::string& location)
    {
        if (text.starts_with('+'))
            text.remove_prefix(1);

        T          value{};
        const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
        CHECK(
            result.ec == std::errc{} && result.ptr == text.data() + text.size(),
            "{}: invalid number '{}'",
            location,
            text
        );
        if constexpr (std::is_floating_point_v<T>)
            CHECK(std::isfinite(value), "{}: nonfinite number '{}'", location, text);

        return value;
    }

    void checkParameter(
        const Parameter&   parameter,
        std::string_view   name,
        std::string_view   type,
        size_t             size,
        const std::string& location
    )
    {
        CHECK(
            parameter.type == type && parameter.values.size() == size,
            "{}: '{}' requires {} {} value(s), got {} {} value(s)",
            location,
            name,
            size,
            type,
            parameter.values.size(),
            parameter.type
        );
    }

    struct Token
    {
        std::string text;
        std::string location;
        bool        quoted = false;
    };

    class Lexer
    {
    public:
        explicit Lexer(const std::filesystem::path& path) : file(path.string())
        {
            std::ifstream stream(path, std::ios::binary);
            CHECK(stream, "cannot read PBRT scene: {}", file);
            contents.assign(std::istreambuf_iterator<char>{stream}, {});
            CHECK(!stream.bad(), "cannot read PBRT scene: {}", file);
            advance();
        }

        [[nodiscard]] const std::optional<Token>& peek() const { return current; }
        [[nodiscard]] std::filesystem::path directory() const { return std::filesystem::path{file}.parent_path(); }

        Token take()
        {
            CHECK(current, "{}:{}: unexpected end of PBRT file", file, line);
            auto result = std::move(*current);
            advance();

            return result;
        }

        std::string string()
        {
            const auto token = take();
            CHECK(token.quoted, "{}: expected a quoted string, got '{}'", token.location, token.text);

            return token.text;
        }

        float number()
        {
            const auto token = take();
            CHECK(!token.quoted, "{}: expected a number", token.location);

            return parseNumber<float>(token.text, token.location);
        }

        Parameters parameters(const std::string& location)
        {
            Parameters result{.location = location};
            while (current && current->quoted)
            {
                const auto declaration = take();
                const auto separator   = declaration.text.find_first_of(" \t\r\n");
                CHECK(
                    separator != std::string::npos,
                    "{}: invalid parameter declaration '{}'",
                    declaration.location,
                    declaration.text
                );
                const auto first = declaration.text.find_first_not_of(" \t\r\n", separator);
                CHECK(first != std::string::npos, "{}: missing parameter name", declaration.location);
                const auto last = declaration.text.find_last_not_of(" \t\r\n");
                const auto name = declaration.text.substr(first, last - first + 1);
                CHECK(
                    name.find_first_of(" \t\r\n") == std::string::npos,
                    "{}: invalid parameter name '{}'",
                    declaration.location,
                    name
                );

                Parameter parameter{.type = declaration.text.substr(0, separator)};
                auto      value = take();
                if (!value.quoted && value.text == "[")
                {
                    while (current && (current->quoted || current->text != "]"))
                    {
                        value = take();
                        CHECK(value.quoted || value.text != "[", "{}: nested parameter array", value.location);
                        parameter.values.push_back(std::move(value.text));
                    }
                    CHECK(current, "{}: unterminated parameter array", declaration.location);
                    take();
                }
                else
                {
                    CHECK(value.quoted || value.text != "]", "{}: unexpected ']'", value.location);
                    parameter.values.push_back(std::move(value.text));
                }
                CHECK(
                    result.values.emplace(name, std::move(parameter)).second,
                    "{}: duplicate parameter '{}'",
                    declaration.location,
                    name
                );
            }

            return result;
        }

    private:
        std::string          file;
        std::string          contents;
        size_t               offset = 0;
        uint32_t             line   = 1;
        std::optional<Token> current;

        void advance()
        {
            while (offset < contents.size())
            {
                const char character = contents[offset];
                if (character == '#')
                {
                    while (offset < contents.size() && contents[offset] != '\n')
                        ++offset;
                }
                else if (std::isspace(static_cast<unsigned char>(character)))
                {
                    line += character == '\n';
                    ++offset;
                }
                else
                    break;
            }
            if (offset == contents.size())
            {
                current.reset();

                return;
            }

            Token token{.location = std::format("{}:{}", file, line)};
            char  character = contents[offset++];
            if (character == '"')
            {
                token.quoted = true;
                bool closed  = false;
                while (offset < contents.size())
                {
                    character = contents[offset++];
                    if (character == '"')
                    {
                        closed = true;
                        break;
                    }
                    line += character == '\n';
                    if (character == '\\')
                    {
                        CHECK(offset < contents.size(), "{}: unfinished string escape", token.location);
                        character = contents[offset++];
                        switch (character)
                        {
                            case 'n':
                                character = '\n';
                                break;
                            case 'r':
                                character = '\r';
                                break;
                            case 't':
                                character = '\t';
                                break;
                            case '\\':
                            case '"':
                                break;
                            default:
                                LOG_FATAL("{}: unsupported string escape '\\{}'", token.location, character);
                        }
                    }
                    token.text += character;
                }
                CHECK(closed, "{}: unterminated quoted string", token.location);
            }
            else
            {
                token.text += character;
                if (character != '[' && character != ']')
                {
                    while (offset < contents.size())
                    {
                        character = contents[offset];
                        if (std::isspace(static_cast<unsigned char>(character)) || character == '#' ||
                            character == '[' || character == ']' || character == '"')
                            break;
                        token.text += character;
                        ++offset;
                    }
                }
            }
            current = std::move(token);
        }
    };

    struct GraphicsState
    {
        glm::mat4             transform{1.0f};
        MaterialRef           material;
        std::optional<Entity> areaLight;
        bool                  reverseOrientation = false;
    };

    class SceneParser
    {
    public:
        ParsedScene parse(const std::filesystem::path& path)
        {
            readFile(path);
            CHECK(inWorld, "{}: missing WorldBegin", path.string());
            CHECK(attributes.empty(), "{}: missing AttributeEnd", path.string());

            return std::move(scene);
        }

    private:
        ParsedScene                                   scene;
        GraphicsState                                 state;
        bool                                          inWorld = false;
        std::vector<GraphicsState>                    attributes;
        std::map<std::string, glm::mat4, std::less<>> coordinates;
        std::vector<std::filesystem::path>            includeStack;
        std::set<std::string, std::less<>>              mediumNames;

        static glm::vec3 vector(Lexer& lexer)
        {
            // Read sequentially: function argument evaluation order is unspecified.
            const float x = lexer.number();
            const float y = lexer.number();
            const float z = lexer.number();

            return {x, y, z};
        }

        static Entity entity(Lexer& lexer, const Token& directive)
        {
            const auto type = lexer.string();

            return {type, lexer.parameters(directive.location), lexer.directory()};
        }

        void readFile(const std::filesystem::path& path)
        {
            std::error_code error;
            const auto      file = std::filesystem::weakly_canonical(path, error);
            CHECK(!error, "cannot resolve PBRT file '{}': {}", path.string(), error.message());
            CHECK(
                std::ranges::find(includeStack, file) == includeStack.end(),
                "recursive PBRT Include: {}",
                file.string()
            );
            includeStack.push_back(file);
            Lexer lexer(file);
            while (lexer.peek())
            {
                const auto  directive = lexer.take();
                const auto& name      = directive.text;
                const auto& location  = directive.location;
                CHECK(!directive.quoted, "{}: expected a PBRT directive", location);

                if (name == "Include")
                {
                    readFile(file.parent_path() / lexer.string());
                }
                else if (name == "Identity")
                    state.transform = glm::mat4{1.0f};
                else if (name == "Translate")
                    state.transform = glm::translate(state.transform, vector(lexer));
                else if (name == "Scale")
                {
                    const auto scale = vector(lexer);
                    CHECK(scale.x != 0 && scale.y != 0 && scale.z != 0, "{}: singular scale", location);
                    state.transform = glm::scale(state.transform, scale);
                }
                else if (name == "Rotate")
                {
                    const float angle = lexer.number();
                    const auto  axis  = vector(lexer);
                    CHECK(glm::dot(axis, axis) > 0, "{}: zero rotation axis", location);
                    state.transform = glm::rotate(state.transform, glm::radians(angle), glm::normalize(axis));
                }
                else if (name == "LookAt")
                {
                    const auto eye    = vector(lexer);
                    const auto target = vector(lexer);
                    const auto up     = vector(lexer);
                    CHECK(glm::length(glm::cross(target - eye, up)) > 0, "{}: degenerate LookAt", location);
                    state.transform *= glm::lookAtLH(eye, target, up);
                }
                else if (name == "Transform" || name == "ConcatTransform")
                {
                    const auto begin = lexer.take();
                    CHECK(!begin.quoted && begin.text == "[", "{}: expected matrix '['", location);
                    glm::mat4 matrix;
                    for (size_t index = 0; index < 16; ++index)
                        glm::value_ptr(matrix)[index] = lexer.number();
                    const auto end = lexer.take();
                    CHECK(!end.quoted && end.text == "]", "{}: expected matrix ']'", location);
                    CHECK(glm::determinant(matrix) != 0.0f, "{}: singular transform", location);
                    // PBRT's row-vector matrix order becomes GLM's column-major storage.
                    state.transform = name == "Transform" ? matrix : state.transform * matrix;
                }
                else if (name == "CoordinateSystem")
                    coordinates.insert_or_assign(lexer.string(), state.transform);
                else if (name == "CoordSysTransform")
                {
                    const auto coordinate = lexer.string();
                    const auto found      = coordinates.find(coordinate);
                    CHECK(found != coordinates.end(), "{}: unknown coordinate system '{}'", location, coordinate);
                    state.transform = found->second;
                }
                else if (name == "Camera")
                {
                    CHECK(!inWorld, "{}: Camera must precede WorldBegin", location);
                    scene.camera          = entity(lexer, directive);
                    scene.worldFromCamera = glm::inverse(state.transform);
                    coordinates.insert_or_assign("camera", scene.worldFromCamera);
                }
                else if (name == "Film" || name == "Sampler" || name == "Integrator" || name == "PixelFilter" ||
                         name == "Accelerator")
                {
                    CHECK(!inWorld, "{}: {} must precede WorldBegin", location, name);
                    entity(lexer, directive);
                    LOG_INFO("{}: PBRT {} does not change RenderLab render settings (matching Falcor)", location, name);
                }
                else if (name == "WorldBegin")
                {
                    CHECK(!inWorld, "{}: duplicate WorldBegin", location);
                    inWorld         = true;
                    state.transform = glm::mat4{1.0f};
                    coordinates.insert_or_assign("world", state.transform);
                }
                else
                {
                    CHECK(inWorld, "{}: {} requires WorldBegin", location, name);
                    readWorldDirective(lexer, directive);
                }
            }
            includeStack.pop_back();
        }

        void readWorldDirective(Lexer& lexer, const Token& directive)
        {
            const auto& name     = directive.text;
            const auto& location = directive.location;
            if (name == "AttributeBegin")
                attributes.push_back(state);
            else if (name == "AttributeEnd")
            {
                CHECK(!attributes.empty(), "{}: unmatched AttributeEnd", location);
                state = std::move(attributes.back());
                attributes.pop_back();
            }
            else if (name == "ReverseOrientation")
                state.reverseOrientation = !state.reverseOrientation;
            else if (name == "Material")
            {
                const auto index = static_cast<uint32_t>(scene.materials.size());
                scene.materials.push_back(entity(lexer, directive));
                state.material = index;
            }
            else if (name == "MakeNamedMaterial")
            {
                const auto materialName = lexer.string();
                auto       parameters   = lexer.parameters(location);
                const auto type         = parameters.getString("type");
                CHECK(!type.empty(), "{}: missing material type", location);
                const auto index = static_cast<uint32_t>(scene.materials.size());
                CHECK(
                    scene.namedMaterials.emplace(materialName, index).second,
                    "{}: duplicate material '{}'",
                    location,
                    materialName
                );
                scene.materials.push_back({type, std::move(parameters), lexer.directory()});
            }
            else if (name == "NamedMaterial")
                state.material = lexer.string();
            else if (name == "Texture")
            {
                const auto textureName = lexer.string();
                const auto valueType = lexer.string();
                CHECK(valueType == "spectrum", "{}: unsupported texture value type '{}'", location, valueType);
                CHECK(scene.textures.emplace(textureName, entity(lexer, directive)).second,
                      "{}: duplicate texture '{}'", location, textureName);
            }
            else if (name == "MakeNamedMedium")
            {
                const auto mediumName = lexer.string();
                auto parameters = lexer.parameters(location);
                const auto type = parameters.getString("type");
                CHECK(type == "homogeneous", "{}: unsupported medium '{}'", location, type);
                parameters.checkSupported({"type", "scale", "sigma_a", "sigma_s"});
                (void)parameters.getFloat("scale", 1.0f);
                (void)parameters.getRgb("sigma_a", glm::vec3{0});
                (void)parameters.getRgb("sigma_s", glm::vec3{0});
                CHECK(mediumNames.insert(mediumName).second,
                      "{}: duplicate medium '{}'", location, mediumName);
                LOG_WARNING("{}: medium '{}' is not rendered; volume transport is unsupported", location, mediumName);
            }
            else if (name == "MediumInterface")
            {
                const auto inside = lexer.string();
                const auto outside = lexer.string();
                CHECK(inside.empty() || mediumNames.contains(inside), "{}: undefined medium '{}'", location, inside);
                CHECK(outside.empty() || mediumNames.contains(outside), "{}: undefined medium '{}'", location, outside);
            }
            else if (name == "AreaLightSource")
            {
                auto light = entity(lexer, directive);
                if (light.type.empty())
                    state.areaLight.reset();
                else
                    state.areaLight = std::move(light);
            }
            else if (name == "Shape")
                scene.shapes.push_back(
                    {entity(lexer, directive),
                     state.transform,
                     state.material,
                     state.areaLight,
                     state.reverseOrientation}
                );
            else
                LOG_FATAL("{}: unsupported PBRT v4 directive '{}'", location, name);
        }
    };
}  // namespace

const Parameter* Parameters::find(std::string_view name) const
{
    const auto found = values.find(name);

    return found == values.end() ? nullptr : &found->second;
}

std::string Parameters::getString(std::string_view name, std::string_view defaultValue) const
{
    const auto* parameter = find(name);
    if (!parameter)
        return std::string{defaultValue};

    checkParameter(*parameter, name, "string", 1, location);

    return parameter->values[0];
}

float Parameters::getFloat(std::string_view name, float defaultValue) const
{
    const auto* parameter = find(name);
    if (!parameter)
        return defaultValue;

    checkParameter(*parameter, name, "float", 1, location);

    return parseNumber<float>(parameter->values[0], location);
}

bool Parameters::getBool(std::string_view name, bool defaultValue) const
{
    const auto* parameter = find(name);
    if (!parameter)
        return defaultValue;

    checkParameter(*parameter, name, "bool", 1, location);
    const auto& value = parameter->values[0];
    CHECK(value == "true" || value == "false", "{}: invalid bool '{}'", location, value);

    return value == "true";
}

glm::vec3 Parameters::getRgb(std::string_view name, glm::vec3 defaultValue) const
{
    const auto* parameter = find(name);
    if (!parameter)
        return defaultValue;

    checkParameter(*parameter, name, "rgb", 3, location);
    glm::vec3 result;
    for (glm::length_t channel = 0; channel < 3; ++channel)
    {
        result[channel] = parseNumber<float>(parameter->values[channel], location);
        CHECK(result[channel] >= 0.0f, "{}: negative RGB value in '{}'", location, name);
    }

    return result;
}

std::vector<float> Parameters::getFloats(std::string_view name, std::string_view type) const
{
    const auto* parameter = find(name);
    if (!parameter)
        return {};

    CHECK(parameter->type == type, "{}: '{}' requires {}, got {}", location, name, type, parameter->type);
    std::vector<float> result;
    result.reserve(parameter->values.size());
    for (const auto& value : parameter->values)
        result.push_back(parseNumber<float>(value, location));

    return result;
}

std::vector<uint32_t> Parameters::getIndices(std::string_view name) const
{
    const auto* parameter = find(name);
    if (!parameter)
        return {};

    CHECK(parameter->type == "integer", "{}: '{}' requires integer indices", location, name);
    std::vector<uint32_t> result;
    result.reserve(parameter->values.size());
    for (const auto& value : parameter->values)
        result.push_back(parseNumber<uint32_t>(value, location));

    return result;
}

void Parameters::checkSupported(std::initializer_list<std::string_view> supported) const
{
    for (const auto& [name, parameter] : values)
        CHECK(
            std::ranges::find(supported, name) != supported.end(),
            "{}: unsupported PBRT parameter '{}'",
            location,
            name
        );
}

void Parameters::warnIgnored(std::initializer_list<std::string_view> ignored) const
{
    for (const auto name : ignored)
        if (find(name))
            LOG_WARNING("{}: PBRT parameter '{}' is ignored, matching Falcor", location, name);
}

ParsedScene parseScene(const std::filesystem::path& path) { return SceneParser{}.parse(path); }
}  // namespace pbrt
