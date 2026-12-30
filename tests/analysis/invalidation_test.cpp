// One save each that once left the graph saying what the files no longer do: the
// updated graph against a fresh one. random_saves_test found them; a row is what is
// left of a random project when everything not needed is taken out.
#include "one_save.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace ulsp::analysis;
using test::Save;

class Invalidation : public testing::TestWithParam<Save> {};

TEST_P(Invalidation, LeavesWhatAFreshGraphSays) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::extracted);
}

TEST_P(Invalidation, LeavesWhatAFreshGraphSaysOnceRestored) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::restored);
}

const std::string kDeep = "export function hit() {}\nexport class Item {\n  run() {}\n}\n"
                          "export function make(): Item {\n  return new Item();\n}\n";
const std::string kOfDeep = "import * as all from './mid';\nall.deep.hit();\n"
                            "all.deep.make().run();\nnew all.deep.Item().run();\n";

/// Its methods are declared by a macro.
const std::string kMid = "namespace m {\nclass Mid { public: void own(); METHODS };\n}\n";

const std::vector<Save> kSaves{
    // Which of two is `local`: the second one of a name is known by its place.
    {"LuaTwoOfOneNameTradePlaces",
     {{"hooks.lua", "local drain\ndrain = function() end\nfunction drain() end\n"},
      {"start.lua", "drain()\n"}},
     {{"hooks.lua", "function drain() end\ndrain = function() end\n"}}},
    // What a type lets out decides who sees its members, whose own words stay.
    {"SwiftATypeHidesItsMembers",
     {{"Sources/App/main.swift", "_ = c.area()\n"},
      {"Sources/Shapes/shape.swift", "public protocol Shape {\n    func area() -> Double\n}\n"}},
     {{"Sources/Shapes/shape.swift", "private protocol Shape {\n    func area() -> Double\n}\n"}}},
    {"SwiftATypeShowsItsMembers",
     {{"Sources/App/main.swift", "import Shapes\n_ = c.area()\n"},
      {"Sources/Shapes/shape.swift", "struct Shape {\n    public func area() -> Int { 1 }\n}\n"}},
     {{"Sources/Shapes/shape.swift",
       "public struct Shape {\n    public func area() -> Int { 1 }\n}\n"}}},
    {"CSharpAClassHidesItsExtensions",
     {{"lib/Lib.csproj", "<Project Sdk=\"Microsoft.NET.Sdk\"></Project>\n"},
      {"app/App.csproj", "<Project Sdk=\"Microsoft.NET.Sdk\"><ItemGroup><ProjectReference "
                         "Include=\"../lib/Lib.csproj\" /></ItemGroup></Project>\n"},
      {"lib/Ext.cs", "namespace Lib;\npublic static class Ext {\n    public static int Size(this "
                     "Box b) { return 1; }\n}\npublic class Box { }\n"},
      {"app/Use.cs", "using Lib;\nclass Use {\n    int Go(Box b) { return b.Size(); }\n}\n"}},
     {{"lib/Ext.cs", "namespace Lib;\ninternal static class Ext {\n    public static int Size(this "
                     "Box b) { return 1; }\n}\npublic class Box { }\n"}}},
    // Another class of the name is another part of it, whose base nobody here asked for.
    {"JavaASecondClassOfTheNameOpensItsOverloads",
     {{"a/Till.java", "package p;\nclass Till {\n  void tick(int n) {}\n  void tick(String s) {}\n"
                      "  void run() { tick(1); }\n}\n"},
      {"b/Row.java", "package p;\nclass Row {}\n"}},
     {{"b/Row.java", "package p;\nclass Till extends org.far.Base {}\n"}}},
    {"JavaASecondClassOfTheNameGoes",
     {{"a/Till.java", "package p;\nclass Till {\n  void tick(int n) {}\n  void tick(String s) {}\n"
                      "  void run() { tick(1); }\n}\n"},
      {"b/Till.java", "package p;\nclass Till extends org.far.Base {}\n"}},
     {{"b/Till.java", ""}}},
    // What a new file means to one saved with it is asked before that one resolves again.
    {"CSharpAFileComesWithASaveOfItsUser",
     {{"Edited.cs", "using Shop.Lib;\nclass A {\n    int Go(Box b) { return 1; }\n}\n"},
      {"Use.cs", "using Shop.Lib;\nclass U {\n    int Go(Box b) { return 1; }\n}\n"}},
     {{"Edited.cs", "using Shop.Lib;\nclass A {\n    int Go(Box b) { return 2; }\n"
                    "    int More() { return 1; }\n}\n"},
      {"Lib.cs", "namespace Shop.Lib;\npublic class Box { }\n"}}},
    // A namespace is declared by its whole name and asked for by its parts.
    {"CSharpANamespaceComes",
     {{"use.cs", "{\nusing Acme.Shapes;\n}\n"}},
     {{"shapes.cs", "namespace Acme.Shapes;\n"}}},
    // Two files in one save, and who asks looks through a third that neither is.
    {"PythonAModuleBecomesAPackage",
     {{"a.py", "def f():\n    pass\n"},
      {"hub.py", "from a import f\n"},
      {"use.py", "from hub import f\n\nf()\n"}},
     {{"a.py", ""}, {"a/__init__.py", "def f():\n    pass\n"}}},
    // What every test is handed: a file above it brings one that nobody here had asked for.
    // The folder of `app` is a root for as long as it is no package itself.
    {"PythonTheFolderAboveBecomesAPackage",
     {{"backend/app/models.py", "def run():\n    return 1\n"},
      {"backend/app/api/main.py", "from app.models import run\n\nrun()\n"}},
     {{"backend/__init__.py", "LIMIT = 3\n"}}},
    {"PythonTheFolderAboveIsNoPackageAnyMore",
     {{"backend/__init__.py", "LIMIT = 3\n"},
      {"backend/app/models.py", "def run():\n    return 1\n"},
      {"backend/app/api/main.py", "from app.models import run\n\nrun()\n"}},
     {{"backend/__init__.py", ""}}},
    {"PythonTheModuleOfAFolderAboveComes",
     {{"backend/app/api/main.py", "from app.models import run\n\nrun()\n"}},
     {{"backend/app/models.py", "def run():\n    return 1\n"}}},
    // A project in the project: the first folder above the test that has an `app` is the one.
    {"PythonANearerPackageComes",
     {{"shop/app/__init__.py", "LIMIT = 3\n"},
      {"shop/app/models.py", "def run():\n    return 1\n"},
      {"shop/jobs/tests/test_a.py", "from app.models import run\n\nrun()\n"}},
     {{"shop/jobs/app/__init__.py", "LIMIT = 3\n"},
      {"shop/jobs/app/models.py", "def run():\n    return 2\n"}}},
    {"PythonANearerPackageGoes",
     {{"shop/app/models.py", "def run():\n    return 1\n"},
      {"shop/jobs/app/__init__.py", "LIMIT = 3\n"},
      {"shop/jobs/tests/test_a.py", "from app.models import run\n\nrun()\n"}},
     {{"shop/jobs/app/__init__.py", ""}}},
    {"PythonTheNearerFolderBecomesAPackage",
     {{"shop/app/models.py", "def run():\n    return 1\n"},
      {"shop/jobs/app/models.py", "def run():\n    return 2\n"},
      {"shop/jobs/tests/test_a.py", "from app.models import run\n\nrun()\n"}},
     {{"shop/jobs/__init__.py", "LIMIT = 3\n"}}},
    {"PythonTheRootGetsAPackageOfThatName",
     {{"shop/app/models.py", "def run():\n    return 1\n"},
      {"shop/tests/test_a.py", "from app.models import run\n\nrun()\n"}},
     {{"app/__init__.py", "LIMIT = 3\n"}}},
    // The statement of a module that runs last gives the name (python_bound.hpp).
    {"PythonAStarMovesBelowTheDefinition",
     {{"pkg/__init__.py", "from .impl import *\n\n\ndef run():\n    return 1\n"},
      {"pkg/impl.py", "def run():\n    return 2\n"},
      {"use.py", "from pkg import run\n\nrun()\n"}},
     {{"pkg/__init__.py", "def run():\n    return 1\n\n\nfrom .impl import *\n"}}},
    {"PythonAFileBehindAStarTakesALibraryWhole",
     {{"pkg/__init__.py", "def run():\n    return 1\n\n\nfrom .sub import *\n"},
      {"pkg/sub/__init__.py", "from .impl import *\n"},
      {"pkg/sub/impl.py", "LIMIT = 3\n"},
      {"use.py", "from pkg import run\n\nrun()\n"}},
     {{"pkg/sub/impl.py", "from lib import *\n\nLIMIT = 3\n"}}},
    {"PythonAFileBehindAStarGoes",
     {{"pkg/__init__.py", "def run():\n    return 1\n\n\nfrom .sub import *\n"},
      {"pkg/sub/__init__.py", "from .impl import *\n"},
      {"pkg/sub/impl.py", "LIMIT = 3\n"},
      {"use.py", "from pkg import run\n\nrun()\n"}},
     {{"pkg/sub/impl.py", ""}}},
    {"PythonAStarMayNotRunAnyMore",
     {{"pkg/__init__.py", "from lib import *\n\nfrom .impl import *\n"},
      {"pkg/impl.py", "def run():\n    return 2\n"},
      {"use.py", "from pkg import run\n\nrun()\n"}},
     {{"pkg/__init__.py", "from lib import *\nif 1:\n    from .impl import *\n"}}},
    {"PythonAConftestImportsWhatEveryTestIsHanded",
     {{"shop/fixtures.py", "import pytest\n\n@pytest.fixture(autouse=True)\ndef clean(): ...\n"},
      {"tests/conftest.py", "import pytest\n"},
      {"tests/test_a.py", "def test_one(): ...\n"}},
     {{"tests/conftest.py", "from shop.fixtures import clean\n"}}},
    // A fixture that no import shows may be a plugin's, but for one that stands beside tests.
    {"PythonATestComesBesideAFixture",
     {{"plug.py", "import pytest\n\n@pytest.fixture\ndef store(): ...\n"},
      {"test_a.py", "def test_total(store): ...\n"}},
     {{"plug.py", "import pytest\n\n@pytest.fixture\ndef store(): ...\n\n"
                  "def test_two(): ...\n"}}},
    // A macro that writes an item into the block may hide any name of it.
    {"RustAMacroWritesAnItem",
     {{"src/lib.rs", "#[macro_use]\nmod m;\nmod a;\n"},
      {"src/m.rs", "macro_rules! def { () => { 1 } }\n"},
      {"src/a.rs", "fn step() {}\nfn go() {\n    def!();\n    step();\n}\n"}},
     {{"src/m.rs", "macro_rules! def { () => { fn step() {} } }\n"}}},
    // Whose macros are in scope in a file is the business of the `mod`s above it.
    {"RustAMacroUseGoes",
     {{"src/lib.rs", "macro_rules! own { () => {} }\n#[macro_use]\nmod m;\nmod a;\n"},
      {"src/m.rs", "macro_rules! twice { ($e:expr) => { $e + $e } }\n"},
      {"src/a.rs", "fn run() { twice!(1); }\n"}},
     {{"src/lib.rs", "macro_rules! own { () => {} }\nmod m;\nmod a;\n"}}},
    {"RustAMacroUseMoves",
     {{"src/lib.rs", "#[macro_use]\nmod m;\nmod a;\n"},
      {"src/m.rs", "macro_rules! twice { ($e:expr) => { $e + $e } }\n"},
      {"src/a.rs", "fn run() { twice!(1); }\n"}},
     {{"src/lib.rs", "mod a;\n#[macro_use]\nmod m;\n"}}},
    // Two package clauses in one directory: the import's name is no matter of which came first.
    {"GoAFileOfAnotherPackageComes",
     {{"go.mod", "module example.com/shapes\n"},
      {"geo/util.go", "package geo\nfunc Area() {}\n"},
      {"main.go", "package main\nimport \"example.com/shapes/geo\"\nfunc main() { geo.Area() }\n"}},
     {{"geo/index.go", "package draw\n"}}},
    {"GoAProgramComesBesideAPackage",
     {{"go.mod", "module example.com/shapes\n"},
      {"geo/util.go", "package geo\nfunc Area() {}\n"},
      {"main.go", "package main\nimport \"example.com/shapes/geo\"\nfunc main() { geo.Area() }\n"}},
     {{"geo/gen.go", "package main\nfunc main() {}\n"}}},
    // `super` is a file by its place: the path spells neither of its two names. Come
    // with nothing in it yet, it is where the item is waited for.
    {"RustAParentModuleComes",
     {{"src/face/args.rs", "use super::h;\n"}},
     {{"src/face.rs", "// to come\n"}},
     Save::Changes::waits},
    // A file whose text moves is not resolved again; who looks a member up through its class
    // is, for another reason. The import and the call are references before the base.
    {"PythonAClassMovesBetweenItsBaseAndItsUser",
     {{"base.py", "class Base:\n    def path(self): ...\n"},
      {"manager.py", "import os\nfrom base import Base\nROOT = os.getcwd()\n\n"
                     "class Manager(Base):\n    # A comment.\n    def own(self): ...\n"},
      {"help.py", "def h(): ...\n"},
      {"use.py", "from manager import Manager\nfrom help import h\n\n"
                 "def go(m: Manager):\n    m.path()\n    h()\n"}},
     {{"manager.py", "import os\nfrom base import Base\nROOT = os.getcwd()\n\n"
                     "class Manager(Base):\n    def own(self): ...\n"},
      {"help.py", "def k(): ...\n"}}},
    // What a Ruby class includes and what its singleton class does are rows of the same kind.
    {"RubyAnIncluderMovesBetweenAModuleAndItsUser",
     {{"signs.rb", "module Signs\n  def sign\n  end\nend\nmodule Finds\n  def find\n  end\nend\n"},
      {"case.rb", "require 'signs'\nputs Signs\nclass Case\n  # A comment.\n"
                  "  include Signs\n  extend Finds\nend\n"},
      {"help.rb", "HELP = 1\n"},
      {"box_case.rb", "class BoxCase < Case\n  def run\n    sign\n    HELP\n  end\nend\n"
                      "Case.find\n"}},
     {{"case.rb", "require 'signs'\nputs Signs\nclass Case\n"
                  "  include Signs\n  extend Finds\nend\n"},
      {"help.rb", "AID = 1\n"}}},
    // Two classes a base may be: whether the workspace has any is asked by the base's name,
    // the third reference of its file and the only one of its surface.
    {"RubyABaseNobodyCanPinIsAskedForByName",
     {{"one.rb", "module Gem\n  class Case\n    def one\n    end\n  end\nend\n"},
      {"two.rb", "module Gem\n  class Case\n    def two\n    end\n  end\nend\n"},
      {"shop.rb", "module Shop\n  LIMIT = 1\nend\n"},
      {"help.rb", "HELP = 1\n"},
      {"box_case.rb", "require 'one'\nputs HELP\nclass BoxCase < Gem::Case\n"
                      "  def run\n    Shop::LIMIT\n  end\nend\n"}},
     {{"help.rb", "AID = 1\n"}}},
    // An import inside a class is seen where it is written: its place moves with the text.
    {"PythonAnImportInAClassMoves",
     {{"base.py", "class Base:\n    def path(self): ...\n"},
      {"outer.py", "# A comment, longer than all that comes after it: what is written there\n"
                   "# now is in front of where the import was.\n"
                   "class Outer:\n    from base import Base\n    held: Base\n"},
      {"help.py", "def h(): ...\n"},
      {"use.py", "from outer import Outer\nfrom help import h\n\n"
                 "def go(o: Outer):\n    o.held.path()\n    h()\n"}},
     {{"outer.py", "class Outer:\n    from base import Base\n    held: Base\n"},
      {"help.py", "def k(): ...\n"}}},
    {"CATagIsNamedByATypedef",
     {{"node.h", "struct node { int n; };\n"}, {"use.c", "#include \"node.h\"\nint f(node *n);\n"}},
     {{"node.h", "typedef struct node { int n; } node;\n"}}},
    // What an import brings that names nothing is asked for by a class of the file.
    {"CSharpAUsingBringsAnotherBase",
     {{"X.cs", "namespace X {\npublic class Item {}\npublic class Base {\n    public void Hit() "
               "{}\n    public virtual void Step() {}\n}\n}\n"},
      {"Y.cs", "namespace Y {\npublic class Item {}\npublic class Base {\n    public void Hit() "
               "{}\n    public virtual void Step() {}\n}\n}\n"},
      {"Low.cs", "using M;\nclass Low : Mid {\n    void Go() { Hit(); }\n    public override void "
                 "Step() {}\n}\n"},
      {"Mid.cs", "using X;\nnamespace M {\npublic class Mid : Base {}\n}\n"}},
     {{"Mid.cs", "using Y;\nnamespace M {\npublic class Mid : Base {}\n}\n"}}},
    {"CSharpAUsingBringsAnotherType",
     {{"X.cs", "namespace X {\npublic class Item {}\npublic class Base {\n    public void Hit() "
               "{}\n    public virtual void Step() {}\n}\n}\n"},
      {"Y.cs", "namespace Y {\npublic class Item {}\npublic class Base {\n    public void Hit() "
               "{}\n    public virtual void Step() {}\n}\n}\n"},
      {"Low.cs", "using M;\nclass Low {\n    void Go(Mid m) { m.B.Hit(); m.Make().Hit(); }\n}\n"},
      {"Mid.cs", "using X;\nnamespace M {\npublic class Mid {\n    public Base B;\n    public Base "
                 "Make() { return B; }\n}\n}\n"}},
     {{"Mid.cs", "using Y;\nnamespace M {\npublic class Mid {\n    public Base B;\n    public Base "
                 "Make() { return B; }\n}\n}\n"}}},
    {"CSharpAUsingBringsAnotherParameter",
     {{"X.cs", "namespace X {\npublic class Item {}\npublic class Base {\n    public void Hit() "
               "{}\n    public virtual void Step() {}\n}\n}\n"},
      {"Y.cs", "namespace Y {\npublic class Item {}\npublic class Base {\n    public void Hit() "
               "{}\n    public virtual void Step() {}\n}\n}\n"},
      {"Low.cs", "using M;\nusing X;\nclass Low : IMid {\n    public void Put(Item i) {}\n}\n"},
      {"Mid.cs", "using X;\nnamespace M {\npublic interface IMid { void Put(Item i); }\n}\n"}},
     {{"Mid.cs", "using Y;\nnamespace M {\npublic interface IMid { void Put(Item i); }\n}\n"}}},
    {"KotlinAStarImportBringsAnotherBase",
     {{"x/Base.kt",
       "package x\n\nopen class Base {\n    fun hit() {}\n    open fun step() {}\n}\n"},
      {"y/Base.kt",
       "package y\n\nopen class Base {\n    fun hit() {}\n    open fun step() {}\n}\n"},
      {"l/Low.kt", "package l\n\nimport m.Mid\n\nclass Low : Mid() {\n    fun go() { hit() }\n    "
                   "override fun step() {}\n}\n"},
      {"m/Mid.kt", "package m\n\nimport x.*\n\nopen class Mid : Base()\n"}},
     {{"m/Mid.kt", "package m\n\nimport y.*\n\nopen class Mid : Base()\n"}}},
    {"GoADotImportBringsAnotherType",
     {{"go.mod", "module m\n"},
      {"x/base.go", "package x\n\ntype Item struct{}\n\nfunc (i Item) Hit() {}\n"},
      {"y/base.go", "package y\n\ntype Item struct{}\n\nfunc (i Item) Hit() {}\n"},
      {"low/low.go", "package low\n\nimport \"m/mid\"\n\nfunc Go(m mid.Mid) { m.Make().Hit() }\n"},
      {"mid/mid.go", "package mid\n\nimport . \"m/x\"\n\ntype Mid struct{}\n\nfunc (m Mid) Make() "
                     "Item { return Item{} }\n"}},
     {{"mid/mid.go", "package mid\n\nimport . \"m/y\"\n\ntype Mid struct{}\n\nfunc (m Mid) Make() "
                     "Item { return Item{} }\n"}}},
    {"GoAnImportOfAnotherPackageOfTheName",
     {{"go.mod", "module m\n"},
      {"x/store/s.go", "package store\n\ntype Item struct{}\n\nfunc (i Item) Hit() {}\n"},
      {"y/store/s.go", "package store\n\ntype Item struct{}\n\nfunc (i Item) Hit() {}\n"},
      {"low/low.go", "package low\n\nimport \"m/mid\"\n\nfunc Go(m mid.Mid) { m.Make().Hit() }\n"},
      {"mid/mid.go", "package mid\n\nimport \"m/x/store\"\n\ntype Mid struct{}\n\nfunc (m Mid) "
                     "Make() store.Item { return store.Item{} }\n"}},
     {{"mid/mid.go", "package mid\n\nimport \"m/y/store\"\n\ntype Mid struct{}\n\nfunc (m Mid) "
                     "Make() store.Item { return store.Item{} }\n"}}},
    {"GoAnImportComes",
     {{"go.mod", "module m\n"},
      {"x/store/s.go", "package store\n\ntype Item struct{}\n\nfunc (i Item) Hit() {}\n"},
      {"y/store/s.go", "package store\n\ntype Item struct{}\n\nfunc (i Item) Hit() {}\n"},
      {"low/low.go", "package low\n\nimport \"m/mid\"\n\nfunc Go(m mid.Mid) { m.Make().Hit() }\n"},
      {"mid/mid.go", "package mid\n\ntype Mid struct{}\n\nfunc (m Mid) Make() store.Item { return "
                     "store.Item{} }\n"}},
     {{"mid/mid.go", "package mid\n\nimport \"m/x/store\"\n\ntype Mid struct{}\n\nfunc (m Mid) "
                     "Make() store.Item { return store.Item{} }\n"}}},
    {"RubyARequireBringsAnotherBase",
     {{"x.rb", "class Base\n  def hit; end\nend\n"},
      {"y.rb", "class Base\n  def hit; end\nend\n"},
      {"low.rb", "require_relative 'mid'\nclass Low < Mid\n  def go; hit; end\nend\n"},
      {"mid.rb", "require_relative 'x'\nclass Mid < Base\nend\n"}},
     {{"mid.rb", "require_relative 'y'\nclass Mid < Base\nend\n"}}},
    // What a definition's type or base is called is looked up where the definition stands.
    {"TypeScriptAReturnTypeIsImportedFromElsewhere",
     {{"x.ts", "export class Item {\n  hit() {}\n}\n"},
      {"y.ts", "export class Item {\n  hit() {}\n}\n"},
      {"low.ts", "import { make } from './mid';\nmake().hit();\n"},
      {"mid.ts", "import { Item } from './x';\nexport function make(): Item {\n  return new "
                 "Item();\n}\n"}},
     {{"mid.ts", "import { Item } from './y';\nexport function make(): Item {\n  return new "
                 "Item();\n}\n"}}},
    {"TypeScriptAFieldsTypeIsImportedFromElsewhere",
     {{"x.ts", "export class Item {\n  hit() {}\n}\n"},
      {"y.ts", "export class Item {\n  hit() {}\n}\n"},
      {"low.ts", "import { Mid } from './mid';\nfunction go(m: Mid) {\n  m.held.hit();\n}\n"},
      {"mid.ts", "import { Item } from './x';\nexport class Mid {\n  held: Item;\n}\n"}},
     {{"mid.ts", "import { Item } from './y';\nexport class Mid {\n  held: Item;\n}\n"}}},
    {"TypeScriptABaseIsImportedFromElsewhere",
     {{"x.ts", "export class Base {\n  hit() {}\n}\n"},
      {"y.ts", "export class Base {\n  hit() {}\n}\n"},
      {"low.ts", "import { Mid } from './mid';\nnew Mid().hit();\n"},
      {"mid.ts", "import { Base } from './x';\nexport class Mid extends Base {}\n"}},
     {{"mid.ts", "import { Base } from './y';\nexport class Mid extends Base {}\n"}}},
    {"TypeScriptABaseIsOfAnotherModule",
     {{"x.ts", "export class Base {\n  hit() {}\n}\n"},
      {"y.ts", "export class Base {\n  hit() {}\n}\n"},
      {"low.ts", "import { Mid } from './mid';\nnew Mid().hit();\n"},
      {"mid.ts", "import * as from from './x';\nexport class Mid extends from.Base {}\n"}},
     {{"mid.ts", "import * as from from './y';\nexport class Mid extends from.Base {}\n"}}},
    {"TypeScriptWhatItExportsIsImportedFromElsewhere",
     {{"x.ts", "export function hit() {}\n"},
      {"y.ts", "export function hit() {}\n"},
      {"low.ts", "import { run } from './mid';\nrun();\n"},
      {"mid.ts", "import { hit } from './x';\nexport { hit as run };\n"}},
     {{"mid.ts", "import { hit } from './y';\nexport { hit as run };\n"}}},
    {"TypeScriptTheTypeIsImportedAtLast",
     {{"x.ts", "export class Item {\n  hit() {}\n}\n"},
      {"low.ts", "import { make } from './mid';\nmake().hit();\n"},
      {"mid.ts", "export function make(): Item {\n  return undefined;\n}\n"}},
     {{"mid.ts", "import { Item } from './x';\nexport function make(): Item {\n  return "
                 "undefined;\n}\n"}}},
    // What a module names goes before its `export *`, which are read once it names it no more.
    {"TypeScriptAModuleNamesItNoMore",
     {{"a.ts", "export function hit() {}\n"},
      {"b.ts", "export function hit() {}\n"},
      {"low.ts", "import { hit } from './mid';\nhit();\n"},
      {"mid.ts", "export { hit } from './a';\nexport * from './b';\n"}},
     {{"mid.ts", "export * from './b';\n"}}},
    {"TypeScriptTheFileOfWhatAModuleNamesComes",
     {{"b.ts", "export function hit() {}\n"},
      {"low.ts", "import { hit } from './mid';\nhit();\n"},
      {"mid.ts", "export { hit } from './a';\nexport * from './b';\n"}},
     {{"a.ts", "export function hit() {}\n"}}},
    // `all.deep.hit()`: the file of `deep` is two away, and low.ts names neither.
    {"TypeScriptTheFileOfAModuleOfAModuleIsRenamed",
     {{"x.ts", kDeep},
      {"top.ts", "export * as deep from './x';\n"},
      {"mid.ts", "export * from './top';\n"},
      {"low.ts", kOfDeep}},
     {{"x.ts", ""}, {"y.ts", kDeep}, {"top.ts", "export * as deep from './y';\n"}}},
    {"TypeScriptTheFileOfAModuleOfAModuleIsRenamedAlone",
     {{"x.ts", kDeep},
      {"top.ts", "import * as deep from './x';\nexport { deep };\n"},
      {"mid.ts", "export * from './top';\n"},
      {"low.ts", kOfDeep}},
     {{"x.ts", ""}, {"y.ts", kDeep}}},
    {"TypeScriptTheFileOfAModuleOfAModuleComes",
     {{"y.ts", kDeep},
      {"top.ts", "export * as deep from './x';\n"},
      {"mid.ts", "export * from './top';\n"},
      {"low.ts", kOfDeep}},
     {{"x.ts", kDeep}}},
    {"TypeScriptAModuleOfAModuleIsAnother",
     {{"x.ts", kDeep},
      {"y.ts", kDeep},
      {"top.ts", "export * as deep from './x';\n"},
      {"mid.ts", "export * from './top';\n"},
      {"low.ts", kOfDeep}},
     {{"top.ts", "export * as deep from './y';\n"}}},
    // A method written out of its class, in a file that includes nothing.
    {"CppASourceIncludesTheBaseNoMore",
     {{"x.hpp", "struct Base { void hit(); };\n"},
      {"low.cpp", "void Mid::go() { hit(); }\n"},
      {"mid.cpp", "#include \"x.hpp\"\nstruct Mid : Base { void go(); };\n"}},
     {{"mid.cpp", "struct Mid : Base { void go(); };\n"}}},
    // Whose method it is, the imports of the file that it is written in say, or its package.
    {"CppAMethodsFileIncludesAnotherClass",
     {{"a/x.hpp", kMid + "// a\n"},
      {"b/x.hpp", kMid + "// b\n"},
      {"low.cpp", "#include \"a/x.hpp\"\nvoid go(m::Mid& x) { x.hit(); }\n"},
      {"mid.cpp", "#include \"a/x.hpp\"\nvoid m::Mid::hit() {}\n"}},
     {{"mid.cpp", "#include \"b/x.hpp\"\nvoid m::Mid::hit() {}\n"}}},
    {"CppAHeaderOnTheWayIncludesAnotherClass",
     {{"a/x.hpp", kMid + "// a\n"},
      {"b/x.hpp", kMid + "// b\n"},
      {"way.hpp", "#include \"a/x.hpp\"\n"},
      {"low.cpp", "#include \"a/x.hpp\"\nvoid go(m::Mid& x) { x.hit(); }\n"},
      {"mid.cpp", "#include \"way.hpp\"\nvoid m::Mid::hit() {}\n"}},
     {{"way.hpp", "#include \"b/x.hpp\"\n"}}},
    {"SwiftAnExtensionImportsAnotherModule",
     {{"Package.swift", "import PackageDescription\nlet package = Package(name: \"x\", targets: ["
                        ".target(name: \"A\"), .target(name: \"B\"), .target(name: \"C\"), "
                        ".target(name: \"D\")])\n"},
      {"Sources/A/Mid.swift", "public struct Mid { }\n"},
      {"Sources/B/Mid.swift", "public struct Mid { }\n"},
      {"Sources/C/Low.swift", "import A\nimport D\nfunc go(x: Mid) { x.hit() }\n"},
      {"Sources/D/Hit.swift", "import A\nextension Mid { public func hit() {} }\n"}},
     {{"Sources/D/Hit.swift", "import B\nextension Mid { public func hit() {} }\n"}}},
    {"GoAMethodsFileIsOfAnotherPackage",
     {{"go.mod", "module x\n"},
      {"low.go", "package x\n\nfunc run(m *Mid) { m.Hit() }\n"},
      {"mid.go", "package x\n\ntype Mid struct{ Lib }\n"},
      {"mid_test.go", "package x\n\nfunc (m *Mid) Hit() {}\n"}},
     {{"mid_test.go", "package x_test\n\nfunc (m *Mid) Hit() {}\n"}}},
    // Nobody outside a block sees what is in it.
    {"AClassGoesIntoABlock",
     {{"till.js", "new Total();\n"}, {"total.js", "class Total {}\n"}},
     {{"total.js", "{\n  class Total {}\n}\n"}}},
    {"AConstantGoesIntoABlock",
     {{"till.js", "total();\n"}, {"total.js", "const total = () => 1;\n"}},
     {{"total.js", "{\n  const total = () => 1;\n}\n"}}},
    {"ABraceIsMissing",
     {{"till.ts", "total();\n"},
      {"total.ts", "function total() {\n  return db.saves();\n}\nconst till = { total };\n"}},
     {{"total.ts", "function total() {\n  return db.saves();\nconst till = { total };\n"}}},
    // What is included, or said to be used, is so for what is below it.
    {"CppAnIncludeGoesBelowTheClass",
     {{"x.hpp", "struct Base { void hit(); };\n"},
      {"low.cpp", "void Mid::go() { hit(); }\n"},
      {"mid.cpp", "#include \"x.hpp\"\nstruct Mid : Base { void go(); };\n"}},
     {{"mid.cpp", "struct Mid : Base { void go(); };\n#include \"x.hpp\"\n"}}},
    {"CppASourceUsesAnotherNamespace",
     {{"x.hpp", "namespace x { struct Base { void hit(); }; }\n"
                "namespace y { struct Base { void hit(); }; }\n"},
      {"low.cpp", "void Mid::go() { hit(); }\n"},
      {"mid.cpp", "#include \"x.hpp\"\nusing namespace x;\n"
                  "struct Mid : Base { void go(); };\n"}},
     {{"mid.cpp", "#include \"x.hpp\"\nusing namespace y;\n"
                  "struct Mid : Base { void go(); };\n"}}},
    {"CSharpAUsingMovesToTheNamespaceOfItsClass",
     {{"X.cs", "namespace X {\npublic class Base { public void Hit() {} }\n}\n"},
      {"Low.cs", "using M;\nclass Low : Mid {\n    void Go() { Hit(); }\n}\n"},
      {"Mid.cs", "namespace N {\nusing X;\n}\nnamespace M {\n"
                 "public class Mid : Base {}\n}\n"}},
     {{"Mid.cs", "namespace N {\n}\nnamespace M {\nusing X;\n"
                 "public class Mid : Base {}\n}\n"}}},
};

