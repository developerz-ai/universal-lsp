// A definition that was cut out of one file and typed into another, with neither saved: the files
// that take it from where it was are as they were, and what they mean leads through both texts.
#include "lsp_program_fixture.hpp"

namespace ulsp::test {
namespace {

using Texts = std::map<std::string, std::string>;

const std::vector<UnsavedProgram>& programs() {
    static const Texts kPython{
        {"berth.py", "def tonnage(): return 1\ndef twice(): return tonnage() * 2\n"},
        {"user.py", "from berth import tonnage\nprint(tonnage())\n"}};
    static const std::string kMoved = "from crane import tonnage\ndef twice(): return tonnage()\n";
    static const std::string kDef = "def tonnage(): return 1\n";
    static const std::pair<std::string, std::string> kHere{"crane.py", "def |tonnage"};
    static const Texts kClass{{"berth.py", "class Tug:\n    def haul(self): return 1\n"},
                              {"user.py", "from berth import Tug\nprint(Tug().haul())\n"}};
    static const std::string kTug = "class Tug:\n    def haul(self): return 1\n";
    static const Texts kScript{
        {"berth.ts", "export function tonnage() { return 1; }\n"},
        {"user.ts", "import { tonnage } from './berth';\nconst all = { tonnage };\ntonnage();\n"}};
    static const std::vector<UnsavedProgram> kPrograms{
        {"PythonAFunction",
         kPython,
         {{"berth.py", kMoved}, {"crane.py", kDef}},
         kHere,
         {"berth.py:1", "berth.py:2", "crane.py:1", "user.py:1", "user.py:2"}},
        {"PythonThroughAnotherModule",
         {{"berth.py", kDef},
          {"port.py", "from berth import tonnage\n"},
          {"user.py", "from port import tonnage\nprint(tonnage())\n"}},
         {{"berth.py", "from crane import tonnage\n"}, {"crane.py", kDef}},
         kHere,
         {"port.py:1", "user.py:1", "user.py:2"}},
        {"PythonOfTheModule",
         {{"berth.py", kDef}, {"user.py", "import berth\nprint(berth.tonnage())\n"}},
         {{"berth.py", "from crane import tonnage\n"}, {"crane.py", kDef}},
         kHere,
         {"user.py:2"}},
        {"PythonAllOfTheModule",
         {{"berth.py", kDef}, {"user.py", "from berth import *\nprint(tonnage())\n"}},
         {{"berth.py", "from crane import tonnage\n"}, {"crane.py", kDef}},
         kHere,
         {"user.py:2"}},
        {"PythonToAFileThatIsSaved",
         {{"berth.py", kDef},
          {"crane.py", kDef},
          {"user.py", "from berth import tonnage\nprint(tonnage())\n"}},
         {{"berth.py", "from crane import tonnage\n"}},
         kHere,
         {"user.py:1", "user.py:2"}},
        // It is handed on from another place than it was.
        {"PythonAwayFromAFileThatIsSaved",
         {{"port.py", kDef},
          {"crane.py", kDef},
          {"berth.py", "from port import tonnage\n"},
          {"user.py", "from berth import tonnage\nprint(tonnage())\n"}},
         {{"berth.py", "from crane import tonnage\n"}},
         {"port.py", "def |tonnage"},
         {"port.py:1"},
         true},
        // Both imports are there as they were. The last one counts.
        {"PythonByTheOtherOfTwoImports",
         {{"port.py", kDef},
          {"crane.py", kDef},
          {"berth.py", "from port import tonnage\nfrom crane import tonnage\n"},
          {"user.py", "from berth import tonnage\nprint(tonnage())\n"}},
         {{"berth.py", "from crane import tonnage\nfrom port import tonnage\n"}},
         {"port.py", "def |tonnage"},
         {"user.py:1", "user.py:2"}},
        // The last one is gone, and says what the first one does.
        {"PythonByTheLastOfThreeImports",
         {{"port.py", kDef},
          {"crane.py", kDef},
          {"berth.py", "from port import tonnage\nfrom crane import tonnage\n"
                       "from port import tonnage\n"},
          {"user.py", "from berth import tonnage\nprint(tonnage())\n"}},
         {{"berth.py", "from port import tonnage\nfrom crane import tonnage\n"}},
         kHere,
         {"user.py:1", "user.py:2"}},
        {"PythonAndNobodyImportsItThereYet",
         kPython,
         {{"berth.py", "def twice(): return 2\n"}, {"crane.py", kDef}},
         kHere,
         {"user.py:1", "user.py:2"}},
        {"PythonAUserThatIsTypedInToo",
         kPython,
         {{"berth.py", kMoved},
          {"crane.py", kDef},
          {"user.py", "from berth import tonnage\nprint(1)\nprint(tonnage())\n"}},
         kHere,
         {"user.py:1", "user.py:3"}},
        {"PythonAMethodOfAClass",
         kClass,
         {{"berth.py", "from crane import Tug\n"}, {"crane.py", kTug}},
         {"crane.py", "def |haul"},
         {"user.py:2"}},
        {"PythonAClass",
         kClass,
         {{"berth.py", "from crane import Tug\n"}, {"crane.py", kTug}},
         {"crane.py", "class |Tug"},
         {"user.py:1", "user.py:2"}},
        {"PythonTheBaseOfAClass",
         {{"berth.py", kTug},
          {"user.py", "from berth import Tug\nclass Small(Tug):\n    def haul(self): return 2\n"}},
         {{"berth.py", "from crane import Tug\n"}, {"crane.py", kTug}},
         {"crane.py", "def |haul"},
         {"user.py:3"}},
        {"AFunction",
         kScript,
         {{"berth.ts", "export { tonnage } from './crane';\n"},
          {"crane.ts", "export function tonnage() { return 1; }\n"}},
         {"crane.ts", "function |tonnage"},
         {"berth.ts:1", "crane.ts:1", "user.ts:1", "user.ts:2", "user.ts:3"}},
        {"AMethodOfAClass",
         {{"berth.ts", "export class Tug { haul() { return 1; } }\n"},
          {"user.ts", "import { Tug } from './berth';\nnew Tug().haul();\n"}},
         {{"berth.ts", "export { Tug } from './crane';\n"},
          {"crane.ts", "export class Tug { haul() { return 1; } }\n"}},
         {"crane.ts", "{ |haul"},
         {"user.ts:2"}},
        {"AnInterfaceThatAnObjectIsWrittenFor",
         {{"berth.ts", "export interface Tug { haul(): number }\n"},
          {"user.ts", "import type { Tug } from './berth';\n"
                      "export const tug: Tug = { haul() { return 1; } };\n"}},
         {{"berth.ts", "export type { Tug } from './crane';\n"},
          {"crane.ts", "export interface Tug { haul(): number }\n"}},
         {"crane.ts", "{ |haul"},
         {"user.ts:2"}},
        {"JavaAMethodOfAClass",
         {{"quay/Tug.java", "package quay;\nclass Tug { int haul() { return 1; } }\n"},
          {"quay/User.java",
           "package quay;\nclass User {\n  int go() { return new Tug().haul(); }\n"
           "}\n"}},
         {{"quay/Tug.java", "package quay;\n"},
          {"quay/New.java", "package quay;\nclass Tug { int haul() { return 1; } }\n"}},
         {"quay/New.java", "int |haul"},
         {"quay/User.java:3"}},
        {"JavaAClass",
         {{"quay/Tug.java", "package quay;\nclass Tug { int haul() { return 1; } }\n"},
          {"quay/User.java",
           "package quay;\nclass User {\n  int go() { return new Tug().haul(); }\n"
           "}\n"}},
         {{"quay/Tug.java", "package quay;\n"},
          {"quay/New.java", "package quay;\nclass Tug { int haul() { return 1; } }\n"}},
         {"quay/New.java", "class |Tug"},
         {"quay/User.java:3"}},
        {"GoAFunction",
         {{"port/go.mod", "module port\n"},
          {"port/berth.go", "package port\n\nfunc Tonnage() int { return 1 }\n"},
          {"port/user.go", "package port\n\nvar n = Tonnage()\n"}},
         {{"port/berth.go", "package port\n"},
          {"port/crane.go", "package port\n\nfunc Tonnage() int { return 1 }\n"}},
         {"port/crane.go", "func |Tonnage"},
         {"port/user.go:3"}},
        {"RubyAMethodOfAClass",
         {{"tug.rb", "class Tug\n  def haul = 1\nend\n"},
          {"user.rb", "require_relative 'tug'\nputs Tug.new.haul\n"}},
         {{"tug.rb", "require_relative 'new'\n"}, {"new.rb", "class Tug\n  def haul = 1\nend\n"}},
         {"new.rb", "def |haul"},
         {"user.rb:2"}},
        {"RustAFunction",
         {{"rust/Cargo.toml", "[package]\nname = \"quay\"\nversion = \"0.1.0\"\n"},
          {"rust/src/lib.rs", "mod berth;\nmod user;\nmod crane;\n"},
          {"rust/src/berth.rs", "pub fn tonnage() -> i32 { 1 }\n"},
          {"rust/src/user.rs", "use crate::berth::tonnage;\npub fn go() -> i32 { tonnage() }\n"}},
         {{"rust/src/berth.rs", "pub use crate::crane::tonnage;\n"},
          {"rust/src/crane.rs", "pub fn tonnage() -> i32 { 1 }\n"}},
         {"rust/src/crane.rs", "fn |tonnage"},
         {"rust/src/user.rs:1", "rust/src/user.rs:2"}},
        {"KotlinAFunction",
         {{"tug.kt", "fun haul() = 1\n"}, {"user.kt", "val n = haul()\n"}},
         {{"tug.kt", "val u = 1\n"}, {"new.kt", "fun haul() = 1\n"}},
         {"new.kt", "fun |haul"},
         {"user.kt:1"}},
        {"CsharpAMethodOfAClass",
         {{"Tug.cs", "class Tug { public int Haul() => 1; }\n"},
          {"User.cs", "class User { int n = new Tug().Haul(); }\n"}},
         {{"Tug.cs", "class Unused {}\n"}, {"New.cs", "class Tug { public int Haul() => 1; }\n"}},
         {"New.cs", "int |Haul"},
         {"User.cs:1"}},
    };
    return kPrograms;
}

class LspMovedDefinition : public LspUnsavedPrograms {};

TEST_P(LspMovedDefinition, WritesOrNamesEachPlace) {
    writes_or_names_each_place();
}

INSTANTIATE_TEST_SUITE_P(Programs, LspMovedDefinition, testing::ValuesIn(programs()), program_name);

} // namespace
} // namespace ulsp::test
