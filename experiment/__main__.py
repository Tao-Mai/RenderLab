import argparse
from pathlib import Path
import sys

from engine.algorithms.registry import PipelineConfigs, kPipelineNames, pipelineName
from engine.common import kDefaultConfig, readJson
from engine.config import EngineConfig
from experiment.request import ExperimentRequest
from experiment.runner import runExperiment
from engine.scene import AssetStore, SceneManager


def main() -> int:
    parser = argparse.ArgumentParser(description="Run a RenderLab experiment without opening an editor")
    parser.add_argument("--config", type=Path, default=kDefaultConfig)
    parser.add_argument("--pipeline", type=pipelineName, choices=kPipelineNames)
    parser.add_argument("--experiment", help="Experiment name, required when the pipeline offers several")
    parser.add_argument("--settings", type=Path, help="JSON file with experiment settings")
    args = parser.parse_args()

    try:
        config = EngineConfig.load(args.config)
        pipelines = config.bindPipelines(PipelineConfigs)
        pipelineId = args.pipeline or pipelineName(config.renderer.pipeline)
        store = AssetStore(config.assetRoot)
        scene = SceneManager(store, config.scene, config.physics).active
        request = ExperimentRequest(
            assetRoot=store.root,
            sceneId=scene.id,
            layerId=scene.layer.id if scene.layer else "",
            camera=scene.camera,
            extent=(config.renderer.width, config.renderer.height),
            pipelineId=pipelineId,
            experiment=args.experiment,
            options=getattr(pipelines, pipelineId).model_dump(mode="json"),
            settings=readJson(args.settings) if args.settings is not None else {},
        )
        output = runExperiment(request, lambda detail: print(detail, file=sys.stderr, flush=True))
    except KeyboardInterrupt:
        parser.exit(130, "Experiment cancelled\n")
    except (ValueError, RuntimeError, OSError) as error:
        parser.exit(1, f"Experiment failed: {error}\n")

    print(output)
    return 0


if __name__ == "__main__":
    sys.exit(main())
