from typing import TYPE_CHECKING

import slangpy as spy

from physics import Body, PhysicsSettings, PhysicsWorld

if TYPE_CHECKING:
    from engine.scene.manager import SceneAssets


class SceneSimulation:
    """Publish simulation poses for the loaded scene's object instances."""

    def __init__(self, scene: "SceneAssets", settings: PhysicsSettings):
        self.scene = scene
        self.settings = settings
        self.playing = False
        self._remainingSeconds = 0.0
        self._initialTransforms = scene.transforms
        bodies = [
            Body(index, obj.physics, tuple(obj.transform.position), tuple(obj.transform.rotation))
            for index, obj in enumerate(scene.objects)
            if obj.physics is not None
        ]
        self._world = PhysicsWorld(settings, bodies)

    @property
    def hasDynamicBodies(self) -> bool:
        return self._world.hasDynamicBodies

    def togglePlayback(self):
        self.playing = not self.playing
        self._remainingSeconds = 0.0

    def stepOnce(self):
        self.playing = False
        self._remainingSeconds = 0.0
        self._world.step()
        self._publishPositions()

    def reset(self):
        self.playing = False
        self._remainingSeconds = 0.0
        self._world.reset()
        self.scene.transforms = self._initialTransforms

    def advance(self, dt: float):
        if not self.playing:
            return

        step = self.settings.stepSeconds
        self._remainingSeconds = min(self._remainingSeconds + dt, step * self.settings.maxSubsteps)
        steps = int(self._remainingSeconds / step)
        if steps == 0:
            return

        for _ in range(steps):
            self._world.step()
        self._remainingSeconds -= steps * step
        self._publishPositions()

    def _publishPositions(self):
        transforms = list(self.scene.transforms)
        changed = False
        for index, coordinates in self._world.positions().items():
            transform = transforms[index]
            position = spy.float3(*coordinates)
            if tuple(position) != tuple(transform.position):
                transforms[index] = transform.model_copy(update={"position": position})
                changed = True

        if changed:
            self.scene.transforms = tuple(transforms)
