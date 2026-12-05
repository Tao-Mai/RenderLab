from contextlib import contextmanager
from dataclasses import dataclass, field
from typing import Iterator

import slangpy as spy


kDefaultCapacity = 128
kSmoothing = 0.2


@dataclass
class _FrameSlot:
    pool: spy.QueryPool
    spans: list[tuple[str, int, int]] = field(default_factory=list)
    nextIndex: int = 0


class GpuProfiler:
    """Ring-buffered GPU timestamp profiler that reads back completed frames without stalling."""

    def __init__(
        self, device: spy.Device, framesInFlight: int = 2, capacity: int = kDefaultCapacity
    ):
        self._capacity = capacity
        self._slots = [
            _FrameSlot(device.create_query_pool(spy.QueryType.timestamp, capacity))
            for _ in range(framesInFlight + 1)
        ]
        self._slotIndex = 0
        self._activeSlot: _FrameSlot | None = None
        self._depth = 0
        self._smoothed: dict[str, float] = {}
        self.timings: list[tuple[str, float]] = []
        self.totalMs = 0.0

    def reset(self):
        for slot in self._slots:
            slot.spans.clear()
            slot.nextIndex = 0
        self._activeSlot = None
        self._depth = 0
        self._smoothed.clear()
        self.timings.clear()
        self.totalMs = 0.0

    def beginFrame(self):
        slot = self._slots[self._slotIndex]
        self._slotIndex = (self._slotIndex + 1) % len(self._slots)

        if slot.spans:
            timestamps = slot.pool.get_timestamp_results(0, slot.nextIndex)
            frameMs: dict[str, float] = {}
            for name, start, end in slot.spans:
                elapsed = max(0.0, (timestamps[end] - timestamps[start]) * 1000.0)
                frameMs[name] = frameMs.get(name, 0.0) + elapsed

            for name, value in frameMs.items():
                previous = self._smoothed.get(name)
                self._smoothed[name] = (
                    value if previous is None else previous + (value - previous) * kSmoothing
                )
            for name in list(self._smoothed):
                if name not in frameMs:
                    del self._smoothed[name]

            self.timings = [(name, self._smoothed[name]) for name in frameMs]
            self.totalMs = sum(ms for _, ms in self.timings)

        slot.pool.reset()
        slot.spans.clear()
        slot.nextIndex = 0
        self._activeSlot = slot

    @contextmanager
    def scope(self, encoder: spy.CommandEncoder, name: str) -> Iterator[None]:
        slot = self._activeSlot
        if slot is None or self._depth > 0 or slot.nextIndex + 2 > self._capacity:
            self._depth += 1
            try:
                yield
            finally:
                self._depth -= 1
            return

        start = slot.nextIndex
        slot.nextIndex += 2
        self._depth += 1
        encoder.write_timestamp(slot.pool, start)
        try:
            yield
        finally:
            encoder.write_timestamp(slot.pool, start + 1)
            slot.spans.append((name, start, start + 1))
            self._depth -= 1
