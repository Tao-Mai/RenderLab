#include "editor/EditorUi.h"

#include "asset/AssetManager.h"
#include "core/Config.h"
#include "editor/Editor.h"
#include "editor/Gui.h"
#include "render/Renderer.h"
#include "scene/SceneManager.h"

#include <algorithm>
#include <format>
#include <imgui.h>
#include <imgui_internal.h>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
constexpr float kEditorWidthRatio     = 0.24f;
constexpr float kHierarchyWidthRatio  = 0.23f;

constexpr double kFpsUpdateIntervalSeconds = 0.5;

std::optional<Scene::ID> drawSceneSelector()
{
    const auto& current = SceneManager::get().scene().id;
    std::optional<Scene::ID> chosen;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    if (ImGui::BeginCombo("##Scene", current.c_str()))
    {
        auto& assets = AssetManager::get();
        const auto rawSceneIds = assets.ids<Scene>();
        std::vector<Scene::ID> sceneIds(rawSceneIds.begin(), rawSceneIds.end());
        std::ranges::sort(sceneIds, {}, &Scene::ID::value);
        for (const auto& id : sceneIds)
        {
            if (assets.get(id).kind != Scene::Kind::Environment)
                continue;

            const bool selected = id == current;
            if (ImGui::Selectable(id.c_str(), selected) && !selected)
                chosen = id;
            if (selected)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }

    return chosen;
}

void drawSceneLayers()
{
    auto& sceneManager = SceneManager::get();
    auto& assets = AssetManager::get();
    const auto& scene = sceneManager.scene();
    std::vector<const SceneLayer*> layers;
    for (const auto& id : assets.ids<SceneLayer>())
    {
        const auto& layer = assets.get(id);
        if (layer.baseScene == scene.id)
            layers.push_back(&layer);
    }
    if (layers.empty())
        return;

    std::ranges::sort(layers, {}, [](const SceneLayer* layer)
    {
        return std::pair{layer->analyticLights.size(), std::string_view{layer->name}};
    });

    ImGui::SeparatorText("Scene layer");
    if (!scene.defaultLayer && ImGui::RadioButton("No layer", sceneManager.layerId().empty()))
        sceneManager.setLayer({});

    for (const auto* layer : layers)
    {
        const IDScope id(layer);
        if (ImGui::RadioButton(layer->name.c_str(), sceneManager.layerId() == layer->id))
            sceneManager.setLayer(layer->id);
    }
}

void drawCamera()
{
    if (!ImGui::CollapsingHeader("Camera", ImGuiTreeNodeFlags_DefaultOpen))
        return;

    auto& sceneManager = SceneManager::get();
    if (ImGui::Button("Capture"))
        sceneManager.captureCamera();
    ImGui::SetItemTooltip("Add a camera capture to this scene and use it the next time the scene is loaded.");

    ImGui::SameLine();
    const auto& captures = sceneManager.scene().cameraCaptures;
    ImGui::BeginDisabled(captures.empty());
    if (ImGui::BeginCombo("Load", "Select capture"))
    {
        for (std::size_t captureIndex = captures.size(); captureIndex-- > 0;)
        {
            const auto label = std::format("Capture {}", captureIndex + 1);
            if (ImGui::Selectable(label.c_str()))
            {
                sceneManager.loadCamera(captureIndex);
                Editor::get().camera().resetNavigation();
            }
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Restore a camera capture from this scene. Most recent first.");
}
}  // namespace

void EditorUI::beginFrame(bool showObjectList)
{
    const ImGuiIO& io = ImGui::GetIO();

    fpsElapsedSeconds += io.DeltaTime;
    ++fpsFrameCount;
    if (fpsElapsedSeconds >= kFpsUpdateIntervalSeconds)
    {
        displayedFps = static_cast<float>(fpsFrameCount / fpsElapsedSeconds);
        fpsElapsedSeconds = 0.0;
        fpsFrameCount = 0;
    }

    const auto* viewport = ImGui::GetMainViewport();
    constexpr auto kDockFlags = ImGuiDockNodeFlags_PassthruCentralNode | ImGuiDockNodeFlags_NoDockingOverCentralNode;
    const ImGuiID dockspace = ImGui::DockSpaceOverViewport(0, viewport, kDockFlags);
    if (editorDockId && showObjectList == (hierarchyDockId != 0))
        return;

    ImGui::DockBuilderRemoveNode(dockspace);
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace | kDockFlags);
    ImGui::DockBuilderSetNodeSize(dockspace, viewport->WorkSize);
    ImGuiID center;
    editorDockId = ImGui::DockBuilderSplitNode(dockspace, ImGuiDir_Right, kEditorWidthRatio, nullptr, &center);
    ImGui::DockBuilderDockWindow("Editor", editorDockId);
    hierarchyDockId = 0;
    if (showObjectList)
    {
        hierarchyDockId = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, kHierarchyWidthRatio, nullptr, nullptr);
        ImGui::DockBuilderDockWindow("Scene Objects", hierarchyDockId);
    }
    ImGui::DockBuilderFinish(dockspace);
}

bool EditorUI::wantsInput() const
{
    const auto& io = ImGui::GetIO();

    return io.WantCaptureMouse || io.WantCaptureKeyboard;
}

void EditorUI::drawSceneList() const
{
    if (!hierarchyDockId)
        return;

    ImGui::SetNextWindowDockID(hierarchyDockId, ImGuiCond_Always);
    constexpr ImGuiWindowFlags kWindowFlags =
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::Begin("Scene Objects", nullptr, kWindowFlags))
    {
        const auto& scene = SceneManager::get().scene();
        ImGui::SeparatorText("Objects");
        for (const auto& object : scene.objects)
            ImGui::TextUnformatted(object.name.c_str());

        ImGui::SeparatorText("Lights");
        for (const auto& light : scene.analyticLights)
            ImGui::TextUnformatted(light.name.c_str());
    }
    ImGui::End();
}

std::optional<Scene::ID> EditorUI::drawControls()
{
    ImGui::SetNextWindowDockID(editorDockId, ImGuiCond_Always);
    constexpr ImGuiWindowFlags kEditorFlags =
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings;
    ImGui::Begin("Editor", nullptr, kEditorFlags);
    ImGui::Text("FPS: %.1f", displayedFps);

    auto sceneId = drawSceneSelector();
    drawSceneLayers();
    auto& settings = ConfigManager::get().settings.editor;
    ImGui::Checkbox("Scene objects", &settings.showSceneObjects);
    drawCamera();

    Renderer::get().renderUI();

    ImGui::End();

    return sceneId;
}

void EditorUI::endFrame() { ImGui::Render(); }
