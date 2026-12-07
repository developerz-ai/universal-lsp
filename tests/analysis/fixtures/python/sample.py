import os
import numpy as np
from typing import List, Optional as Opt
from .models import Base

MAX_SIZE = 10


class Shape(Base):
    """A shape."""

    def __init__(self, name: str):
        self.name = name

    @staticmethod
    def unit() -> "Shape":
        return Shape("unit")

    def _area(self) -> float:
        return 0.0


async def load(path: str) -> List[Shape]:
    data = os.path.join(path, "x")
    return [Shape(data)]


def test_load():
    shapes = load("/tmp")
    assert np.size(shapes) > 0


class TestShape:
    def test_unit(self):
        Shape.unit()
