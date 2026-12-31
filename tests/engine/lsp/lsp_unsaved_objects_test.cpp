// Who has a method that goes by the name of an interface's, while one of the two is typed and not
// saved, and no class with a name has it: an object that is written out, the body of an enum's
// constant, a record's component, a module that a class takes in beside its base.
#include "lsp_program_fixture.hpp"

namespace ulsp::test {
namespace {

using Texts = std::map<std::string, std::string>;

Texts with(Texts files, const std::string& path, const std::string& text) {
    files[path] = text;
    return files;
}

const std::vector<UnsavedProgram>& programs() {
    static const Texts kHull{{"hull.ts", "export interface Hull { girth(): number }\n"
                                         "export const of = (h: Hull) => h.girth();\n"}};
    static const std::pair<std::string, std::string> kGirth{"hull.ts", "|girth(): number"};
    static const Texts kJava{
        {"quay/Hull.java", "package quay;\ninterface Hull { int girth(); }\n"},
        {"quay/Old.java", "package quay;\nclass Old { public int girth() { return 1; } }\n"}};
    static const std::pair<std::string, std::string> kJavaGirth{"quay/Hull.java", "int |girth"};
    static const Texts kRuby{
        {"hull.rb", "class Hull\n  def girth = 1\n  def twice = girth * 2\nend\n"}};
    static const std::pair<std::string, std::string> kRubyGirth{"hull.rb", "def |girth"};
    static const std::vector<UnsavedProgram> kPrograms{
        {"AnObjectInAVariableOfTheType",
         kHull,
         {{"new.ts", "import { of, type Hull } from './hull';\n"
                     "const o: Hull = { girth: () => 5 };\nof(o);\n"}},
         kGirth,
         {"new.ts:2"}},
        {"AnObjectThatIsAnArgument",
         kHull,
         {{"new.ts", "import { of } from './hull';\nof({ girth() { return 5; } });\n"}},
         kGirth,
         {"new.ts:2"}},
        {"AnObjectThatAFunctionGives",
         kHull,
         {{"new.ts", "import { of, type Hull } from './hull';\n"
                     "const make = (): Hull => ({ girth() { return 3; } });\nof(make());\n"}},
         kGirth,
         {"new.ts:2"}},
        {"AClassWithoutAName",
         kHull,
         {{"new.ts", "import { of, type Hull } from './hull';\nconst make = (n: number) =>\n"
                     "  new (class implements Hull { girth() { return n; } })();\n"
                     "of(make(3));\n"}},
         kGirth,
         {"new.ts:3"}},
        {"AnObjectTypedIntoASavedFile",
         with(kHull, "late.ts", "import { of, type Hull } from './hull';\n"),
         {{"late.ts", "import { of, type Hull } from './hull';\n"
                      "const o: Hull = { girth: () => 5 };\nof(o);\n"}},
         kGirth,
         {"late.ts:2"}},
        {"FromTheObject",
         kHull,
         {{"new.ts", "import { of, type Hull } from './hull';\n"
                     "const o: Hull = { girth: () => 5 };\nof(o);\n"}},
         {"new.ts", "{ |girth"},
         {"hull.ts:1", "new.ts:2"}},
        {"AnObjectOfAnotherType",
         kHull,
         {{"new.ts", "interface Mast { girth(): number }\nconst o: Mast = { girth: () => 5 };\n"
                     "o.girth();\n"}},
         kGirth,
         {"hull.ts:1", "hull.ts:2"},
         true},
        {"JavaAClassWithoutAName",
         kJava,
         {{"quay/New.java", "package quay;\nclass New {\n  Hull h = new Hull() {\n"
                            "    public int girth() { return 3; }\n  };\n}\n"}},
         kJavaGirth,
         {"quay/New.java:4"}},
        {"JavaTheConstantOfAnEnum",
         kJava,
         {{"quay/New.java", "package quay;\nenum New implements Hull {\n"
                            "  ONE { public int girth() { return 4; } }\n}\n"}},
         kJavaGirth,
         {"quay/New.java:3"}},
        {"JavaFromTheConstantOfAnEnum",
         kJava,
         {{"quay/New.java", "package quay;\nenum New implements Hull {\n"
                            "  ONE { public int girth() { return 4; } }\n}\n"}},
         {"quay/New.java", "int |girth"},
         {"quay/Hull.java:2", "quay/New.java:3"}},
        {"JavaTheConstantsOfAnEnumEachHaveTheirOwn",
         kJava,
         {{"quay/New.java", "package quay;\nenum New {\n  ONE { int beam() { return 4; } },\n"
                            "  TWO { int beam() { return 5; } }\n}\n"}},
         {"quay/New.java", "int |beam() { return 4"},
         {"quay/New.java:3"},
         true},
        {"JavaTheComponentOfARecord",
         kJava,
         {{"quay/New.java", "package quay;\nrecord New(int girth) implements Hull {}\n"}},
         kJavaGirth,
         {"quay/New.java:2"}},
        // What `New` has from `Old` is what `Hull` asks for.
        {"JavaAClassTiesItsBaseToAnInterface",
         kJava,
         {{"quay/New.java", "package quay;\nclass New extends Old implements Hull {}\n"}},
         kJavaGirth,
         {"quay/Old.java:2"}},
        {"RubyAModuleBesideTheBase",
         kRuby,
         {{"new.rb", "require_relative 'hull'\nmodule Tar\n  def girth = 7\nend\n"
                     "class Tug < Hull; prepend Tar; end\nputs Tug.new.twice\n"}},
         kRubyGirth,
         {"new.rb:3"}},
        {"RubyAModuleThatIsSaved",
         with(kRuby, "tar.rb", "module Tar\n  def girth = 7\nend\n"),
         {{"new.rb", "require_relative 'hull'\nrequire_relative 'tar'\n"
                     "class Tug < Hull; prepend Tar; end\nputs Tug.new.twice\n"}},
         kRubyGirth,
         {"tar.rb:2"}},
        {"RubyAMethodTypedIntoAModule",
         with(with(kRuby, "tar.rb", "module Tar\n  def keel = 7\nend\n"), "tug.rb",
              "require_relative 'hull'\nrequire_relative 'tar'\n"
              "class Tug < Hull; prepend Tar; end\n"),
         {{"tar.rb", "module Tar\n  def girth = 7\n  def keel = 7\nend\n"}},
         kRubyGirth,
         {"tar.rb:2"}},
        {"RubyAModuleOfAnotherClass",
         kRuby,
         {{"new.rb", "module Tar\n  def girth = 7\nend\nclass Desk; include Tar; end\n"}},
         kRubyGirth,
         {"hull.rb:2", "hull.rb:3"},
         true},
        {"PythonAClassBesideTheBase",
         {{"hull.py", "class Hull:\n    def girth(self): return 1\n"
                      "    def twice(self): return self.girth() * 2\n"}},
         {{"new.py", "from hull import Hull\nclass Tar:\n    def girth(self): return 7\n"
                     "class Tug(Tar, Hull): pass\nprint(Tug().twice())\n"}},
         {"hull.py", "def |girth"},
         {"new.py:3"}},
        {"KotlinAnObject",
         {{"hull.kt", "interface Hull { fun girth(): Int }\n"}},
         {{"new.kt", "val o = object : Hull { override fun girth() = 3 }\n"}},
         {"hull.kt", "fun |girth"},
         {"new.kt:1"}},
        {"KotlinTheConstantOfAnEnum",
         {{"hull.kt", "interface Hull { fun girth(): Int }\n"}},
         {{"new.kt", "enum class New : Hull { ONE { override fun girth() = 1 } }\n"}},
         {"hull.kt", "fun |girth"},
         {"new.kt:1"}},
        {"PhpAClassWithoutAName",
         {{"hull.php", "<?php\ninterface Hull { public function girth(); }\n"}},
         {{"new.php", "<?php\n$o = new class implements Hull {\n"
                      "  public function girth() { return 3; }\n};\n"}},
         {"hull.php", "function |girth"},
         {"new.php:3"}},
        {"PhpAPropertyThatIsAParameter",
         {{"hull.php", "<?php\nclass Hull {\n  protected $girth = 1;\n"
                       "  function twice() { return $this->girth * 2; }\n}\n"}},
         {{"new.php", "<?php\nclass Tug extends Hull {\n"
                      "  public function __construct(protected $girth) {}\n}\n"}},
         {"hull.php", "$|girth"},
         {"new.php:3"}},
        {"ScalaAnObject",
         {{"hull.scala", "trait Hull { def girth: Int }\n"}},
         {{"new.scala", "object New {\n  val o = new Hull { def girth = 3 }\n}\n"}},
         {"hull.scala", "def |girth"},
         {"new.scala:2"}},
        {"ScalaACaseClass",
         {{"hull.scala", "trait Hull { def girth: Int }\n"}},
         {{"new.scala", "case class New(girth: Int) extends Hull\n"}},
         {"hull.scala", "def |girth"},
         {"new.scala:1"}},
        {"SwiftATypeOfALibrary",
         {{"hull.swift", "protocol Hull { func girth() -> Int }\n"}},
         {{"new.swift", "extension Int: Hull {\n  func girth() -> Int { return 3 }\n}\n"}},
         {"hull.swift", "func |girth"},
         {"new.swift:2"}},
    };
    return kPrograms;
}

class LspUnsavedObjects : public LspUnsavedPrograms {};

TEST_P(LspUnsavedObjects, WritesOrNamesEachPlace) {
    writes_or_names_each_place();
}

INSTANTIATE_TEST_SUITE_P(Programs, LspUnsavedObjects, testing::ValuesIn(programs()), program_name);

} // namespace
} // namespace ulsp::test
