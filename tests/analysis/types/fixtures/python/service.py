"""Orders: annotated classes, calls through `self`, generators, coroutines."""
import os
from typing import Union

from warehouse import Carrier, make_carrier

LIMIT = 10
RATIO = 0.5
NAMES = ["a", "b", "c", "d", "e", "f"]


class Item:
    weight: float = 1.0
    label = "item"

    def __init__(self, sku: str, count: int = 1) -> None:
        self.sku = sku
        self.count = count

    def scaled(self, by: int) -> "Item":
        return Item(self.sku, by)

    @property
    def total(self) -> float:
        return self.weight


class Order(Item):
    def __init__(
        self,
        items: list[Item],  # a comment between parameters is no parameter
        carrier: Carrier,
        # nor is this one
        note: Union[str, None] = None,
        *flags,
        urgent: bool = False,
        **extra,
    ) -> None:
        super().__init__("order")
        self.items = items
        self.carrier = carrier
        self.note = note

    def first(self) -> Item:
        return self.items[0]

    def rescale(self):
        head = self.first()
        again = head.scaled(3)
        return again.scaled(by=4)

    def each(self):
        for item in self.items:
            yield item

    def ship(self):
        shipped = self.carrier.ship(self)
        status = shipped.status
        return status

    @staticmethod
    def empty():
        return Order([], make_carrier())

    async def load(self) -> Item:
        return self.first()


def identity(value):
    return value


def outer(order: Order):
    count = 0

    def bump(step: int):
        nonlocal count
        count = step
        return identity(step)

    def produce():
        yield bump(1)

    bumped = bump(2)
    stream = produce()
    pick = lambda item, default=None: item
    return bumped, stream, pick


async def main(order: Order) -> None:
    coroutine = order.load()
    item = await order.load()
    sku = item.sku
    home = os.environ.get("HOME")
    carrier = make_carrier()
    route = carrier.route(home).name


order = Order([Item("x"), Item("y", 2), Item("z", 3), Item("w"), Item("v")], make_carrier(), None)
scaled = order.rescale()
text = identity("text")
number = identity(LIMIT)
label = order.label
weight = order.first().weight
by_name = {name: Item(name) for name in NAMES if name}
mixed = 1
mixed = "now a string"

try:
    found = scaled.scaled(2)
except (KeyError, ValueError) as error:
    found = scaled
finally:
    done = True

if done:
    with open("log") as log:
        line = log.read()
