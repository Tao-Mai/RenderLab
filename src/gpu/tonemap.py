import slangpy as spy

from common import kShaderRoot


class ToneMapPass:
    def __init__(self, device: spy.Device):
        self.device = device
        self.kernel = device.create_compute_kernel(
            device.load_program(str(kShaderRoot / "postprocess/tone_map.slang"), ["main"])
        )
        self.output: spy.Texture | None = None

    def __call__(self, encoder: spy.CommandEncoder, color: spy.Texture) -> spy.Texture:
        if (
            self.output is None
            or self.output.width != color.width
            or self.output.height != color.height
        ):
            self.output = self.device.create_texture(
                format=spy.Format.rgba32_float,
                width=color.width,
                height=color.height,
                usage=spy.TextureUsage.unordered_access | spy.TextureUsage.shader_resource,
            )

        self.kernel.dispatch(
            thread_count=(self.output.width, self.output.height, 1),
            command_encoder=encoder,
            inputImage=color,
            outputImage=self.output,
        )

        return self.output
