// A rename of a method that a class has by another name of its base: an alias, a variable, what a
// function makes of it. No edge leads from the class to the base, and the uses and the methods
// below it were left as they were without a word.
#include "marked_rename.hpp"

namespace ulsp::test {
namespace {
const std::vector<MarkedRename>& cases() {
    static const std::vector<MarkedRename> kCases{
        {"VariablePython", {{"a.py", R"(class Till:
    def <!shut!>(self):
        return 1


Base = Till


class Low(Base):
    def <~shut~>(self):
        return 2


class Near(Base):
    pass


def make(b):
    return b


Wide = make(Till)


class More(Wide):
    pass


def go(n: Near, m: More):
    n.<~shut~>()
    m.<~shut~>()


Other = make(dict)


class Box(Other):
    def shut(self):
        return 3


def far(b: Box):
    return b.shut()
)"}}},
        {"VariableBehindAConditionPython",
         {{"h/base.py", R"(class Base:
    def <!shut!>(self):
        return 1
)"},
          {"h/x.py", R"(from typing import TYPE_CHECKING

from h.base import Base

if TYPE_CHECKING:
    _Base = Base
else:
    _Base = Base


class Handler(_Base):
    pass


def go(h: Handler):
    h.<~shut~>()


class More(Handler):
    def run(self):
        self.<~shut~>()
)"}}},
        {"ConstantTypeScript", {{"a.ts", R"(export class Till { <!shut!>() { return 1; } }
const Kind = Till;
class Low extends Kind {}
class Next extends Kind { <~shut~>() { return 2; } }
function mix<T>(base: T): T { return base; }
const Mixed = mix(Till);
class More extends Mixed {}
export function go(l: Low, m: More) {
  l.<~shut~>();
  m.<~shut~>();
}
)"}}},
        {"AliasKotlin", {{"a.kt", R"(package shop
open class Till { fun <!shut!>() = 1 }
typealias Base = Till
class Low : Base()
fun go(l: Low) = l.<~shut~>()
)"}}},
        {"AliasCpp", {{"a.cpp", R"(struct Till { int <!shut!>() { return 1; } };
using Base = Till;
struct Low : Base {};
typedef Till Old;
struct More : Old { int <~shut~>() { return 2; } };
int go(Low& l) { return l.<~shut~>(); }
)"}}},
        {"AliasSwift", {{"a.swift", R"(class Till { func <!shut!>() -> Int { return 1 } }
typealias Base = Till
class Low: Base {}
func go(l: Low) -> Int { return l.<~shut~>() }
)"}}},
        {"ConstantRuby", {{"a.rb", R"(class Till
  def <!shut!>
    1
  end
end
Base = Till
class Low < Base
  def <~shut~>
    2
  end
end
)"}}},
        // `Row` has members of its own, and is no other name of what those are of.
        {"TypeWithMembersTypeScript", {{"a.ts", R"(export class Till { <!shut!>() { return 1; } }
type Row = { till: Till; shut(): number };
export function go(r: Row, t: Till) {
  t.<<shut>>();
}
)"}}},
    };
    return kCases;
}

class EngineMcpBaseNames : public MarkedRenames {};

TEST_P(EngineMcpBaseNames, WritesTheProvenAndAsksOfTheRest) {
    writes_the_proven_and_asks_of_the_rest(GetParam());
}

INSTANTIATE_TEST_SUITE_P(Each, EngineMcpBaseNames, ::testing::ValuesIn(cases()),
                         [](const auto& made) { return made.param.test; });

} // namespace
} // namespace ulsp::test
