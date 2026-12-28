// Python's uses that no call shows: a type under another name in an annotation, a base that is a
// value, a class named in a string.
#include "edge_cases.hpp"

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

} // namespace
