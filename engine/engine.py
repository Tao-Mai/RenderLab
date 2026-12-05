from collections import deque
from pathlib import Path
from time import perf_counter, sleep

import slangpy as spy

from engine.algorithms.registry import PipelineConfigs, createPipeline, pipelineName
from engine.common import createDevice, kDefaultConfig
from engine.config import EngineConfig
from engine.gpu import GpuProfiler
from engine.scene import AssetStore, SceneManager
from engine.ui import Editor, EditorWindow


kMaxFramesInFlight = 2
kSuspendedPollSeconds = 0.05


class Engine:
    def __init__(
        self, configPath: Path = kDefaultConfig, selectedPipeline: str | None = None
    ):
        self.config = EngineConfig.load(configPath)
        self.device = createDevice()
        self.settings = self.config.editor
        self.renderer = self.config.renderer
        self.config.bindPipelines(PipelineConfigs)
        activePipeline = pipelineName(selectedPipeline or self.renderer.pipeline)

        self.window = EditorWindow(self.settings.width, self.settings.height, self.settings.title)
        self.sceneManager = SceneManager(AssetStore(self.config.assetRoot), self.config.scene)
        self.pipeline = createPipeline(self.device, self.renderer.pipelines, activePipeline)
        self.pipeline.setScene(self.sceneManager.store, self.sceneManager.active)

        self.surface = self.device.create_surface(self.window)
        self.extent = None
        self.inFlight = deque()
        self.profiler = GpuProfiler(self.device, kMaxFramesInFlight)
        self._hotReloadToken = self.device.register_shader_hot_reload_callback(
            lambda _: self.pipeline.resetAccumulation()
        )
        self.editor = Editor(self.device, self.window)

    def _applyActions(self):
        actions = self.editor.takeActions()
        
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

        if actions.pipelineName is not None:
            self.device.wait_for_idle()
            self.profiler.reset()
            self.pipeline = createPipeline(
                self.device, self.renderer.pipelines, actions.pipelineName
            )
            self.renderer.pipeline = actions.pipelineName
            self.pipeline.setScene(self.sceneManager.store, self.sceneManager.active)
        elif reloadGpu:
            self.device.wait_for_idle()
            self.profiler.reset()
            self.pipeline.setScene(self.sceneManager.store, self.sceneManager.active)

    def renderFrame(self, deltaSeconds: float):
        extent = (self.window.width, self.window.height)
        if not all(extent):
            sleep(kSuspendedPollSeconds)
            return

        if extent != self.extent:
            self.device.wait_for_idle()
            self.surface.configure(*extent, desired_image_count=kMaxFramesInFlight + 1, vsync=True)
            self.settings.width, self.settings.height = extent
            self.extent = extent

        try:
            target = self.surface.acquire_next_image()
        except RuntimeError:
            self.window.process_events()
            if self.window.should_close() or extent != (self.window.width, self.window.height):
                return
            raise

        self._applyActions()
        scene = self.sceneManager.active
        sceneRect = self.editor.beginFrame(target.width, target.height, deltaSeconds, scene.camera)

        if len(self.inFlight) == kMaxFramesInFlight:
            self.device.wait_for_submit(self.inFlight.popleft())

        self.profiler.beginFrame()
        encoder = self.device.create_command_encoder()
        output = self.pipeline.render(
            encoder,
            int(sceneRect.get_width()),
            int(sceneRect.get_height()),
            scene.camera,
            self.profiler,
        )
        self.editor.render(
            target,
            encoder,
            deltaSeconds,
            self.sceneManager,
            self.pipeline,
            output,
            sceneRect,
            self.profiler,
        )

        encoder.set_texture_state(target, spy.ResourceState.present)
        self.inFlight.append(self.device.submit_command_buffer(encoder.finish()))
        self.surface.present()

    def run(self):
        previous = perf_counter()
        while True:
            self.window.process_events()
            if self.window.should_close():
                break

            now = perf_counter()
            self.device.hot_reload_check()
            self.renderFrame(now - previous)
            previous = now

        self.config.save()

    def close(self):
        try:
            self.device.unregister_shader_hot_reload_callback(self._hotReloadToken)
            self.device.wait_for_idle()
            self.editor.close()
            self.surface.unconfigure()
        finally:
            self.window.restoreInputContext()
