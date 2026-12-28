// Python's uses that no call shows: a type under another name in an annotation, a base that is a
// value, a class named in a string; and what a keyword given to a class names.
#include "analysis/graph/code_graph.hpp"
#include "analysis/parse/language_registry.hpp"
#include "edge_cases.hpp"
#include "project.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class PythonUses : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(PythonUses, AreEdges) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

const std::map<std::string, std::string> kShop{
    {"kinds.py", "from typing import Dict, TypeVar, Union\nfrom lib import declarative_base\n\n"
                 "IncEx = Union[int, str]\nT = TypeVar('T')\nBase = declarative_base()\n"
                 "count = 1\n\n\nclass Kind:\n    pass\n\n\ndef Maker():\n    return 1\n"},
    {"till.py",
     "from typing import Annotated, List, Literal\n\nimport kinds\nfrom kinds import Base, IncEx, "
     "Kind, Maker, T\n\n\n"
     "class Till(Base):\n    kind: Kind\n\n\nclass Side(kinds.Base):\n    pass\n\n\n"
     "class Best(Till):\n    pass\n\n\n"
     "def plain(a: IncEx) -> None: ...\n\n\ndef inside(a: List[IncEx]) -> None: ...\n\n\n"
     "def gives() -> T: ...\n\n\ndef whole(a: kinds.IncEx) -> None: ...\n\n\n"
     "def text(a: 'Till') -> None: ...\n\n\ndef held(a: List['Till']) -> None: ...\n\n\n"
     "def later() -> 'Till': ...\n\n\ndef value(a: Literal['Till']) -> None: ...\n\n\n"
     "def noted(a: Annotated[int, 'Till']) -> None: ...\n\n\n"
     "def words(a: 'no Till') -> None: ...\n\n\ndef of_class(a: Kind) -> None: ...\n\n\n"
     "def makes(a: Maker) -> None: ...\n\n\n"
     "def hidden():\n    IncEx = int\n    b: IncEx = 1\n    return b\n"}};

EdgeCase shop(const char* what, const std::string& from, const std::string& to,
              const std::string& expected) {
    return {what, kShop, "till.py:" + from, to, expected};
}

INSTANTIATE_TEST_SUITE_P(
    Annotations, PythonUses,
    ::testing::Values(shop("an alias", "plain", "kinds.py:IncEx", "certain"),
                      shop("in a list", "inside", "kinds.py:IncEx", "certain"),
                      shop("a type variable, returned", "gives", "kinds.py:T", "certain"),
                      shop("through its module", "whole", "kinds.py:IncEx", "certain"),
                      shop("a class stays one", "of_class", "kinds.py:Kind", "certain"),
                      shop("a class named in a string", "text", "till.py:Till", "certain"),
                      shop("in one inside a list", "held", "till.py:Till", "certain"),
                      shop("returned", "later", "till.py:Till", "certain"),
                      shop("a string that is a value", "value", "till.py:Till", "none"),
                      shop("one that is a note", "noted", "till.py:Till", "none"),
                      shop("a string that is no name", "words", "till.py:Till", "none"),
                      shop("a local of the name", "hidden", "kinds.py:IncEx", "none"),
                      shop("a function is no type", "makes", "kinds.py:Maker", "none")));

INSTANTIATE_TEST_SUITE_P(
    BasesThatAreValues, PythonUses,
    ::testing::Values(shop("declarative_base()", "Till", "kinds.py:Base", "certain"),
                      shop("through its module", "Side", "kinds.py:Base", "certain"),
                      shop("a class is a base, no value", "Best", "till.py:Till", "certain")));

/// "callee:parameter" of every keyword label in `path`, in order.
std::string labels(const graph::CodeGraph& g, const std::string& path) {
    const auto& resolver = g.resolver();
    std::string out;
    for (const auto& t : resolver.keyword_targets(resolver.find(path).value())) {
        const auto& there = resolver.surface(t.callee.file);
        out += (out.empty() ? "" : " ") +
               std::string(there.str(there.defs.qualified_name[t.callee.def])) + ":" +
               std::string(there.str(there.params.name[t.parameter]));
    }
    return out;
}

