#define PY_SSIZE_T_CLEAN
#include <Python.h>

#include "asset/import/PysceneImport.h"

#include "asset/AssetManager.h"
#include "asset/import/AssimpImport.h"
#include "asset/import/ImportId.h"
#include "core/Context.h"

#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>
#include <unordered_map>

namespace
{
constexpr char  kImporterCapsule[]    = "RenderLab.PysceneImport";
constexpr float kCameraFrameTolerance = 1e-4f;

struct PythonDeleter
{
    void operator()(PyObject* object) const { Py_XDECREF(object); }
};
using PythonObject = std::unique_ptr<PyObject, PythonDeleter>;

void checkPython(bool success)
{
    if (!success)
        PyErr_Print();
    CHECK(success, "Python scene execution failed; see traceback above");
}

class PythonRuntime
{
public:
    PythonRuntime()
    {
        PyConfig config;
        PyConfig_InitIsolatedConfig(&config);
        config.site_import    = 0;
        config.write_bytecode = 0;
        auto status           = PyConfig_SetBytesString(&config, &config.home, RENDERLAB_PYTHON_HOME);
        CHECK(!PyStatus_Exception(status), "Python configuration failed: {}", status.err_msg);
        status = Py_InitializeFromConfig(&config);
        CHECK(!PyStatus_Exception(status), "Python initialization failed: {}", status.err_msg);
        PyConfig_Clear(&config);

        {
            PythonObject directory{PyUnicode_DecodeFSDefault(RENDERLAB_PYSCENE_MODULE_DIRECTORY)};
            checkPython(directory && PyList_Insert(PySys_GetObject("path"), 0, directory.get()) == 0);
        }

        PyEval_SaveThread();
    }

    ~PythonRuntime()
    {
        PyGILState_Ensure();
        Py_FinalizeEx();
    }
};

class PythonScope
{
public:
    PythonScope()
    {
        static PythonRuntime runtime;
        state = PyGILState_Ensure();
    }
    ~PythonScope() { PyGILState_Release(state); }

private:
    PyGILState_STATE state;
};

std::string pythonString(PyObject* value)
{
    const char* text = PyUnicode_AsUTF8(value);
    checkPython(text != nullptr);

    return text;
}

float pythonFloat(PyObject* value)
{
    const auto number = static_cast<float>(PyFloat_AsDouble(value));
    checkPython(!PyErr_Occurred());
    CHECK(std::isfinite(number), "nonfinite number in Python scene");

    return number;
}

bool pythonBool(PyObject* value)
{
    CHECK(PyBool_Check(value), "Python scene property requires bool");

    return value == Py_True;
}

template <glm::length_t kSize>
glm::vec<kSize, float> pythonVector(PyObject* value)
{
    PythonObject sequence{PySequence_Fast(value, "expected a vector")};
    checkPython(sequence != nullptr);
    CHECK(PySequence_Fast_GET_SIZE(sequence.get()) == kSize, "expected {} vector components", kSize);
    glm::vec<kSize, float> result;
    for (glm::length_t index = 0; index < kSize; ++index)
        result[index] = pythonFloat(PySequence_Fast_GET_ITEM(sequence.get(), index));

    return result;
}

PythonObject attribute(PyObject* object, const char* name)
{
    PythonObject result{PyObject_GetAttrString(object, name)};
    checkPython(result != nullptr);

    return result;
}

float floatAttribute(PyObject* object, const char* name) { return pythonFloat(attribute(object, name).get()); }

glm::vec3 vectorAttribute(PyObject* object, const char* name) { return pythonVector<3>(attribute(object, name).get()); }

PyObject* pythonValue(const glm::vec3& value) { return Py_BuildValue("(fff)", value.x, value.y, value.z); }
PyObject* pythonValue(const glm::vec4& value) { return Py_BuildValue("(ffff)", value.x, value.y, value.z, value.w); }

float halfPrecision(float value) { return glm::unpackHalf1x16(glm::packHalf1x16(value)); }

glm::vec3 halfPrecision(const glm::vec3& value)
{
    return {halfPrecision(value.x), halfPrecision(value.y), halfPrecision(value.z)};
}

ModelImport::Camera readCamera(PyObject* value)
{
    const auto position  = vectorAttribute(value, "position");
    const auto direction = vectorAttribute(value, "target") - position;
    const auto sourceUp  = vectorAttribute(value, "up");
    const auto right     = glm::cross(direction, sourceUp);
    CHECK(glm::length(right) > 0 && glm::length(direction) > 0, "degenerate Python scene camera");
    const auto forward    = glm::normalize(direction);
    const auto worldRight = glm::cross(forward, glm::vec3{0, 1, 0});
    CHECK(glm::length(worldRight) > 0, "vertical cameras are not supported by RenderLab");
    const auto up          = glm::normalize(glm::cross(worldRight, forward));
    const auto projectedUp = glm::normalize(glm::cross(glm::normalize(right), forward));
    CHECK(glm::length(up - projectedUp) < kCameraFrameTolerance, "camera roll is not supported by RenderLab");
    CHECK(!pythonBool(attribute(value, "animated").get()), "animated Python scene cameras are not supported");
    const auto focalLength = floatAttribute(value, "focalLength");
    const auto frameHeight = floatAttribute(value, "frameHeight");
    CHECK(focalLength > 0 && frameHeight > 0);
    ModelImport::Camera camera{
        .position      = position,
        .direction     = forward,
        .fieldOfView   = glm::degrees(2.0f * std::atan(frameHeight / (2.0f * focalLength))),
        .nearPlane     = floatAttribute(value, "nearPlane"),
        .farPlane      = floatAttribute(value, "farPlane"),
        .lensRadius    = floatAttribute(value, "apertureRadius"),
        .focalDistance = floatAttribute(value, "focalDistance"),
    };
    CHECK(
        camera.nearPlane > 0 && camera.farPlane > camera.nearPlane && camera.lensRadius >= 0 && camera.focalDistance > 0
    );

    return camera;
}
}  // namespace

