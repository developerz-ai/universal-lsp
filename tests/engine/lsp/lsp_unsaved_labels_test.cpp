// A parameter that is renamed, and the calls that name it where the label rename did not look: in a
// text that nobody saved, and by the other name that a file gives the function.
#include "lsp_program_fixture.hpp"

namespace ulsp::test {
namespace {

using Texts = std::map<std::string, std::string>;

const std::vector<UnsavedProgram>& programs() {
    static const Texts kPython{{"berth.py", "def dock(draught): return draught\n"}};
    static const std::pair<std::string, std::string> kDraught{"berth.py", "dock(|draught"};
    static const Texts kPackage{
        {"quay/__init__.py", "from .berth import dock as moor, dock\n"},
        {"quay/berth.py", "def dock(draught): return draught\n"},
        {"user.py", "from quay import moor\nimport quay\nmoor(draught=2)\nquay.dock(draught=3)\n"
                    "quay.moor(draught=4)\n"}};
    static const std::pair<std::string, std::string> kInside{"quay/berth.py", "dock(|draught"};
    static const std::vector<UnsavedProgram> kPrograms{
        {"PythonAFileThatIsNew",
         kPython,
         {{"new.py", "from berth import dock\nprint(dock(draught=2))\n"}},
         kDraught,
         {"new.py:2"}},
        {"PythonByAnotherNameInANewFile",
         kPython,
         {{"new.py", "from berth import dock as moor\nprint(moor(draught=2))\n"}},
         kDraught,
         {"new.py:2"}},
        {"PythonACallTypedIntoASavedFile",
         {{"berth.py", "def dock(draught): return draught\n"}, {"user.py", "pass\n"}},
         {{"user.py", "from berth import dock\nprint(dock(draught=2))\n"}},
         kDraught,
         {"user.py:2"}},
        // The index has the call where it was.
        {"PythonACallThatIsNoMore",
         {{"berth.py", "def dock(draught): return draught\n"},
          {"user.py", "from berth import dock\nprint(dock(draught=2))\n"}},
         {{"user.py", "from berth import dock\nprint(dock(2))\n"}},
         kDraught,
         {"berth.py:1"},
         true},
        {"PythonAFunctionOfAnotherModule",
         kPython,
         {{"new.py", "def dock(draught): return 1\nprint(dock(draught=2))\n"}},
         kDraught,
         {"berth.py:1"},
         true},
        {"PythonThePackageHasAnotherName",
         kPackage,
         {},
         kInside,
         {"quay/berth.py:1", "user.py:3", "user.py:4", "user.py:5"}},
        {"PythonAnotherNameOfAnotherName",
         {{"quay/__init__.py", "from .berth import dock as moor\n"},
          {"quay/berth.py", "def dock(draught): return draught\n"},
          {"port.py", "from quay import moor as tie\n"},
          {"user.py", "from port import tie\ntie(draught=2)\n"}},
         {},
         kInside,
         {"user.py:2"}},
        {"PythonAClassByAnotherName",
         {{"quay/__init__.py", "from .berth import Berth as Mooring\n"},
          {"quay/berth.py",
           "class Berth:\n    def __init__(self, draught):\n        self.d = draught\n"},
          {"user.py", "from quay import Mooring\nMooring(draught=2)\n"}},
         {},
         {"quay/berth.py", "self, |draught"},
         {"user.py:2"}},
        {"PythonAValueOfThePackage",
         {{"quay/__init__.py", "from . import berth\nmoor = berth.dock\n"},
          {"quay/berth.py", "def dock(draught): return draught\n"},
          {"user.py", "from quay import moor\nmoor(draught=2)\n"}},
         {},
         kInside,
         {"user.py:2"}},
        {"PythonAValueOfThePackageByAnotherName",
         {{"quay/__init__.py", "from . import berth\nmoor = berth.dock\n"},
          {"quay/berth.py", "def dock(draught): return draught\n"},
          {"user.py", "from quay import moor as tie\ntie(draught=2)\n"}},
         {},
         kInside,
         {"user.py:2"}},
        {"PythonTheOtherNameOfAnotherFunction",
         {{"berth.py", "def dock(draught): return draught\n"},
          {"user.py", "from os import path as moor\nmoor(draught=2)\n"
                      "def tie(draught): return draught\ntie(draught=3)\n"}},
         {},
         kDraught,
         {"berth.py:1"},
         true},
        // No constructor, for all that one may be called so.
        {"PythonATableForAFunctionCalledInit",
         {{"bill.py", "def init(price): return price\n"}},
         {{"new.py", "from bill import init\nopts = {}\ninit(**opts)\n"}},
         {"bill.py", "init(|price"},
         {"new.py:3"}},
        {"PythonAFunctionCalledInitByAnotherName",
         {{"bill.py", "def init(price): return price\n"},
          {"hub.py", "from bill import init as begin\n"},
          {"user.py", "from hub import begin\nbegin(price=2)\n"}},
         {},
         {"bill.py", "init(|price"},
         {"user.py:2"}},
        {"RubyAFileThatIsNew",
         {{"berth.rb", "def dock(draught:) = draught\n"}},
         {{"new.rb", "require_relative 'berth'\nputs dock(draught: 2)\n"}},
         {"berth.rb", "dock(|draught"},
         {"new.rb:2"}},
        {"KotlinAFileThatIsNew",
         {{"quay/berth.kt", "package quay\nfun dock(draught: Int) = draught\n"}},
         {{"app/new.kt", "package app\nimport quay.dock\nval n = dock(draught = 2)\n"}},
         {"quay/berth.kt", "dock(|draught"},
         {"app/new.kt:3"}},
        {"KotlinByAnotherName",
         {{"quay/berth.kt", "package quay\nfun dock(draught: Int) = draught\n"},
          {"app/user.kt", "package app\nimport quay.dock as moor\nval n = moor(draught = 2)\n"}},
         {},
         {"quay/berth.kt", "dock(|draught"},
         {"app/user.kt:3"}},
        {"PhpByAnotherName",
         {{"berth.php", "<?php\nnamespace Quay;\nfunction dock($draught) { return $draught; }\n"},
          {"user.php", "<?php\nuse function Quay\\dock as moor;\necho moor(draught: 2);\n"}},
         {},
         {"berth.php", "dock($|draught"},
         {"user.php:3"}},
        {"CsharpByAnotherName",
         {{"Berth.cs", "namespace Quay { class Berth { public Berth(int draught) {} } }\n"},
          {"User.cs", "using Mooring = Quay.Berth;\n"
                      "class User { Mooring m = new Mooring(draught: 2); }\n"}},
         {},
         {"Berth.cs", "int |draught"},
         {"User.cs:2"}},
        {"ScalaByAnotherName",
         {{"Berth.scala", "package quay\nobject Berth { def dock(draught: Int) = draught }\n"},
          {"User.scala",
           "import quay.Berth.{dock => moor}\nobject User { val n = moor(draught = 2) }\n"}},
         {},
         {"Berth.scala", "dock(|draught"},
         {"User.scala:2"}},
        {"SwiftAFileThatIsNew",
         {{"berth.swift", "func dock(draught: Int) -> Int { draught }\n"}},
         {{"new.swift", "let n = dock(draught: 2)\n"}},
         {"berth.swift", "dock(|draught"},
         {"new.swift:1"}},
    };
    return kPrograms;
}

class LspUnsavedLabels : public LspUnsavedPrograms {};

TEST_P(LspUnsavedLabels, WritesOrNamesEachPlace) {
    writes_or_names_each_place();
}

INSTANTIATE_TEST_SUITE_P(Programs, LspUnsavedLabels, testing::ValuesIn(programs()), program_name);

} // namespace
} // namespace ulsp::test
