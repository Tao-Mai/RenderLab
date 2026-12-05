import argparse
from pathlib import Path

from engine.algorithms.registry import kPipelineNames, pipelineName
from engine.common import kDefaultConfig
from engine.engine import Engine


def main():
    parser = argparse.ArgumentParser(description="Run the RenderLab engine")
    parser.add_argument("--config", type=Path, default=kDefaultConfig)
    parser.add_argument("--pipeline", type=pipelineName, choices=kPipelineNames)
    args = parser.parse_args()

    engine = Engine(args.config, args.pipeline)

    try:
        engine.run()
    finally:
        engine.close()


if __name__ == "__main__":
    main()