PysceneImport::PysceneImport(const std::filesystem::path& path) : ModelImport(path)
{
    PythonScope  scope;
    PythonObject module{PyImport_ImportModule("falcor")};
    checkPython(module != nullptr);
    PythonObject       loader{PyObject_GetAttrString(module.get(), "_loadScene")};
    PythonObject       capsule{PyCapsule_New(this, kImporterCapsule, nullptr)};
    static PyMethodDef kCallMethod{"scene", &PysceneImport::call, METH_VARARGS, nullptr};
    PythonObject       native{PyCFunction_New(&kCallMethod, capsule.get())};
    const auto         sourceUtf8 = source.u8string();
    PythonObject       filename{PyUnicode_DecodeUTF8(
        reinterpret_cast<const char*>(sourceUtf8.data()),
        static_cast<Py_ssize_t>(sourceUtf8.size()),
        "strict"
    )};
    checkPython(loader && native && filename);
    PythonObject result{PyObject_CallFunctionObjArgs(loader.get(), filename.get(), native.get(), nullptr)};
    checkPython(result != nullptr);
    for (const auto& material : materials)
        material.value.validate();
    LOG_INFO(
        "Python scene executed '{}': {} nodes, {} meshes, {} materials",
        source.string(),
        nodes.size(),
        meshes.size(),
        materials.size()
    );
}

PyObject* PysceneImport::call(PyObject* self, PyObject* arguments)
{
    auto* importer = static_cast<PysceneImport*>(PyCapsule_GetPointer(self, kImporterCapsule));

    return importer->invoke(arguments);
}

PyObject* PysceneImport::invoke(PyObject* arguments)
{
    const auto count = PyTuple_GET_SIZE(arguments);
    CHECK(count > 0);
    const auto             operationName = pythonString(PyTuple_GET_ITEM(arguments, 0));
    const std::string_view operation{operationName};
    const char*            command;
    if (operation.starts_with("material.") || operation == "materials.count")
        return materialOperation(operation, arguments);
    if (operation == "node.add")
        return addNode(arguments);
    if (operation == "mesh.add" || operation == "mesh.instance")
        return meshOperation(operation, arguments);
    if (operation == "light.add")
        return addLight(arguments);
    if (operation == "scene.import" || operation == "mesh.load" || operation == "environment.load")
    {
        const char* filename;
        if (!PyArg_ParseTuple(arguments, "ss", &command, &filename))
            return nullptr;
        const auto path = std::filesystem::u8path(filename);
        if (operation == "scene.import")
            importModel(path);
        else if (operation == "environment.load")
            environmentMap = AssetImporter::importEnvironmentMap({.source = path});
        else
        {
            const auto index = meshes.size();
            meshes.push_back({std::make_shared<AssimpImport>(path), std::nullopt, {}});

            return PyLong_FromSize_t(index);
        }

        Py_RETURN_NONE;
    }
    if (operation == "camera.set")
    {
        PyObject* value;
        if (!PyArg_ParseTuple(arguments, "sO", &command, &value))
            return nullptr;
        camera = readCamera(value);

        Py_RETURN_NONE;
    }
    return PyErr_Format(PyExc_ValueError, "unknown scene operation '%s'", operationName.c_str());
}

