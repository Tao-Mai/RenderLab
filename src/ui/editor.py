import math
import os
from contextlib import ExitStack
from pathlib import Path
from types import SimpleNamespace

from imgui_bundle import imgui
import slangpy as spy
from slangpy.ui.imgui_bundle import begin_frame

from algorithms.registry import kPipelineNames
from algorithms.shared.pipeline import AlgorithmPipeline
from config import EditorConfig
from gpu import GpuProfiler
from scene import SceneAsset, SceneManager
from ui.input import EditorInput


kEditorWidthRatio = 0.24
kHierarchyWidthRatio = 0.23
kStatsUpdateSeconds = 0.5
kFontSize = 18.0
kSceneTextureId = 1
kWindowFlags = (
    imgui.WindowFlags_.no_move | imgui.WindowFlags_.no_collapse | imgui.WindowFlags_.no_saved_settings
)


def drawResetButton(label: str, size: float) -> bool:
    clicked = imgui.button(label, imgui.ImVec2(size, size))
    rectMin = imgui.get_item_rect_min()
    rectMax = imgui.get_item_rect_max()
    cx = (rectMin.x + rectMax.x) * 0.5
    cy = (rectMin.y + rectMax.y) * 0.5
    radius = size * 0.27
    color = imgui.get_color_u32(imgui.Col_.text)
    draw = imgui.get_window_draw_list()

    startAngle = 0.15
    endAngle = math.pi * 1.65
    draw.path_arc_to(imgui.ImVec2(cx, cy), radius, startAngle, endAngle, 16)
    draw.path_stroke(color, 0, max(1.5, size * 0.08))

    rx, ry = math.cos(endAngle), math.sin(endAngle)
    tx, ty = -ry, rx
    bx, by = cx + rx * radius, cy + ry * radius
    head = size * 0.14
    draw.add_triangle_filled(
        imgui.ImVec2(bx + tx * head, by + ty * head),
        imgui.ImVec2(bx - tx * head * 0.5 - rx * head * 0.85, by - ty * head * 0.5 - ry * head * 0.85),
        imgui.ImVec2(bx - tx * head * 0.5 + rx * head * 0.85, by - ty * head * 0.5 + ry * head * 0.85),
        color,
    )
    return clicked


def resolveDrawData(
    drawData: imgui.ImDrawData, textures: dict[int, spy.Texture]
) -> SimpleNamespace:
    return SimpleNamespace(
        display_pos=drawData.display_pos,
        display_size=drawData.display_size,
        framebuffer_scale=drawData.framebuffer_scale,
        cmd_lists=[
            SimpleNamespace(
                vtx_buffer=drawList.vtx_buffer,
                idx_buffer=drawList.idx_buffer,
                cmd_buffer=[
                    SimpleNamespace(
                        clip_rect=cmd.clip_rect,
                        elem_count=cmd.elem_count,
                        idx_offset=cmd.idx_offset,
                        vtx_offset=cmd.vtx_offset,
                        texture=textures[cmd.texture_id],
                    )
                    for cmd in drawList.cmd_buffer
                ],
            )
            for drawList in drawData.cmd_lists
        ],
    )


