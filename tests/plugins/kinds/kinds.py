# What each construct of Python is (docs/plugins/kinds.md). After `defs:`, the
# definitions named on that line; a line without it has none (kinds_test.cpp).
import enum
from dataclasses import dataclass
from enum import Enum
from typing import Protocol, TypeAlias

LIMIT = 8  # defs: constant LIMIT
_RETRIES: int = 3  # defs: constant _RETRIES
app = make()  # defs: variable app
__version__ = "1.0"  # defs: variable __version__

Id: TypeAlias = str  # defs: type Id
type Matrix = list[float]  # defs: type Matrix


class Color(Enum):  # defs: enum Color
    RED = 1  # defs: enum_member Color.RED
    green = 2  # defs: enum_member Color.green

    def label(self):  # defs: method Color.label
        return self.name


class Status(str, enum.Enum):  # defs: enum Status
    OPEN = "open"  # defs: enum_member Status.OPEN


class Shape(Protocol):  # defs: interface Shape
    side: float  # defs: field Shape.side

    def area(self) -> float: ...  # defs: method Shape.area


@dataclass
class Point:  # defs: class Point
    MAX = 16  # defs: constant Point.MAX
    x: float  # defs: field Point.x
    tags = []  # defs: field Point.tags

    def __init__(self):  # defs: method Point.__init__
        self.y = 0  # defs: field Point.y

    @staticmethod
    def zero():  # defs: method Point.zero
        def make():  # defs: function Point.zero.make
            return Point()

        return make()

    class Meta:  # defs: class Point.Meta
        ordering = ["x"]  # defs: field Point.Meta.ordering


def total(shapes):  # defs: function total
    count = 0
    return count