PyObject* PysceneImport::materialOperation(std::string_view operation, PyObject* arguments)
{
    const char* command;
    if (operation == "material.create" || operation == "material.find")
    {
        const char* name;
        if (!PyArg_ParseTuple(arguments, "ss", &command, &name))
            return nullptr;
        if (operation == "material.find")
        {
            for (size_t index = 0; index < materials.size(); ++index)
                if (materials[index].name == name)
                    return PyLong_FromSize_t(index);

            return PyErr_Format(PyExc_ValueError, "material '%s' not found in '%s'", name, source.string().c_str());
        }
        const auto index = materials.size();
        materials.push_back({name, {}});

        return PyLong_FromSize_t(index);
    }
    if (operation == "materials.count")
        return PyLong_FromSize_t(materials.size());
    if (operation == "material.get" || operation == "material.set")
    {
        unsigned int index;
        const char*  property;
        PyObject*    value = nullptr;
        if (!PyArg_ParseTuple(arguments, "sIs|O", &command, &index, &property, &value))
            return nullptr;
        CHECK(index < materials.size());
        auto&                  entry    = materials[index];
        auto&                  material = entry.value;
        const std::string_view name{property};
        if (operation == "material.get")
        {
            if (name == "name")
                return PyUnicode_FromString(entry.name.c_str());
            if (name == "baseColor")
                return pythonValue(material.baseColor);
            if (name == "specularParams")
                return pythonValue(material.specularParams);
            if (name == "emissiveColor")
                return pythonValue(material.emissiveColor);
            if (name == "transmissionColor")
                return pythonValue(material.transmissionColor);
            if (name == "roughness")
                return PyFloat_FromDouble(material.specularParams.g);
            if (name == "metallic")
                return PyFloat_FromDouble(material.specularParams.b);
            if (name == "emissiveFactor")
                return PyFloat_FromDouble(material.emissiveFactor);
            if (name == "indexOfRefraction")
                return PyFloat_FromDouble(material.indexOfRefraction);
            if (name == "specularTransmission")
                return PyFloat_FromDouble(material.specularTransmission);
            if (name == "diffuseTransmission")
                return PyFloat_FromDouble(material.diffuseTransmission);
            if (name == "doubleSided")
                return PyBool_FromLong(material.doubleSided);
            if (name == "thinSurface")
                return PyBool_FromLong(material.thinSurface);
            if (name == "alphaThreshold")
                return PyFloat_FromDouble(material.alphaCutoff);

            return PyErr_Format(PyExc_NotImplementedError, "RenderLab cannot read material property '%s'", property);
        }
        CHECK(value != nullptr);
        if (name == "name")
            entry.name = pythonString(value);
        else if (name == "baseColor")
            material.baseColor = glm::unpackHalf4x16(glm::packHalf4x16(pythonVector<4>(value)));
        else if (name == "specularParams")
            material.specularParams = glm::unpackHalf4x16(glm::packHalf4x16(pythonVector<4>(value)));
        else if (name == "emissiveColor")
            material.emissiveColor = pythonVector<3>(value);
        else if (name == "transmissionColor")
            material.transmissionColor = halfPrecision(pythonVector<3>(value));
        else if (name == "roughness")
            material.specularParams.g = halfPrecision(pythonFloat(value));
        else if (name == "metallic")
            material.specularParams.b = halfPrecision(pythonFloat(value));
        else if (name == "emissiveFactor")
            material.emissiveFactor = pythonFloat(value);
        else if (name == "indexOfRefraction")
            material.indexOfRefraction = halfPrecision(pythonFloat(value));
        else if (name == "specularTransmission")
            material.specularTransmission = halfPrecision(pythonFloat(value));
        else if (name == "diffuseTransmission")
            material.diffuseTransmission = halfPrecision(pythonFloat(value));
        else if (name == "doubleSided")
            material.doubleSided = pythonBool(value);
        else if (name == "thinSurface")
            material.thinSurface = pythonBool(value);
        else if (name == "alphaThreshold")
        {
            material.alphaCutoff = pythonFloat(value);
            material.alphaMode   = material.alphaCutoff > 0 ? AlphaMode::Mask : AlphaMode::Opaque;
        }
        else if (name == "nestedPriority" || name == "volumeAbsorption")
            LOG_WARNING(
                "Python scene '{}': material '{}' property '{}' is not rendered (nested media and volume absorption "
                "are unsupported)",
                source.string(),
                entry.name,
                name
            );
        else
            return PyErr_Format(PyExc_AttributeError, "unsupported material property '%s'", property);

        Py_RETURN_NONE;
    }
    return PyErr_Format(PyExc_ValueError, "unknown material operation");
}

