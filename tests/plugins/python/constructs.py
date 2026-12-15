"""Everyday Python: every form a definition, an import or a use takes."""
from __future__ import annotations

import os
import os.path as osp
import collections.abc, json
from dataclasses import dataclass, field
from typing import Generic, Protocol, TypeVar, overload
from . import sibling
from .. import parent as up
from .store import Repo, Record as Row
from .kinds import *

__all__ = ["Shape", "Square", "total"]

LIMIT = 8
DEFAULT_NAME: str = "shape"
first, second = 1, 2
T = TypeVar("T")
Vector = list[float]
type Matrix = list[Vector]
type Box[T] = list[T]


class Shape(Protocol):
    def area(self) -> float: ...


@dataclass(frozen=True)
class Square:
    """A square."""

    side: float
    name: str = DEFAULT_NAME
    tags: list[str] = field(default_factory=list)
    count = 0

    class Meta:
        ordering = ["side"]

    def __post_init__(self) -> None:
        self.label = self.name.upper()
        self._cache: dict[str, float] = {}

    @property
    def area(self) -> float:
        return self.side**2

    @area.setter
    def area(self, value: float) -> None:
        raise AttributeError(value)

    @classmethod
    def unit(cls) -> "Square":
        return cls(1.0)

    @staticmethod
    def parse(text: str) -> Square:
        return Square(float(text))

    async def save(self, repo: Repo) -> Row:
        async with repo.session() as session:
            return await session.add(self)


class Stack(Generic[T], collections.abc.Sized):
    def __init__(self) -> None:
        self.items: list[T] = []

    def __len__(self) -> int:
        return len(self.items)

    @overload
    def get(self, index: int) -> T: ...
    @overload
    def get(self, index: slice) -> list[T]: ...
    def get(self, index):
        return self.items[index]


def total(shapes: list[Shape], *extra: Shape, scale: float = 1.0, **options) -> float:
    def scaled(shape: Shape) -> float:
        nonlocal scale
        return shape.area() * scale

    double = lambda v: v * 2
    areas = [scaled(s) for s in shapes if s is not None]
    by_name = {s.name: s for s in extra}
    with open(osp.join(os.getcwd(), "out.json")) as handle, sibling.lock():
        json.dump(areas, handle)
    try:
        return double(sum(areas))
    except (TypeError, ValueError) as error:
        raise RuntimeError("bad shapes") from error


def walk(node):
    global LIMIT
    for index, child in enumerate(node.children):
        if (found := walk(child)) is not None:
            yield found
    match node:
        case Square(side=side):
            yield side
        case [head, *rest]:
            yield head
        case _:
            LIMIT -= 1


if __name__ == "__main__":
    print(total([Square.unit()]))
