import slangpy as spy
from pydantic import BaseModel, ConfigDict, create_model, model_validator

import algorithms.minimal.pipeline  # noqa: F401
import algorithms.restir.pipeline  # noqa: F401
import algorithms.bdpt.pipeline  # noqa: F401
import algorithms.photon.pipeline  # noqa: F401
import algorithms.path_reuse.pipeline  # noqa: F401
import algorithms.gdmlt.pipeline  # noqa: F401
import algorithms.control_variates.pipeline  # noqa: F401
import algorithms.pssmlt.pipeline  # noqa: F401
import algorithms.restir.PT.pipeline  # noqa: F401
import algorithms.gdpt.pipeline  # noqa: F401

from algorithms.settings import makeGraphModel
from algorithms.shared.pipeline import AlgorithmPipeline, kAlgorithms


kPipelineNames = tuple(kAlgorithms)


class _GraphConfigsBase(BaseModel):
    model_config = ConfigDict(extra="forbid")

    @model_validator(mode="before")
    @classmethod
    def graphDefaults(cls, value: dict):
        return {**{name: {"parameters": {}, "passes": {}} for name in cls.model_fields}, **value}


GraphConfigs = create_model(
    "GraphConfigs",
    __base__=_GraphConfigsBase,
    **{
        name: (makeGraphModel(name, cls.passSchemas, sampleOutput=cls.usesSampleOutput), ...)
        for name, cls in kAlgorithms.items()
    },
)


def pipelineName(value: str) -> str:
    for name in kPipelineNames:
        if name.casefold() == value.casefold():
            return name
    raise ValueError(f"Unknown pipeline {value!r}. Choose from {', '.join(kPipelineNames)}")


def createPipeline(device: spy.Device, graphs: BaseModel, name: str) -> AlgorithmPipeline:
    return kAlgorithms[name](device, getattr(graphs, name))