PyObject* PysceneImport::meshOperation(std::string_view operation, PyObject* arguments)
{
    const char*  command;
    unsigned int first;
    unsigned int second;
    if (!PyArg_ParseTuple(arguments, "sII", &command, &first, &second))
        return nullptr;
    if (operation == "mesh.add")
    {
        CHECK(first < meshes.size() && second < materials.size());
        auto mesh            = meshes[first];
        mesh.materialIndices = {static_cast<int>(second)};
        const auto index     = meshes.size();
        meshes.push_back(std::move(mesh));

        return PyLong_FromSize_t(index);
    }
    CHECK(first < nodes.size() && second < meshes.size());
    CHECK(!meshes[second].materialIndices.empty(), "addTriangleMesh must precede addMeshInstance");
    nodes[first].meshes.push_back(second);

    Py_RETURN_NONE;
}

PyObject* PysceneImport::addNode(PyObject* arguments)
{
    const char* command;
    const char* name;
    PyObject*   translation;
    PyObject*   rotation;
    PyObject*   scaling;
    int         parent;
    if (!PyArg_ParseTuple(arguments, "ssOOOi", &command, &name, &translation, &rotation, &scaling, &parent))
        return nullptr;
    const auto angles = glm::radians(pythonVector<3>(rotation));
    auto world = glm::translate(glm::mat4{1.0f}, pythonVector<3>(translation)) * glm::mat4_cast(glm::quat{angles}) *
        glm::scale(glm::mat4{1.0f}, pythonVector<3>(scaling));
    CHECK(glm::determinant(world) != 0);
    CHECK(parent == -1 || (parent >= 0 && static_cast<size_t>(parent) < nodes.size()));
    if (parent >= 0)
        world = nodes[parent].world * world;
    const auto index = static_cast<uint32_t>(nodes.size());
    nodes.push_back({.index = index, .name = name, .world = world});

    return PyLong_FromUnsignedLong(index);
}

PyObject* PysceneImport::addLight(PyObject* arguments)
{
    const char* command;
    PyObject*   value;
    int         directional;
    if (!PyArg_ParseTuple(arguments, "sOp", &command, &value, &directional))
        return nullptr;
    const auto direction = vectorAttribute(value, "direction");
    CHECK(glm::length(direction) > 0);
    const auto forward      = glm::normalize(direction);
    const auto up           = std::abs(forward.y) > 0.999f ? glm::vec3{0, 0, 1} : glm::vec3{0, 1, 0};
    const auto position     = vectorAttribute(value, "position");
    const auto world        = glm::inverse(glm::lookAtRH(position, position + forward, up));
    const auto rgbIntensity = vectorAttribute(value, "intensity");
    CHECK(glm::all(glm::greaterThanEqual(rgbIntensity, glm::vec3{0})));
    const auto intensity     = std::max({rgbIntensity.x, rgbIntensity.y, rgbIntensity.z});
    const auto color         = intensity > 0 ? rgbIntensity / intensity : glm::vec3{0};
    const auto openingAngle  = floatAttribute(value, "openingAngle");
    const auto penumbraAngle = floatAttribute(value, "penumbraAngle");
    CHECK(openingAngle >= 0 && openingAngle <= glm::pi<float>() && penumbraAngle >= 0 && penumbraAngle <= openingAngle);
    nodes.push_back({
        .index = static_cast<uint32_t>(nodes.size()),
        .name  = pythonString(attribute(value, "name").get()),
        .world = world,
        .light = Light{
            .type           = directional ? Light::Type::Directional : Light::Type::Point,
            .localTransform = glm::mat4{1.0f},
            .color          = color,
            .intensity      = intensity,
            .openingAngle   = openingAngle,
            .penumbraAngle  = penumbraAngle
        },
    });

    Py_RETURN_NONE;
}

