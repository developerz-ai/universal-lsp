"""What the standard library hands on, by every type and every entry of the plugin's table."""
from asyncio import Future, Task
from collections import OrderedDict, defaultdict, deque
from collections.abc import AsyncGenerator, AsyncIterable, AsyncIterator, Awaitable, Collection
from collections.abc import Coroutine, Generator, Iterable, Iterator, Mapping, MutableMapping, MutableSequence
from collections.abc import MutableSet, Sequence
from typing import AbstractSet, Annotated, Any, ClassVar, DefaultDict, Deque, Dict, Final
from typing import FrozenSet, List, Set

from row import Row, load


# row: list
def t1(x: list[Row]):
    for r in x:
        r.grade()


def t2(x: List[Row]):
    for r in x:
        r.grade()


def t3(x: Sequence[Row]):
    for r in x:
        r.grade()


def t4(x: MutableSequence[Row]):
    for r in x:
        r.grade()


def t5(x: deque[Row]):
    for r in x:
        r.grade()


def t6(x: Deque[Row]):
    for r in x:
        r.grade()


def t7(x: list[Row]):
    x[0].grade()


def t8(x: list[Row]):
    for r in x[1:]:
        r.grade()


def t9(x: list[Row]):
    x.pop().grade()


def t10(x: deque[Row]):
    x.popleft().grade()


def t11(x: list[Row]):
    x.copy()[0].grade()


# row: Iterable
def t12(x: Iterable[Row]):
    for r in x:
        r.grade()


def t13(x: Iterator[Row]):
    for r in x:
        r.grade()


def t14(x: Collection[Row]):
    for r in x:
        r.grade()


def t15(x: set[Row]):
    for r in x:
        r.grade()


def t16(x: Set[Row]):
    for r in x:
        r.grade()


def t17(x: frozenset[Row]):
    for r in x:
        r.grade()


def t18(x: FrozenSet[Row]):
    for r in x:
        r.grade()


def t19(x: AbstractSet[Row]):
    for r in x:
        r.grade()


def t20(x: MutableSet[Row]):
    for r in x:
        r.grade()


def t21(x: Generator[Row, None, None]):
    for r in x:
        r.grade()


async def t22(x: AsyncIterable[Row]):
    async for r in x:
        r.grade()


async def t23(x: AsyncIterator[Row]):
    async for r in x:
        r.grade()


async def t24(x: AsyncGenerator[Row, None]):
    async for r in x:
        r.grade()


def t25(x: set[Row]):
    x.pop().grade()


# row: dict
def t26(x: dict[str, Row]):
    x["k"].grade()


def t27(x: Dict[str, Row]):
    x["k"].grade()


def t28(x: Mapping[str, Row]):
    x["k"].grade()


def t29(x: MutableMapping[str, Row]):
    x["k"].grade()


def t30(x: defaultdict[str, Row]):
    x["k"].grade()


def t31(x: DefaultDict[str, Row]):
    x["k"].grade()


def t32(x: OrderedDict[str, Row]):
    x["k"].grade()


def t33(x: dict[str, Row]):
    x.get("k").grade()


def t34(x: dict[str, Row]):
    x.pop("k").grade()


def t35(x: dict[str, Row]):
    x.setdefault("k", Row()).grade()


def t36(x: dict[str, Row]):
    x.copy()["k"].grade()


def t37(x: dict[str, Row]):
    for r in x.values():
        r.grade()


# row: Coroutine
async def t38(x: Coroutine[Any, Any, Row]):
    (await x).grade()


async def t39():
    (await load()).grade()


# row: Awaitable
async def t40(x: Awaitable[Row]):
    (await x).grade()


# row: Task
async def t41(x: Task[Row]):
    (await x).grade()


async def t42(x: Future[Row]):
    (await x).grade()


def t43(x: Task[Row]):
    x.result().grade()


# row: Annotated
def t44(x: Annotated[Row, "note"]):
    x.grade()


class Holder:
    shared: ClassVar[Row] = Row()
    fixed: Final[Row] = Row()

    def shares(self):
        self.shared.grade()

    def fixes(self):
        self.fixed.grade()
