import slangpy as spy
from pydantic import BaseModel, ConfigDict, Field, create_model

import engine.algorithms.minimal.pipeline  # noqa: F401
import engine.algorithms.restir.DI.pipeline  # noqa: F401
import engine.algorithms.bdpt.pipeline  # noqa: F401
import engine.algorithms.photon.pipeline  # noqa: F401
import engine.algorithms.path_reuse.pipeline  # noqa: F401
import engine.algorithms.gdmlt.pipeline  # noqa: F401
import engine.algorithms.control_variates.pipeline  # noqa: F401
import engine.algorithms.pssmlt.pipeline  # noqa: F401
import engine.algorithms.restir.PT.pipeline  # noqa: F401
import engine.algorithms.gdpt.pipeline  # noqa: F401

from engine.algorithms.shared.pipeline import AlgorithmPipeline, kAlgorithms


kPipelineNames = tuple(kAlgorithms)


class _PipelineConfigsBase(BaseModel):
    model_config = ConfigDict(extra="forbid")


PipelineConfigs = create_model(
    "PipelineConfigs",
    __base__=_PipelineConfigsBase,
    **{
        name: (cls.optionsType, Field(default_factory=cls.optionsType))
        for name, cls in kAlgorithms.items()
    },
)


def pipelineName(value: str) -> str:
    for name in kPipelineNames:
        if name.casefold() == value.casefold():
            return name
    raise ValueError(f"Unknown pipeline {value!r}. Choose from {', '.join(kPipelineNames)}")


def createPipeline(
    device: spy.Device, pipelines: BaseModel, name: str, extent: tuple[int, int]
) -> AlgorithmPipeline:
    return kAlgorithms[name](device, getattr(pipelines, name), extent)