void PysceneImport::importModel(const std::filesystem::path& path)
{
    auto             importer = ModelImport::open(path);
    const auto&      ids      = importer->getMaterials();
    std::vector<int> materialIndices;
    for (size_t slot = 0; slot < ids.size(); ++slot)
    {
        materialIndices.push_back(static_cast<int>(materials.size()));
        auto value = context().assetManager->get(ids[slot]);
        value.id   = {};
        materials.push_back(
            {slot == 0 ? "" : importer->materialName(static_cast<uint32_t>(slot - 1)), std::move(value)}
        );
    }

    std::unordered_map<uint32_t, uint32_t> meshIndices;
    importer->visitNodes(
        [&](const Node& sourceNode)
        {
            auto node  = sourceNode;
            node.index = static_cast<uint32_t>(nodes.size());
            if (node.camera && !camera)
                camera = node.camera;
            node.camera.reset();
            for (auto& meshIndex : node.meshes)
            {
                auto [found, inserted] = meshIndices.try_emplace(meshIndex, static_cast<uint32_t>(meshes.size()));
                if (inserted)
                    meshes.push_back({importer, meshIndex, materialIndices});
                meshIndex = found->second;
            }
            nodes.push_back(std::move(node));
        }
    );
    if (importer->environmentMapId())
        environmentMap = importer->environmentMapId();
}

void PysceneImport::visitNodes(const std::function<void(const Node&)>& visitor, float importScale) const
{
    const auto root = glm::scale(glm::mat4{1.0f}, glm::vec3{importScale});
    if (camera)
    {
        auto scaled = *camera;
        scaled.position *= importScale;
        scaled.nearPlane *= importScale;
        scaled.farPlane *= importScale;
        scaled.lensRadius *= importScale;
        scaled.focalDistance *= importScale;
        visitor({.index = static_cast<uint32_t>(nodes.size()), .name = "Camera", .world = root, .camera = scaled});
    }
    for (const auto& sourceNode : nodes)
    {
        auto node  = sourceNode;
        node.world = root * node.world;
        visitor(node);
    }
}

AssetImporter::PreparedMesh PysceneImport::readMesh(std::optional<uint32_t> meshIndex) const
{
    const auto prepare = [&](uint32_t index)
    {
        CHECK(index < meshes.size(), "Python scene mesh index {} is out of range in '{}'", index, source.string());
        const auto& mesh   = meshes[index];
        auto        result = mesh.importer->prepareMesh(mesh.meshIndex);
        for (auto& submesh : result.submeshes)
            submesh.materialIndex = mesh.materialIndices.size() == 1
                ? mesh.materialIndices[0]
                : mesh.materialIndices[static_cast<size_t>(submesh.materialIndex + 1)];

        return result;
    };
    if (meshIndex)
        return prepare(*meshIndex);

    AssetImporter::PreparedMesh result;
    for (const auto& node : nodes)
        for (auto index : node.meshes)
        {
            const auto mesh        = prepare(index);
            const auto firstVertex = static_cast<uint32_t>(result.geometry.vertices.size());
            const auto firstIndex  = static_cast<uint32_t>(result.geometry.indices.size());
            result.geometry.vertices
                .insert(result.geometry.vertices.end(), mesh.geometry.vertices.begin(), mesh.geometry.vertices.end());
            for (auto vertexIndex : mesh.geometry.indices)
                result.geometry.indices.push_back(firstVertex + vertexIndex);
            asset_import::transformVertices(result.geometry, firstVertex, node.world);
            if (glm::determinant(glm::mat3{node.world}) < 0)
                for (size_t offset = firstIndex; offset < result.geometry.indices.size(); offset += 3)
                    std::swap(result.geometry.indices[offset + 1], result.geometry.indices[offset + 2]);
            for (auto submesh : mesh.submeshes)
            {
                submesh.firstIndex += firstIndex;
                result.submeshes.push_back(submesh);
            }
        }

    return result;
}

std::vector<StandardMaterial::ID> PysceneImport::importMaterials()
{
    std::vector<StandardMaterial::ID> ids{BuiltinAssets::Material::white};
    for (size_t index = 0; index < materials.size(); ++index)
    {
        auto material = materials[index].value;
        material.id =
            asset_import::nextId<StandardMaterial>(std::format("{}_material{}", source.stem().string(), index));
        ids.push_back(context().assetManager->save(std::move(material)));
    }

    return ids;
}
