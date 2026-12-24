// `self.side = 1` declares the attribute `side` of a class with no base: one definition however
// often it is assigned, with its reads and writes (extract/collector_attributes.cpp).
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
        EdgeCase{"a base nobody indexed",
                 {{"box.py", "import lib\n\n\nclass Box(lib.Base):\n    def __init__(self):\n"
                             "        self.side = 1\n\n    def area(self):\n"
                             "        return self.side\n"}},
                 "box.py:Box.area",
                 "box.py:Box.side",
                 "none"}));

} // namespace
