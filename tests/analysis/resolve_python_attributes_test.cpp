// `self.side = 1` declares the attribute `side` of its class: one definition however often it is
// assigned, with its reads and writes (extract/collector_attributes.cpp). In a class with a base
// it is the base's, where the body of that declares it: the resolver asks (Lookup::find_member).
#include "edge_cases.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class PythonAttributes : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(PythonAttributes, HaveTheirUses) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

const std::string kBox = "class Box:\n    def __init__(self, side):\n        self.side = side\n\n"
                         "    def area(self):\n        return self.side * self.side\n\n"
                         "    def grow(self):\n        self.side = self.side + 1\n\n\n"
                         "class Other:\n    def __init__(self):\n        self.side = 2\n\n"
                         "    def width(self):\n        return self.side\n";

EdgeCase box(const char* what, const std::string& from, const std::string& to,
             const std::string& expected, const std::string& more = "") {
    return {what, {{"box.py", kBox + more}}, "box.py:" + from, "box.py:" + to, expected};
}

/// `Cube` says what its own `side` is, whatever `Box` says of the one it has.
const std::string kCube = "\n\nclass Cube(Box):\n    def __init__(self):\n"
                          "        self.side: float = 3\n\n"
                          "    def volume(self):\n        return self.side\n\n"
                          "    def melt(self):\n        self.side = 0\n\n\n"
                          "class Die(Cube):\n    def roll(self):\n        return self.side\n";

INSTANTIATE_TEST_SUITE_P(
    AnnotatedBesideABase, PythonAttributes,
    ::testing::Values(
        box("read", "Cube.volume", "Cube.side", "certain", kCube),
        box("and not the base's", "Cube.volume", "Box.side", "none", kCube),
        box("written where it is declared", "Cube.__init__", "Cube.side", "certain", kCube),
        box("nor is the base's written there", "Cube.__init__", "Box.side", "none", kCube),
        box("written again, without a type", "Cube.melt", "Cube.side", "certain", kCube),
        box("read in a class below", "Die.roll", "Cube.side", "certain", kCube),
        box("of an instance", "run", "Cube.side", "certain",
            kCube + "\n\ndef run(c: Cube):\n    return c.side\n"),
        box("the base's own", "Box.area", "Box.side", "certain", kCube),
        // The first that says a type, not the first.
        box("after a write without one", "Cube.volume", "Cube.side", "certain",
            "\n\nclass Cube(Box):\n    def __init__(self):\n        self.side = None\n"
            "        self.side: float = 3\n\n    def volume(self):\n        return self.side\n"),
        EdgeCase{"a base nobody indexed",
                 {{"box.py", "import lib\n\n\nclass Box(lib.Base):\n    def __init__(self):\n"
                             "        self.side: int = 1\n\n    def area(self):\n"
                             "        return self.side\n"}},
                 "box.py:Box.area",
                 "box.py:Box.side",
                 "certain"},
        box("a type alone", "Cube.volume", "Cube.side", "certain",
            "\n\nclass Cube(Box):\n    def __init__(self):\n        self.side: float\n\n"
            "    def volume(self):\n        return self.side\n"),
        box("a type alone, in the class's body", "Cube.volume", "Cube.side", "certain",
            "\n\nclass Cube(Box):\n    side: float\n\n    def __init__(self):\n"
            "        self.side = 3\n\n    def volume(self):\n        return self.side\n"),
        box("which the assignment writes", "Cube.__init__", "Cube.side", "certain",
            "\n\nclass Cube(Box):\n    side: float\n\n    def __init__(self):\n"
            "        self.side = 3\n"),
        box("and not the base's then", "Cube.__init__", "Box.side", "none",
            "\n\nclass Cube(Box):\n    side: float\n\n    def __init__(self):\n"
            "        self.side = 3\n"),
        // Two writes, one with a type: the class's own, once.
        box("no second one of a write without a type", "Cube.melt", "Box.side", "none", kCube),
        EdgeCase{"the class's body has it",
                 {{"box.py", "import lib\n\n\nclass Box(lib.Base):\n    side = 0\n\n"
                             "    def __init__(self):\n        self.side: int = 1\n\n"
                             "    def area(self):\n        return self.side\n"}},
                 "box.py:Box.area",
                 "box.py:Box.side",
                 "certain"}));