INSTANTIATE_TEST_SUITE_P(Saves, Invalidation, testing::ValuesIn(kSaves),
                         [](const auto& save) { return save.param.name; });

// Whoever uses what is below the edit keeps its answers, and has them at other rows: of a file
// written twice before anybody asks, and of two files.
TEST(MovedRows, AreFollowedThroughEverySaveOfABatch) {
    const std::string pair = "export function hit() {}\nexport function run() {}\n";
    const auto above = [&](int more) {
        std::string out;
        for (int i = 0; i < more; ++i) {
            out += "function above" + std::to_string(i) + "() {}\n";
        }
        return out + pair;
    };
    for (const auto start : {test::Start::extracted, test::Start::restored}) {
        test::Project files{{"a.ts", above(1)},
                            {"b.ts", pair},
                            {"use.ts",
                             "import { hit, run } from './a';\nimport * as b from './b';\n"
                             "hit();\nrun();\nb.hit();\nb.run();\n"}};
        test::ExtractedFiles extracted;
        auto graph = std::make_unique<graph::CodeGraph>(parse::LanguageRegistry::builtin());
        test::load(*graph, files, extracted);
        std::set<std::string> unlabelled;
        if (start == test::Start::restored) {
            graph = test::restored(*graph, files, extracted);
            unlabelled = {"a.ts", "b.ts", "use.ts"};
        }
        const std::vector<std::pair<std::string, int>> saves{
            {"a.ts", 3}, {"b.ts", 2}, {"a.ts", 0}, {"a.ts", 2}, {"b.ts", 1}};
        for (const auto& [path, more] : saves) {
            files[path] = above(more);
            test::feed(*graph, path, files[path], extracted);
        }
        for (const auto file : graph->settle()) {
            const std::string path(graph->resolver().path(file));
            EXPECT_NE(path, "use.ts") << "it is resolved anew, and nothing of it is moved";
            unlabelled.erase(path);
        }
        EXPECT_EQ(test::differs(*graph, files, unlabelled, extracted), "");
    }
}

} // namespace
