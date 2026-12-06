from typing import Literal, get_args, get_origin

from annotated_types import Ge, Gt, Le, Lt, MultipleOf
from imgui_bundle import imgui
from pydantic import BaseModel
from pydantic.fields import FieldInfo

from engine.algorithms.shared.pipeline import AlgorithmPipeline, SampleOptions


def _extra(field: FieldInfo) -> dict:
    return field.json_schema_extra if isinstance(field.json_schema_extra, dict) else {}


def _isVisible(options: BaseModel, extra: dict) -> bool:
    rule = extra.get("visible_when")
    if not rule:
        return True
    conditions = (rule,) if isinstance(rule[0], str) else rule
    return all(getattr(options, dep) == expected for dep, expected in conditions)


def _bounds(options: BaseModel, field: FieldInfo, extra: dict) -> tuple[float | None, float | None, int]:
    low = high = None
    step = 1
    for meta in field.metadata:
        if isinstance(meta, Ge):
            low = meta.ge
        elif isinstance(meta, Gt):
            low = meta.gt
        elif isinstance(meta, Le):
            high = meta.le
        elif isinstance(meta, Lt):
            high = meta.lt
        elif isinstance(meta, MultipleOf):
            step = int(meta.multiple_of)

    low = extra.get("min", low)
    high = extra.get("max", high)
    if "min_field" in extra:
        low = getattr(options, extra["min_field"])
    if "max_field" in extra:
        high = getattr(options, extra["max_field"])
    return low, high, step


def _allowedChoices(options: BaseModel, values: tuple, extra: dict) -> tuple:
    excluded = set()
    for dep, mapping in extra.get("exclude_when", {}).items():
        excluded.update(mapping.get(getattr(options, dep), ()))
    return tuple(v for v in values if v not in excluded)


def _snapDependents(options: BaseModel, changedField: str, newValue):
    """Ensure dependent fields with exclude_when stay valid before assigning changedField."""
    for name, field in type(options).model_fields.items():
        mapping = _extra(field).get("exclude_when", {}).get(changedField)
        if not mapping:
            continue
        excluded = mapping.get(newValue, ())
        if getattr(options, name) in excluded:
            values = get_args(field.annotation)
            valid = next(v for v in values if v not in excluded)
            setattr(options, name, valid)


def _drawField(options: BaseModel, name: str, field: FieldInfo) -> bool:
    extra = _extra(field)
    if extra.get("hidden") or not _isVisible(options, extra):
        return False

    label = field.title or name
    value = getattr(options, name)
    annotation = field.annotation

    if annotation is bool:
        _, updated = imgui.checkbox(label, value)
    elif get_origin(annotation) is Literal:
        values = _allowedChoices(options, get_args(annotation), extra)
        labelMap = extra.get("labels", {})
        labels = [labelMap.get(v, v) for v in values]
        _, index = imgui.combo(label, values.index(value), labels)
        updated = values[index]
    elif annotation is int:
        low, high, step = _bounds(options, field, extra)
        low = int(low if low is not None else 0)
        high = int(high if high is not None else 100)
        _, scaled = imgui.slider_int(label, value // step, low // step, high // step)
        updated = scaled * step
    elif annotation is float:
        low, high, _ = _bounds(options, field, extra)
        low = float(low if low is not None else 0.0)
        high = float(high if high is not None else 1.0)
        fmt = extra.get("format", "%.3f")
        if "drag" in extra:
            _, updated = imgui.drag_float(label, value, float(extra["drag"]), low, high, fmt)
        else:
            flags = imgui.SliderFlags_.logarithmic if extra.get("log") else 0
            _, updated = imgui.slider_float(label, value, low, high, fmt, flags)
    elif annotation is str:
        _, updated = imgui.input_text(label, value)
    else:
        return False

    changed = updated != value
    if changed:
        _snapDependents(options, name, updated)
        setattr(options, name, updated)
    if field.description:
        imgui.set_item_tooltip(field.description)
    return changed


def drawOptions(options: BaseModel):
    for name, field in type(options).model_fields.items():
        _drawField(options, name, field)


def _drawMaterialEditor(pipeline: AlgorithmPipeline):
    if not getattr(pipeline, "canEditMaterials", False):
        return

    materials = list(pipeline.surfaceMaterials)
    _, index = imgui.combo("Material", materials.index(pipeline.materialId), materials)
    pipeline.materialId = materials[index]
    material = pipeline.surfaceMaterials[pipeline.materialId]

    imgui.begin_disabled(material.baseColorTexture is not None)
    colorChanged, rgb = imgui.color_edit3("Base color", list(material.baseColor)[:3])
    imgui.end_disabled()

    imgui.begin_disabled(material.specularTexture is not None)
    roughChanged, roughness = imgui.slider_float("Roughness", material.roughness, 0.0, 1.0)
    imgui.end_disabled()

    iorChanged, ior = imgui.input_float("IOR", material.indexOfRefraction, format="%.3f")
    if (colorChanged or roughChanged or iorChanged) and ior >= 1:
        pipeline.editSurface(pipeline.materialId, tuple(rgb), roughness, ior)


def drawPipelineControls(pipeline: AlgorithmPipeline) -> bool:
    options = pipeline.options
    fields = type(options).model_fields

    sections: dict[str, list[str]] = {}
    defaultTitle = pipeline.displayName or pipeline.configId
    changed = False

    for name, field in fields.items():
        if isinstance(options, SampleOptions) and name == "accumulate":
            changed |= _drawField(options, name, field)
            continue
        section = _extra(field).get("section", defaultTitle)
        sections.setdefault(section, []).append(name)

    for index, (title, names) in enumerate(sections.items()):
        if not imgui.collapsing_header(title, imgui.TreeNodeFlags_.default_open):
            continue
        for name in names:
            changed |= _drawField(options, name, fields[name])
        if index == 0:
            for line in pipeline.statusLines():
                imgui.text_unformatted(line)
            _drawMaterialEditor(pipeline)

    return changed