std::string labels(const std::map<std::string, std::string>& files, const std::string& path) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(g, files);
    return labels(g, path);
}

TEST(PythonKeywords, NameWhatTheConstructorTakes) {
    const std::string shapes =
        "import lib\n\n\nclass Box:\n    def __init__(self, side, *, tint=0): ...\n\n\n"
        "class Cube(Box):\n    pass\n\n\nclass Own(Box):\n    def __init__(self, own): ...\n\n\n"
        "class Far(lib.Base):\n    pass\n\n\nclass Near(lib.Base):\n"
        "    def __init__(self, near): ...\n";
    EXPECT_EQ(labels({{"shapes.py", shapes},
                      {"use.py", "import shapes\nfrom shapes import Box, Cube as C, Own\n\n\n"
                                 "def run():\n    Box(side=1, tint=2)\n    C(side=1)\n"
                                 "    Own(own=1)\n    Own(side=1)\n    shapes.Box(tint=1)\n"
                                 "    shapes.Far(side=1)\n    shapes.Near(near=1)\n"}},
                     "use.py"),
              "Box.__init__:side Box.__init__:tint Box.__init__:side Own.__init__:own "
              "Box.__init__:tint Near.__init__:near");
}

// `Row(side=1)` runs the constructor that `@dataclass` makes of its fields, not `Box`'s.
TEST(PythonKeywords, NameNoParameterOfABaseWhereTheClassHasTheField) {
    const std::string box = "class Box:\n    def __init__(self, side, tint): ...\n\n\n";
    EXPECT_EQ(labels({{"a.py", box + "@dataclass\nclass Row(Box):\n    side: int = 0\n\n\n"
                                     "class Low(Box):\n    def put(self):\n"
                                     "        self.side = 1\n\n\n"
                                     "Row(side=1)\nLow(side=1)\n"}},
                     "a.py"),
              "Box.__init__:side");
}

const std::string kSided = "import lib\n\n\nclass Box:\n    def __init__(self, side):\n"
                           "        self.side = side\n\n\n";
const std::string kRow = "@lib.dataclass\nclass Row(Box):\n    side: int = 0\n\n\n";

// A value in a class's body is what a constructor takes only where something makes one: a
// decorator, of that class or of one below it, or a base that is not here.
TEST(PythonKeywords, NameTheParameterWhereNoConstructorIsMade) {
    const auto of = [](const std::string& classes) {
        return labels({{"a.py", kSided + classes + "\n\nLow(side=1)\n"}}, "a.py");
    };
    const std::string parameter = "Box.__init__:side";
    EXPECT_EQ(of("class Low(Box):\n    side = 0\n"), parameter);
    EXPECT_EQ(of("@lib.register\nclass Low(Box):\n    tag = 0\n"), parameter)
        << "a decorator, and no field for what it would make";
    EXPECT_EQ(of(kRow + "class Low(Row):\n    pass\n"), "") << "a base's is made, and inherited";
    EXPECT_EQ(of(kRow + "class Low(Row):\n    side = 1\n"), "");
    EXPECT_EQ(of(kRow + "class Low(Row):\n    def __init__(self, side): ...\n"),
              "Low.__init__:side");
    const std::string kind = "class Kind(lib.Model):\n    size: int\n\n"
                             "    def __init__(self, side): ...\n\n\n";
    EXPECT_EQ(of(kind + "class Low(Kind):\n    side: int\n"), "") << "lib.Model may make one";
    EXPECT_EQ(of(kind + "class Low(Kind):\n    pass\n"), "Kind.__init__:side");
}

TEST(PythonKeywords, FollowADecoratorPutOnAClassOfAnotherFile) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(g, {{"shapes.py", kSided + "class Row(Box):\n    side: int = 0\n"},
                   {"use.py", "from shapes import Row\n\n\nRow(side=1)\n"}});
    EXPECT_EQ(labels(g, "use.py"), "Box.__init__:side");
    test::feed(g, "shapes.py", kSided + kRow);
    g.settle();
    EXPECT_EQ(labels(g, "use.py"), "");
}

} // namespace
