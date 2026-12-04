import argparse
from collections import deque
from pathlib import Path
from time import perf_counter, sleep

import slangpy as spy

from algorithms.registry import createPipeline, kPipelineNames, pipelineName
from common import createDevice, kDefaultConfig
from config import EngineConfig
from gpu import GpuProfiler
from scene import AssetStore, SceneManager
from ui import Editor, EditorWindow


kMaxFramesInFlight = 2
kSuspendedPollSeconds = 0.05


class Engine:
    def __init__(self, device: spy.Device, config: EngineConfig, selectedPipeline: str):
        self.device = device
        self.settings = config.editor
        self.renderer = config.renderer
        self.window = EditorWindow(self.settings.width, self.settings.height, self.settings.title)

        self.sceneManager = SceneManager(AssetStore(config.assetRoot), config.scene)
        self.pipeline = createPipeline(device, self.renderer.pipelines, selectedPipeline)

        self.renderedScene = self.sceneManager.active
        self.pipeline.setScene(self.sceneManager.store, self.renderedScene)

        self.surface = device.create_surface(self.window)
        self.extent = None
        self.inFlight = deque()
        self.profiler = GpuProfiler(device, kMaxFramesInFlight)
        self._hotReloadToken = device.register_shader_hot_reload_callback(
            lambda _: self.pipeline.resetAccumulation()
        )

        self.editor = Editor(
            device,
            self.window,
            self.sceneManager,
            selectedPipeline,
        )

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

        sceneRect = self.editor.beginFrame(target.width, target.height, deltaSeconds)
        scene = self.sceneManager.active
        pendingPipeline = self.editor.takePendingPipeline()
        if pendingPipeline or scene is not self.renderedScene:
            self.device.wait_for_idle()
            self.profiler.reset()
            if pendingPipeline:
                self.pipeline = createPipeline(
                    self.device, self.renderer.pipelines, pendingPipeline
                )
                self.renderer.pipeline = pendingPipeline
            self.pipeline.setScene(self.sceneManager.store, scene)
            self.renderedScene = scene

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
            target, encoder, deltaSeconds, self.pipeline, output, sceneRect, self.profiler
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

    def close(self):
        try:
            self.device.unregister_shader_hot_reload_callback(self._hotReloadToken)
            self.device.wait_for_idle()
            self.editor.close()
            self.surface.unconfigure()
        finally:
            self.window.restoreInputContext()


def main():
    parser = argparse.ArgumentParser(description="Run the RenderLab engine")
    parser.add_argument("--config", type=Path, default=kDefaultConfig)
    parser.add_argument("--pipeline", type=pipelineName, choices=kPipelineNames)
    args = parser.parse_args()

    config = EngineConfig.load(args.config)

    device = createDevice()
    engine = Engine(device, config, args.pipeline or pipelineName(config.renderer.pipeline))

    try:
        engine.run()
    finally:
        engine.close()

    config.save()


if __name__ == "__main__":
    main()
