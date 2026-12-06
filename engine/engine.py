from collections import deque
from pathlib import Path
from time import perf_counter

import slangpy as spy

from engine.algorithms.registry import PipelineConfigs, createPipeline, pipelineName
from engine.common import createDevice, kDefaultConfig
from engine.config import EngineConfig
from engine.experiment import ExperimentContext, ExperimentSession, RunStatus, saveExperiment
from engine.gpu import GpuProfiler, ImagePresenter
from engine.scene import AssetStore, SceneManager
from engine.ui import Editor, EditorWindow
from engine.ui.actions import EditorActions, StartExperiment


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

        self.sceneManager = SceneManager(AssetStore(self.config.assetRoot), self.config.scene)
        self.pipeline = createPipeline(
            self.device,
            self.renderer.pipelines,
            activePipeline,
            (self.renderer.width, self.renderer.height),
        )
        self.pipeline.setScene(self.sceneManager.store, self.sceneManager.active)
        self.experiment = ExperimentSession()
        self._experimentSubmission: tuple[int, spy.Texture] | None = None
        self._experimentTiming: spy.QueryPool | None = None
        self._imagePresenter = ImagePresenter(self.device)
        self._lastLiveImage: spy.Texture | None = None

        self.inFlight = deque()
        self.profiler = GpuProfiler(self.device, kMaxFramesInFlight)
        self._hotReloadToken = self.device.register_shader_hot_reload_callback(self._onShaderReload)
        self.editor = Editor(self.device, self.window)

    def _onShaderReload(self, _):
        self.pipeline.resetAccumulation()
        self._stopExperiment("Shader reloaded")

    def _startExperiment(self, request: StartExperiment):
        scene = self.sceneManager.active
        context = ExperimentContext(
            self.device, self.sceneManager.store, scene, scene.camera.snapshot(), self.pipeline.extent
        )

        try:
            rejection = self.experiment.start(
                request.definition, context, self.pipeline.configId, request.settings, self.pipeline.options
            )
        except (ValueError, RuntimeError, OSError) as error:
            self.editor.experimentPanel.feedback = f"Start failed: {error}"
            return

        if rejection is not None:
            self.editor.experimentPanel.feedback = rejection
        else:
            self.editor.experimentPanel.viewStarted()

    def _stopExperiment(self, detail: str = "", *, failed: bool = False):
        submission = self._experimentSubmission
        self._experimentSubmission = None
        if submission is not None:
            submitId, _ = submission
            try:
                self.device.wait_for_submit(submitId)
            except (ValueError, RuntimeError, OSError) as error:
                self._experimentTiming = None
                cleanupError = f"Waiting for GPU submission {submitId}: {error}"
                detail = f"{detail}\n{cleanupError}" if detail else cleanupError
                failed = True

        if failed:
            self.experiment.fail(detail)
        else:
            self.experiment.cancel(detail)

    def _advanceExperiment(self):
        if not self.experiment.running:
            return

        timing = self._experimentTiming
        try:
            if self._experimentSubmission is not None:
                submitId, image = self._experimentSubmission
                if not self.device.is_submit_finished(submitId):
                    return

                self._experimentSubmission = None
                assert timing is not None
                start, end = timing.get_timestamp_results(0, 2)
                self.experiment.acceptFrame(max(0.0, end - start), image.to_numpy)

            stage = self.experiment.activeStage
            if stage is None:
                return
            if timing is None:
                timing = self.device.create_query_pool(spy.QueryType.timestamp, 2)
                self._experimentTiming = timing

            timing.reset()
            encoder = self.device.create_command_encoder()
            encoder.write_timestamp(timing, 0)
            image = stage.pipeline.renderRadiance(encoder, stage.camera)
            encoder.write_timestamp(timing, 1)
            self._experimentSubmission = (self.device.submit_command_buffer(encoder.finish()), image)
        except (ValueError, RuntimeError, OSError) as error:
            self._stopExperiment(str(error), failed=True)

    def _saveExperiment(self):
        try:
            output = saveExperiment(self.experiment.result)
        except (ValueError, RuntimeError, OSError) as error:
            self.editor.experimentPanel.feedback = f"Save failed: {error}"
        else:
            self.editor.experimentPanel.feedback = f"Saved to {output}"

    def _applyActions(self, actions: EditorActions):
        if actions.cancelExperiment:
            self._stopExperiment()
        if actions.saveExperiment and self.experiment.status is RunStatus.Completed:
            self._saveExperiment()

        if any(value is not None for value in (
            actions.sceneId, actions.layerId, actions.loadCameraIndex, actions.pipelineName,
        )):
            self.editor.experimentPanel.hidePreview()
            self._imagePresenter.clear()
            self._lastLiveImage = None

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

    def _updateFrame(self):
        actions = self.editor.takeActions()
        self._applyActions(actions)

        startExperiment = actions.startExperiment if actions.pipelineName is None else None
        self.editor.input.locked = self.experiment.running or startExperiment is not None
        if startExperiment is not None:
            self.editor.input.reset()
            self._startExperiment(startExperiment)

        self._advanceExperiment()

    def _renderViewport(self, encoder: spy.CommandEncoder) -> spy.Texture:
        preview = self.editor.experimentPanel.preview(self.pipeline.configId, self.experiment)
        output = self._imagePresenter.render(encoder, preview)
        if output is not None:
            return output
        if self.experiment.running and self._lastLiveImage is not None:
            return self._lastLiveImage

        camera = self.sceneManager.active.camera
        self._lastLiveImage = self.pipeline.render(encoder, camera, self.profiler)
        return self._lastLiveImage

    def renderFrame(self, target: spy.Texture, dt: float):
        self.profiler.beginFrame()
        encoder = self.device.create_command_encoder()
        output = self._renderViewport(encoder)
        self.editor.render(
            target,
            encoder,
            dt,
            self.sceneManager,
            self.pipeline,
            self.experiment,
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
            self.device.hot_reload_check()

            if len(self.inFlight) == kMaxFramesInFlight:
                self.device.wait_for_submit(self.inFlight.popleft())
            self._updateFrame()

            target = self.surface.acquire_next_image()
            self.editor.beginFrame(target, dt, self.sceneManager.active.camera)
            self.renderFrame(target, dt)

        self.config.save()

    def close(self):
        try:
            self.device.unregister_shader_hot_reload_callback(self._hotReloadToken)
            self._stopExperiment()
            self.device.wait_for_idle()
            self.editor.close()
            self.surface.unconfigure()
        finally:
            self.window.restoreInputContext()