INSTANTIATE_TEST_SUITE_P(
    Python, PythonAttributes,
    ::testing::Values(
        box("read", "Box.area", "Box.side", "certain"),
        box("written where it is declared", "Box.__init__", "Box.side", "certain"),
        box("written again", "Box.grow", "Box.side", "certain"),
        box("of an instance", "run", "Box.side", "certain",
            "\n\ndef run(b: Box):\n    return b.side\n"),
        box("in a class whose base assigns it", "Cube.volume", "Box.side", "certain",
            "\n\nclass Cube(Box):\n    def volume(self):\n        return self.side\n"),
        // As Ruby's `@side`: who asks where a Cube has it from is led to where Cube gives it one.
        box("assigned beside a base that assigns it", "Cube.__init__", "Cube.side", "certain",
            "\n\nclass Cube(Box):\n    def __init__(self):\n        self.side = 3\n"),
        box("and not the base's", "Cube.__init__", "Box.side", "none",
            "\n\nclass Cube(Box):\n    def __init__(self):\n        self.side = 3\n"),
        box("not another class's", "Box.area", "Other.side", "none"),
        box("nor the other way", "Other.width", "Box.side", "none"),
        // One target each, or the uses would be candidates.
        EdgeCase{"declared by the class's body",
                 {{"box.py", "class Box:\n    side = 0\n\n    def __init__(self):\n"
                             "        self.side = 1\n\n    def area(self):\n"
                             "        return self.side\n"}},
                 "box.py:Box.area",
                 "box.py:Box.side",
                 "certain"},
        EdgeCase{"a property set in __init__",
                 {{"box.py", "class Box:\n    def __init__(self):\n        self.side = 1\n\n"
                             "    @property\n    def side(self):\n        return self._side\n\n"
                             "    def area(self):\n        return self.side\n"}},
                 "box.py:Box.area",
                 "box.py:Box.side",
                 "certain"},
        // fastapi's `class Path(Param): in_ = ParamTypes.path`, where `Param` has `in_:
        // ParamTypes`.
        EdgeCase{"the nearest class's, though the base says the type",
                 {{"box.py", "class Param:\n    kind: str\n\n\nclass Path(Param):\n"
                             "    kind = 'path'\n\n    def __init__(self):\n"
                             "        self.kind = self.kind\n"}},
                 "box.py:Path.__init__",
                 "box.py:Path.kind",
                 "certain"},
        EdgeCase{"a base nobody indexed",
                 {{"box.py", "import lib\n\n\nclass Box(lib.Base):\n    def __init__(self):\n"
                             "        self.side = 1\n\n    def area(self):\n"
                             "        return self.side\n"}},
                 "box.py:Box.area",
                 "box.py:Box.side",
                 "certain"}));

/// `Box` stands on a class that is not here, `Cube` on `Box`; `Flat` has a base with a body.
const std::string kOutside =
    "import lib\n\n\nclass Box(lib.Base):\n    def __init__(self, side, all):\n"
    "        self.side = side\n        self.low, self.high = side\n"
    "        for self.each in all:\n            pass\n"
    "        with lib.far() as self.far:\n            pass\n        self.__own = 1\n\n"
    "    def area(self):\n        return self.side, self.low, self.each, self.far, self.__own\n\n\n"
    "class Cube(Box):\n    def __init__(self):\n        self.side = 3\n        self.deep = 4\n"
    "        self.__own = 2\n\n"
    "    def volume(self):\n        return self.side, self.deep, self.__own\n\n\n"
    "class Flat:\n    tint = 0\n    mode: int\n\n    def draw(self):\n        pass\n\n"
    "    @property\n    def edge(self):\n        return 1\n\n\n"
    "class Tile(Flat):\n    def __init__(self):\n        self.tint = 1\n        self.draw = 2\n"
    "        self.edge = 3\n        self.mode = 4\n\n"
    "    def show(self):\n        return self.tint, self.draw, self.edge, self.mode\n\n\n"
    "class Slab(Tile):\n    def __init__(self):\n        self.tint = 5\n\n"
    "    def lay(self):\n        return self.tint\n\n\n"
    "def of_class():\n    return Tile.tint\n\n\n"
    "def of_value(c: Cube, x):\n    return c.side, c.deep, x.high\n";

