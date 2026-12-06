from contextlib import ExitStack
import math
import os
from pathlib import Path
from types import SimpleNamespace

from imgui_bundle import imgui
import slangpy as spy
from slangpy.ui.imgui_bundle import begin_frame

from engine.algorithms.registry import kPipelineNames
from engine.algorithms.shared.pipeline import AlgorithmPipeline
from engine.experiment import ExperimentSession
from engine.gpu import GpuProfiler
from engine.scene import Camera, SceneManager
from engine.ui.actions import EditorActions
from engine.ui.experiment_ui import ExperimentPanel
from engine.ui.input import EditorInput
from engine.ui.pipeline_ui import drawPipelineControls


kEditorWidthRatio = 0.24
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
    def __init__(self, device: spy.Device, window: spy.Window):
        self.elapsed = 0.0
        self.frames = 0
        self.fps = 0.0
        self.gpuTimings: list[tuple[str, float]] = []
        self.gpuTotalMs = 0.0

        self.editorDock = 0
        self._actions = EditorActions()

        with ExitStack() as resources:
            resources.callback(imgui.destroy_context, imgui.create_context())
            imgui.style_colors_dark()
            io = imgui.get_io()
            io.set_ini_filename("")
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
            self.experimentPanel = ExperimentPanel()

            self.resources = resources.pop_all()

    def close(self):
        self.resources.close()

    def takeActions(self) -> EditorActions:
        actions = self._actions
        self._actions = EditorActions()
        return actions

    def beginFrame(self, target: spy.Texture, deltaSeconds: float, camera: Camera):
        width, height = target.width, target.height
        self.ui.begin_frame(width, height)
        begin_frame(width, height, deltaSeconds)
        self.input.updateCamera(camera, deltaSeconds)

    def dockPanels(self) -> int:
        viewport = imgui.get_main_viewport()
        flags = (
            imgui.DockNodeFlags_.passthru_central_node
            | imgui.DockNodeFlags_.no_docking_over_central_node
            | imgui.DockNodeFlags_.no_resize
        )
        dock = imgui.dock_space_over_viewport(0, viewport, flags)
        if self.editorDock:
            return dock

        builder = imgui.internal
        builder.dock_builder_remove_node(dock)
        builder.dock_builder_add_node(dock, flags | builder.DockNodeFlagsPrivate_.dock_space.value)
        builder.dock_builder_set_node_size(dock, viewport.work_size)

        _, self.editorDock, _ = builder.dock_builder_split_node_py(
            dock, imgui.Dir.right, kEditorWidthRatio
        )
        builder.dock_builder_dock_window("Editor", self.editorDock)
        builder.dock_builder_finish(dock)
        return dock

    def drawControls(
        self, scenes: SceneManager, pipeline: AlgorithmPipeline, session: ExperimentSession
    ):
        scene = scenes.active
        imgui.set_next_window_dock_id(self.editorDock, imgui.Cond_.always)
        imgui.begin("Editor", None, kWindowFlags)
        imgui.text(f"FPS: {self.fps:.1f}  (GPU: {self.gpuTotalMs:.2f} ms)")

        imgui.begin_disabled(session.running)
        imgui.set_next_item_width(imgui.get_content_region_avail().x)
        if imgui.begin_combo("##Scene", scene.id):
            for sceneId in scenes.sceneIds:
                selected = sceneId == scene.id
                if imgui.selectable(sceneId, selected)[0] and not selected:
                    self._actions.sceneId = sceneId
                if selected:
                    imgui.set_item_default_focus()
            imgui.end_combo()

        layers = scenes.layers.get(scene.id, ())
        if layers:
            imgui.separator_text("Scene layer")
            activeId = scene.layer.id if scene.layer else ""

            if scene.defaultLayer is None:
                if imgui.radio_button("No layer", not activeId) and activeId:
                    self._actions.layerId = ""

            for layer in layers:
                layerId = layer.id
                if (
                    imgui.radio_button(f"{layer.name}##{layerId}", activeId == layerId)
                    and activeId != layerId
                ):
                    self._actions.layerId = layerId

        if imgui.collapsing_header("Camera", imgui.TreeNodeFlags_.default_open):
            if imgui.button("Capture"):
                self._actions.captureCamera = True
            imgui.set_item_tooltip("Save this view as a capture and the startup camera for this scene.")

            imgui.same_line()
            captures = scene.cameraCaptures
            imgui.begin_disabled(not captures)
            if imgui.begin_combo("Load", "Select capture"):
                for index in reversed(range(len(captures))):
                    if imgui.selectable(f"Capture {index + 1}", False)[0]:
                        self._actions.loadCameraIndex = index
                imgui.end_combo()
            imgui.end_disabled()

        if self.gpuTimings and imgui.collapsing_header(
            f"GPU Timings ({self.gpuTotalMs:.2f} ms)###GpuTimings"
        ):
            for name, ms in self.gpuTimings:
                imgui.text_unformatted(f"  {name}: {ms:.2f} ms")

        buttonSize = imgui.get_frame_height()
        spacing = imgui.get_style().item_inner_spacing.x
        imgui.set_next_item_width(imgui.get_content_region_avail().x - buttonSize - spacing)
        changed, index = imgui.combo(
            "##Pipeline", kPipelineNames.index(pipeline.configId), list(kPipelineNames)
        )
        if changed:
            self._actions.pipelineName = kPipelineNames[index]
        imgui.same_line(0.0, spacing)
        if drawResetButton("##ResetPipeline", buttonSize):
            self._actions.resetPipeline = True
        imgui.set_item_tooltip("Reset pipeline defaults")
        self._actions.pipelineOptionsChanged = drawPipelineControls(pipeline)
        imgui.end_disabled()

        self.experimentPanel.draw(pipeline, session, self._actions)

        imgui.end()

    def render(
        self,
        target: spy.Texture,
        encoder: spy.CommandEncoder,
        deltaSeconds: float,
        scenes: SceneManager,
        pipeline: AlgorithmPipeline,
        session: ExperimentSession,
        sceneImage: spy.Texture,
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

        dock = self.dockPanels()
        sceneRect = imgui.internal.dock_builder_get_central_node(dock).rect()
        viewport = imgui.get_main_viewport()
        background = imgui.get_background_draw_list(viewport)
        background.add_rect_filled(
            viewport.pos, viewport.pos + viewport.size, imgui.get_color_u32(imgui.ImVec4(0, 0, 0, 1))
        )
        scale = min(sceneRect.get_width() / sceneImage.width, sceneRect.get_height() / sceneImage.height)
        size = imgui.ImVec2(sceneImage.width * scale, sceneImage.height * scale)
        origin = (sceneRect.min + sceneRect.max - size) * 0.5
        background.add_image(kSceneTextureId, origin, origin + size)

        self.drawControls(scenes, pipeline, session)
        imgui.render()

        textures = {imgui.get_io().fonts.tex_id: self.font, kSceneTextureId: sceneImage}
        drawData = resolveDrawData(imgui.get_draw_data(), textures)
        self.ui.render_draw_data(drawData, target, encoder)
