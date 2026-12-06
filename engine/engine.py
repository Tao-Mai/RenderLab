from collections import deque
from pathlib import Path
from time import perf_counter

import slangpy as spy

from engine.algorithms.registry import PipelineConfigs, createPipeline, pipelineName
from engine.common import createDevice, kDefaultConfig
from engine.config import EngineConfig
from engine.gpu import GpuProfiler
from engine.scene import AssetStore, SceneManager
from engine.ui import Editor, EditorWindow
from engine.ui.actions import EditorActions


kMaxFramesInFlight = 2


class _FrameClock:
    def __init__(self):
        self.reset()

    def reset(self):
        self._previous = perf_counter()

    def tick(self) -> float:
        now = perf_counter()
        dt = now - self._previous
        self._previous = now
        return dt


class Engine:
    def __init__(
        self, configPath: Path = kDefaultConfig, selectedPipeline: str | None = None
    ):
        self.config = EngineConfig.load(configPath)
        self.device = createDevice()
        self.renderer = self.config.renderer
        self.config.bindPipelines(PipelineConfigs)
        activePipeline = pipelineName(selectedPipeline or self.renderer.pipeline)

        editorConfig = self.config.editor
        self.window = EditorWindow(editorConfig.width, editorConfig.height, editorConfig.title)
        self.surface = self.device.create_surface(self.window)
        self.surface.configure(
            self.window.width,
            self.window.height,
            desired_image_count=kMaxFramesInFlight + 1,
            vsync=True,
        )

        self.sceneManager = SceneManager(AssetStore(self.config.assetRoot), self.config.scene, self.config.physics)
        self.pipeline = createPipeline(
            self.device,
            self.renderer.pipelines,
            activePipeline,
            (self.renderer.width, self.renderer.height),
        )
        self.pipeline.setScene(self.sceneManager.store, self.sceneManager.active)

        self.inFlight = deque()
        self.profiler = GpuProfiler(self.device, kMaxFramesInFlight)
        self._hotReloadToken = self.device.register_shader_hot_reload_callback(self._onShaderReload)
        surfaceConfig = self.surface.config
        assert surfaceConfig is not None
        self.editor = Editor(self.device, self.window, (surfaceConfig.width, surfaceConfig.height))

    def _onShaderReload(self, _):
        self.pipeline.resetAccumulation()

    def _applyActions(self, actions: EditorActions):
        if actions.captureCamera:
            self.sceneManager.captureCamera()

        if actions.loadCameraIndex is not None:
            self.sceneManager.loadCamera(actions.loadCameraIndex)
            self.editor.input.reset()

        if actions.resetPipeline:
            self.pipeline.resetDefaults()

        reloadGpu = False
        if actions.sceneId is not None:
            self.sceneManager.load(actions.sceneId)
            self.editor.input.reset()
            reloadGpu = True
        elif actions.layerId is not None:
            self.sceneManager.setLayer(actions.layerId)
            reloadGpu = True

        if reloadGpu or actions.pipelineName is not None:
            self.device.wait_for_idle()
            self.profiler.reset()
            if actions.pipelineName is not None:
                self.pipeline = createPipeline(
                    self.device, self.renderer.pipelines, actions.pipelineName, self.pipeline.extent
                )
                self.renderer.pipeline = actions.pipelineName
            self.pipeline.setScene(self.sceneManager.store, self.sceneManager.active)
        elif actions.pipelineOptionsChanged or actions.resetPipeline:
            self.pipeline.updateResources()

    def _updateFrame(self, dt: float):
        actions = self.editor.takeActions()
        self._applyActions(actions)

        navigation = self.editor.input.cameraNavigation()
        if navigation is not None:
            self.sceneManager.active.camera.navigate(
                navigation.mouseDelta, navigation.scroll, navigation.movement, navigation.sprint, dt
            )

        simulation = self.sceneManager.simulation
        if actions.resetPhysics:
            simulation.reset()
        elif actions.stepPhysics:
            simulation.stepOnce()
        else:
            if actions.togglePhysics:
                simulation.togglePlayback()
            simulation.advance(dt)

    def renderFrame(self, target: spy.Texture, dt: float):
        self.profiler.beginFrame()
        encoder = self.device.create_command_encoder()
        output = self.pipeline.render(encoder, self.sceneManager.active.camera, self.profiler)
        self.editor.render(
            target,
            encoder,
            dt,
            self.sceneManager,
            self.pipeline,
            output,
            self.profiler,
        )

        encoder.set_texture_state(target, spy.ResourceState.present)
        self.inFlight.append(self.device.submit_command_buffer(encoder.finish()))
        self.surface.present()

    def run(self):
        clock = _FrameClock()
        while True:
            self.window.process_events()
            if self.window.should_close():
                break

            if self.window.minimized:
                self.window.waitForEvents()
                clock.reset()
                continue

            dt = clock.tick()

            self.editor.beginFrame(dt)
            self._updateFrame(dt)

            self.device.hot_reload_check()
            if len(self.inFlight) == kMaxFramesInFlight:
                self.device.wait_for_submit(self.inFlight.popleft())
            self.pipeline.prepareScene()

            target = self.surface.acquire_next_image()
            self.renderFrame(target, dt)

        self.config.save()

    def close(self):
        try:
            self.device.unregister_shader_hot_reload_callback(self._hotReloadToken)
            self.device.wait_for_idle()
            self.editor.close()
            self.surface.unconfigure()
        finally:
            self.window.restoreInputContext()
