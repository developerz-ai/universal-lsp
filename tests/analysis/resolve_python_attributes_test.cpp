// `self.side = 1` declares the attribute `side` of a class with no base, and `self.side: int = 1`
// that of any class: one definition however often it is assigned, with its reads and writes
// (extract/collector_attributes.cpp).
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
        box("assigned beside that base", "Cube.__init__", "Box.side", "certain",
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
                 "none"}));

} // namespace