class Editor:
    def __init__(
        self,
        device: spy.Device,
        window: spy.Window,
        settings: EditorConfig,
        scenes: SceneManager,
        selectedPipeline: str,
    ):
        self.selectedPipeline = selectedPipeline
        self._pendingPipeline: str | None = None
        self.scenes = scenes
        self.settings = settings

        self.elapsed = 0.0
        self.frames = 0
        self.fps = 0.0
        self.gpuTimings: list[tuple[str, float]] = []
        self.gpuTotalMs = 0.0

        self.editorDock = 0
        self.hierarchyDock = 0
        self.pendingScene = None

        with ExitStack() as resources:
            resources.callback(imgui.destroy_context, imgui.create_context())
            imgui.style_colors_dark()
            io = imgui.get_io()
            io.config_flags |= imgui.ConfigFlags_.docking_enable
            io.backend_flags |= imgui.BackendFlags_.renderer_has_vtx_offset

            fontPath = Path(os.environ.get("WINDIR", "")) / "Fonts" / "msyh.ttc"
            if fontPath.is_file():
                io.fonts.add_font_from_file_ttf(
                    str(fontPath), kFontSize, None, io.fonts.get_glyph_ranges_chinese_full()
                )
            else:
                io.fonts.add_font_default()
            fontPixels = io.fonts.get_tex_data_as_rgba32()
            self.font = device.create_texture(
                format=spy.Format.rgba8_unorm,
                width=fontPixels.shape[1],
                height=fontPixels.shape[0],
                data=fontPixels,
                usage=spy.TextureUsage.shader_resource,
            )
            io.fonts.clear_tex_data()
            self.ui = spy.ui.Context(device)

            self.input = EditorInput(window)
            resources.callback(self.input.close)

            self.resources = resources.pop_all()

    def close(self):
        self.resources.close()

    def takePendingPipeline(self) -> str | None:
        name = self._pendingPipeline
        if name is not None:
            self.selectedPipeline = name
            self._pendingPipeline = None
        return name

    def beginFrame(self, width: int, height: int, deltaSeconds: float) -> imgui.internal.ImRect:
        self.ui.begin_frame(width, height)
        begin_frame(width, height, deltaSeconds)

        if self.pendingScene is not None:
            self.scenes.load(self.pendingScene)
            self.pendingScene = None
            self.input.reset()

        self.input.updateCamera(self.scenes.active.camera, deltaSeconds)

        dock = self.dockPanels()
        return imgui.internal.dock_builder_get_central_node(dock).rect()

    def dockPanels(self) -> int:
        viewport = imgui.get_main_viewport()
        flags = (
            imgui.DockNodeFlags_.passthru_central_node
            | imgui.DockNodeFlags_.no_docking_over_central_node
        )
        dock = imgui.dock_space_over_viewport(0, viewport, flags)
        showObjects = self.settings.showSceneObjects
        if self.editorDock and bool(self.hierarchyDock) == showObjects:
            return dock

        builder = imgui.internal
        builder.dock_builder_remove_node(dock)
        builder.dock_builder_add_node(dock, flags | builder.DockNodeFlagsPrivate_.dock_space.value)
        builder.dock_builder_set_node_size(dock, viewport.work_size)

        _, self.editorDock, center = builder.dock_builder_split_node_py(
            dock, imgui.Dir.right, kEditorWidthRatio
        )
        builder.dock_builder_dock_window("Editor", self.editorDock)

        self.hierarchyDock = 0
        if showObjects:
            _, self.hierarchyDock, _ = builder.dock_builder_split_node_py(
                center, imgui.Dir.left, kHierarchyWidthRatio
            )
            builder.dock_builder_dock_window("Scene Objects", self.hierarchyDock)

        builder.dock_builder_finish(dock)
        return dock

    def drawControls(self, pipeline: AlgorithmPipeline):
        scene = self.scenes.active
        imgui.set_next_window_dock_id(self.editorDock, imgui.Cond_.always)
        imgui.begin("Editor", None, kWindowFlags)
        imgui.text(f"FPS: {self.fps:.1f}")
        if self.gpuTimings:
            if imgui.collapsing_header(
                f"GPU Timings ({self.gpuTotalMs:.2f} ms)###GpuTimings",
                imgui.TreeNodeFlags_.default_open,
            ):
                for name, ms in self.gpuTimings:
                    imgui.text_unformatted(f"  {name}: {ms:.2f} ms")

        imgui.set_next_item_width(imgui.get_content_region_avail().x)
        if imgui.begin_combo("##Scene", scene.id):
            for sceneId in self.scenes.sceneIds:
                selected = sceneId == scene.id
                if imgui.selectable(sceneId, selected)[0] and not selected:
                    self.pendingScene = sceneId
                if selected:
                    imgui.set_item_default_focus()
            imgui.end_combo()

        layers = self.scenes.layers.get(scene.id, ())
        if layers:
            imgui.separator_text("Scene layer")
            activeId = scene.layer.id if scene.layer else ""

            if self.scenes.store.get(SceneAsset, scene.id).defaultLayer is None:
                if imgui.radio_button("No layer", not activeId) and activeId:
                    self.scenes.setLayer("")

            for layer in layers:
                layerId = layer.id
                if (
                    imgui.radio_button(f"{layer.name}##{layerId}", activeId == layerId)
                    and activeId != layerId
                ):
                    self.scenes.setLayer(layerId)

        _, self.settings.showSceneObjects = imgui.checkbox(
            "Scene objects", self.settings.showSceneObjects
        )

        if imgui.collapsing_header("Camera", imgui.TreeNodeFlags_.default_open):
            if imgui.button("Capture"):
                self.scenes.captureCamera()
            imgui.set_item_tooltip("Save this view as a capture and the startup camera for this scene.")

            imgui.same_line()
            captures = self.scenes.active.cameraCaptures
            imgui.begin_disabled(not captures)
            if imgui.begin_combo("Load", "Select capture"):
                for index in reversed(range(len(captures))):
                    if imgui.selectable(f"Capture {index + 1}", False)[0]:
                        self.scenes.loadCamera(index)
                        self.input.reset()
                imgui.end_combo()
            imgui.end_disabled()

        buttonSize = imgui.get_frame_height()
        spacing = imgui.get_style().item_inner_spacing.x
        imgui.set_next_item_width(imgui.get_content_region_avail().x - buttonSize - spacing)
        changed, index = imgui.combo(
            "##Pipeline", kPipelineNames.index(self.selectedPipeline), list(kPipelineNames)
        )
        if changed:
            self._pendingPipeline = kPipelineNames[index]
        imgui.same_line(0.0, spacing)
        if drawResetButton("##ResetPipeline", buttonSize):
            pipeline.resetDefaults()
        imgui.set_item_tooltip("Reset pipeline defaults")
        pipeline.drawUi()

        imgui.end()

    def render(
        self,
        target: spy.Texture,
        encoder: spy.CommandEncoder,
        deltaSeconds: float,
        pipeline: AlgorithmPipeline,
        sceneImage: spy.Texture,
        sceneRect: imgui.internal.ImRect,
        profiler: GpuProfiler | None = None,
    ):
        if profiler is None or not profiler.timings:
            self.gpuTimings = []
            self.gpuTotalMs = 0.0
        elif not self.gpuTimings:
            self.gpuTimings = list(profiler.timings)
            self.gpuTotalMs = profiler.totalMs

        self.elapsed += deltaSeconds
        self.frames += 1
        if self.elapsed >= kStatsUpdateSeconds:
            self.fps = self.frames / self.elapsed
            self.elapsed = 0.0
            self.frames = 0
            if profiler and profiler.timings:
                self.gpuTimings = list(profiler.timings)
                self.gpuTotalMs = profiler.totalMs

        viewport = imgui.get_main_viewport()
        background = imgui.get_background_draw_list(viewport)
        background.add_rect_filled(
            viewport.pos, viewport.pos + viewport.size, imgui.get_color_u32(imgui.ImVec4(0, 0, 0, 1))
        )
        background.add_image(kSceneTextureId, sceneRect.min, sceneRect.max)

        if self.hierarchyDock:
            imgui.set_next_window_dock_id(self.hierarchyDock, imgui.Cond_.always)
            imgui.begin("Scene Objects", None, kWindowFlags)

            imgui.separator_text("Objects")
            for obj in self.scenes.active.objects:
                imgui.text_unformatted(obj.name)

            imgui.separator_text("Lights")
            for light in self.scenes.active.lights:
                imgui.text_unformatted(light.name)
            imgui.end()

        self.drawControls(pipeline)
        imgui.render()

        textures = {imgui.get_io().fonts.tex_id: self.font, kSceneTextureId: sceneImage}
        drawData = resolveDrawData(imgui.get_draw_data(), textures)
        self.ui.render_draw_data(drawData, target, encoder)