EdgeCase outside(const char* what, const std::string& from, const std::string& to,
                 const std::string& expected) {
    return {what, {{"box.py", kOutside}}, "box.py:" + from, "box.py:" + to, expected};
}

INSTANTIATE_TEST_SUITE_P(
    BesideABase, PythonAttributes,
    ::testing::Values(
        outside("read beside an unseen base", "Box.area", "Box.side", "certain"),
        outside("written beside one", "Box.__init__", "Box.side", "certain"),
        outside("one of several", "Box.area", "Box.low", "certain"),
        outside("a loop's", "Box.area", "Box.each", "certain"),
        outside("a with's", "Box.area", "Box.far", "certain"),
        outside("its own beside a base that assigns it", "Cube.volume", "Cube.side", "certain"),
        outside("and not the base's then", "Cube.volume", "Box.side", "none"),
        outside("so where it is written", "Cube.__init__", "Cube.side", "certain"),
        outside("one no base has", "Cube.volume", "Cube.deep", "certain"),
        // `self.__own` is `_Cube__own` in one and `_Box__own` in the other.
        outside("a private one is its class's", "Cube.volume", "Cube.__own", "certain"),
        outside("and never the base's", "Cube.volume", "Box.__own", "none"),
        outside("the base's body has it", "Tile.show", "Flat.tint", "certain"),
        outside("or its type alone", "Tile.show", "Flat.mode", "certain"),
        outside("not what is assigned to it", "Tile.show", "Tile.mode", "none"),
        outside("a body two classes up", "Slab.lay", "Flat.tint", "certain"),
        outside("so of the class", "of_class", "Flat.tint", "certain"),
        outside("and not what an instance is given", "of_class", "Tile.tint", "none"),
        // django's `self._rollback_atomics = lambda connection: None`: what it puts away is used.
        outside("a method of the base, that a test replaces", "Tile.show", "Flat.draw", "certain"),
        outside("written over", "Tile.__init__", "Flat.draw", "certain"),
        outside("a property of the base is the one", "Tile.show", "Flat.edge", "certain"),
        outside("of a value, its class's", "of_value", "Cube.side", "certain"),
        outside("that no base has", "of_value", "Cube.deep", "certain"),
        outside("of who knows what: a guess", "of_value", "Box.high", "candidate")));

const std::string kGiven =
    "import lib\n\n\nclass Real:\n    def run(self):\n        return 1\n\n\n"
    "class Other:\n    def run(self):\n        return 2\n\n\n"
    "class Child(lib.Base):\n    def __init__(self):\n        self.api = Other()\n\n"
    "    @classmethod\n    def make(cls):\n        cls.api.run()\n\n\n"
    "def of_class():\n    Child.api.run()\n\n\n"
    "def of_object():\n    Child().api.run()\n";

EdgeCase given(const char* what, const std::string& from, const std::string& expected) {
    return {what, {{"box.py", kGiven}}, "box.py:" + from, "box.py:Other.run", expected};
}

// What `__init__` gives an object is none of its class: the base may have another.
INSTANTIATE_TEST_SUITE_P(OfAClassWithAnUnseenBase, PythonAttributes,
                         ::testing::Values(given("read of the class", "of_class", "candidate"),
                                           given("in a class method", "Child.make", "candidate"),
                                           given("read of an object", "of_object", "certain")));

} // namespace
