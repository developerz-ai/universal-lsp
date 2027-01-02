// What a file asks for and no reference in it spells: the member that a type leads to
// (`App['scene']`, the `then` of what is awaited, the constructor that says what a callback is
// given), the name that an import of another file binds. A save that changes it changes the file's
// answers. In a debug build a rule that does not note such a name throws (resolve/table_reads.hpp).
#include "one_save.hpp"

#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <vector>

namespace {

using namespace ulsp::analysis;

const std::string kItem = "export class Item { hit() {} }\n";
const std::string kLowTs = "import { Mid } from './mid';\n"
                           "export function go(m: Mid) { m.make().hit(); }\n";
const std::string kMidTs = "export class Mid { make(): store.Item { throw 0; } }\n";

const std::string kGoItem = "\n\ntype Item struct{}\n\nfunc (i Item) Hit() {}\n";
const std::string kGoLow = "package low\n\nimport \"m/mid\"\n\n"
                           "func Go(m mid.Mid) { m.Make().Hit() }\n";
const std::string kGoMid = "\ntype Mid struct{}\n\n"
                           "func (m Mid) Make() store.Item { return store.Item{} }\n";

const std::string kTwice = "int twice(int x) { return x * 2; }\n";
const std::string kCallsTwice = "#include \"util.h\"\nint main(void) { return twice(2); }\n";

/// Go: `mid` imports what `before` and then what `after` says.
test::Save go(std::string name, const std::string& before, const std::string& after) {
    return {std::move(name),
            {{"go.mod", "module m\n"},
             {"x/x.go", "package x" + kGoItem},
             {"y/y.go", "package y" + kGoItem},
             {"low/low.go", kGoLow},
             {"mid/mid.go", "package mid\n\n" + before + kGoMid}},
            {{"mid/mid.go", "package mid\n\n" + after + kGoMid}}};
}

test::Save typescript(std::string name, const std::string& before, const std::string& after) {
    return {std::move(name),
            {{"x.ts", kItem}, {"y.ts", kItem}, {"low.ts", kLowTs}, {"mid.ts", before + kMidTs}},
            {{"mid.ts", after + kMidTs}}};
}

/// `use` of what `app.ts` has: `before`, and then `after`.
test::Save member(std::string name, const std::string& use, const std::string& before,
                  const std::string& after) {
    const std::string imports = "import { One, Two } from './one';\n";
    return {std::move(name),
            {{"one.ts", "export class One { run() {} }\nexport class Two { run() {} }\n"},
             {"app.ts", imports + before},
             {"use.ts", "import { App } from './app';\n" + use}},
            {{"app.ts", imports + after}}};
}

const std::string kPartOne = "partial class Till {\n  void Go() { Open(1); this.Open(1); }\n}\n";
const std::string kPartTwo = " {\n  public void Open(int n) {}\n}\n";
const std::string kSwiftLow = "class Low: Use {\n  func kit(_ n: Int) {}\n"
                              "  func go() { self.kit(1) }\n}\n";
const std::string kSwiftUse = "class Use { func kit(_ s: String) {} }\n";
const std::string kJavaTill = "class Till extends Gone implements Mix { void go() { shut(); } }\n";
const std::string kKotlinUse =
    "class Kit { fun read() = 1 }\nclass Kot { fun read() = 1 }\nclass Use {\n"
    "  fun kit(a: Int): Kit = Kit()\n  fun kit(a: String): Kit = Kit()\n"
    "  fun bare() { val k = kit(); k.read() }\n}\n";
const std::string kOnes = "export class One { run() {} }\nexport class Two { run() {} }\n";
const std::string kLazy = "export class Row { grade() {} }\n";
const std::string kAwaits =
    "import { Lazy } from './rows';\n"
    "export async function run(p: Lazy) { const r = await p; r.grade(); }\n";
const std::string kLazyRow = kLazy + "export class Lazy extends Row { }\n";
const std::string kLazyThen =
    kLazy + "export class Lazy extends Row { then(f: (n: number) => void) { f(1); } }\n";

const std::string kCSharp = "public interface IStore { void Put(); }\n"
                            "public class Cache { public void Put() {} }\n";
const std::string kCSharpUse = "class Shop(IStore store) : Base { void Own() { store.Put(); } }\n";

const std::string kCSharpShop = "namespace Shop {\n  using Bank;\n"
                                "  public class Till { public Repo Get() { return null; } }\n";
const std::string kCSharpRoot = "namespace Core;\npublic class Root { public void Run() {} }\n";
const std::string kCSharpBase = "namespace Lib;\npublic class Base : Core.Root {}\n";
const std::string kCSharpOther = "namespace App.Lib;\npublic class Base {}\n";

/// A call that leads through `class Till : Lib.Base`, in a third file.
test::Save lib_base(std::string name, const std::string& before, const std::string& after) {
    return {std::move(name),
            {{"Root.cs", kCSharpRoot},
             {"Base.cs", kCSharpBase},
             {"Lib.cs", before},
             {"Till.cs", "namespace App;\npublic class Till : Lib.Base {}\n"},
             {"Use.cs", "namespace App;\nclass Use { void Go(Till t) { t.Run(); } }\n"}},
            {{"Lib.cs", after}}};
}

/// A class with a method that another file has too, in what extends one of its name.
const std::string kSwiftClass = "class Circle {\n"
                                "    func scale() -> Int { return 1 }\n"
                                "    func area() -> Int { return scale() }\n"
                                "}\n";
const std::string kSwiftExtends = "extension Circle {\n"
                                  "    func scale(by: Int = 1) -> Int { return by }\n"
                                  "}\n";

const std::string kOnSocket = "on! {\n    struct Socket;\n}\n";
const std::string kSends = "impl Socket { pub fn send(&self) {} }\n";
const std::string kOffHelper = "off! {\n    fn helper() {}\n}\n";

const std::string kPython = "class Store:\n    def run(self): ...\n\n"
                            "class Other:\n    def run(self): ...\n\n"
                            "class Odd:\n    def run(self): ...\n";
const std::string kPythonLow = "from store import Odd\n\nclass Low(Odd): ...\n\n"
                               "def go():\n    low = Low()\n    low.run()\n";
const std::string kNode = "class Other:\n    def run(self): ...\n\n"
                          "class Node:\n    def run(self): ...\n";
const std::string kLeaf = "\nclass Leaf(Node):\n    def run(self): ...\n";
const std::string kWith = "from node import Leaf\n\n"
                          "def go():\n    with Leaf() as leaf:\n        leaf.run()\n";
const std::string kTop = "class Other:\n    def run(self): ...\n\n"
                         "class Top:\n    def run(self): ...\n\n    def me(self):\n";

const std::string kPhp = "<?php\nnamespace App;\n";
const std::string kPhpUser = "class User extends Base { function posts() { return 1; } }\n";
const std::string kPhpRead = kPhp + "function go(User $user) { return $user->posts; }\n";
const std::string kPhpArea = "function area(): Shape { return new Shape(); }\n";
const std::string kPhpModel = "Illuminate\\Database\\Eloquent\\Model";

const std::vector<test::Save> kSaves{
    // `store` of `store.Item` is what the import of that file says.
    go("GoAnImportUnderANameLeadsElsewhere", "import store \"m/x\"\n", "import store \"m/y\"\n"),
    go("GoAnImportUnderANameGoes", "import store \"m/x\"\n", ""),
    typescript("TypeScriptANamespaceLeadsElsewhere", "import * as store from './x';\n",
               "import * as store from './y';\n"),
    typescript("TypeScriptANamespaceGoes", "import * as store from './x';\n", ""),
    typescript("TypeScriptANamespaceOfALibraryIsOurs", "import * as store from 'store';\n",
               "import * as store from './x';\n"),
    typescript("TypeScriptAnImportByRequireLeadsElsewhere", "import store = require('./x');\n",
               "import store = require('./y');\n"),
    member("TypeScriptAMemberThatATypeNames", "export function f(s: App['held']) { s.run(); }\n",
           "export class App { held: One; }\n", "export class App { held: Two; }\n"),
    member("TypeScriptAMemberThatATypeNamesGoes",
           "export function f(s: App['held']) { s.run(); }\n", "export class App { held: One; }\n",
           "export class App { }\n"),
    member("TypeScriptAMemberThatIsGivenAFunction",
           "export function f(app: App) { app.done = (o) => { o.run(); }; }\n",
           "export class App { done?: (o: One) => void; }\n",
           "export class App { done?: (o: Two) => void; }\n"),
    member("TypeScriptAConstructorSaysWhatACallbackIsGiven",
           "export function f() { new App((o) => o.run()); }\n",
           "export class App { constructor(boot: (o: One) => void) {} }\n",
           "export class App { constructor(boot: (o: Two) => void) {} }\n"),
    member("TypeScriptAConstructorComes", "export function f() { new App((o) => o.run()); }\n",
           "export class App { }\n",
           "export class App { constructor(boot: (o: Two) => void) {} }\n"),
    {"TypeScriptAMethodBehindTheOneThatIsCalled",
     {{"a.ts", kOnes + "export class A { me() { return new One(); } }\n"},
      {"m.ts", "import { A } from './a';\n"
               "export class M extends A { up() { return this.me(); } }\n"},
      {"use.ts", "import { M } from './m';\nexport function go() { new M().up().run(); }\n"}},
     {{"a.ts", kOnes + "export class A { me() { return new Two(); } }\n"}}},
    {"TypeScriptThePromiseOfAMethodInAThirdFile",
     {{"rows.ts", kLazy + "export class Sow { grade() {} }\n"
                          "export interface Shelf { next(): Promise<Row> }\n"},
      {"made.ts", "import { type Shelf } from './rows';\n"
                  "export async function made(s: Shelf) { return s.next(); }\n"},
      {"use.ts", "import { made } from './made';\n"
                 "export async function run() { (await made(null!)).grade(); }\n"}},
     {{"rows.ts", kLazy + "export class Sow { grade() {} }\n"
                          "export interface Shelf { next(): Promise<Sow> }\n"}}},
    {"TypeScriptWhatIsAwaitedGetsAThen",
     {{"rows.ts", kLazyRow}, {"use.ts", kAwaits}},
     {{"rows.ts", kLazyThen}}},
    {"TypeScriptWhatIsAwaitedLosesItsThen",
     {{"rows.ts", kLazyThen}, {"use.ts", kAwaits}},
     {{"rows.ts", kLazyRow}}},
    {"TypeScriptAConstructorSaysWhatALiteralOverrides",
     {{"a.ts", "export interface Clock { tick(n: number): number }\n"
               "export interface Drum { tick(n: number): number }\n"
               "export class Hub { constructor(c: Clock) {} }\n"},
      {"use.ts", "import { Hub } from './a';\nnew Hub({ tick: (n) => n });\n"}},
     {{"a.ts", "export interface Clock { tick(n: number): number }\n"
               "export interface Drum { tick(n: number): number }\n"
               "export class Hub { constructor(c: Drum) {} }\n"}}},
    // A parameter of the header is the field of its name that a base has.
    // A function that nothing declares is a header's that is not here, while there is such a one:
    // `<stdio.h>` in util.h went, and who includes that stayed in doubt.
    {"CTheOnlyHeaderThatIsNotHereGoes",
     {{"util.h", "#include <stdio.h>\n"}, {"twice.c", kTwice}, {"main.c", kCallsTwice}},
     {{"util.h", "// none\n"}}},
    {"CAHeaderThatIsNotHereComes",
     {{"util.h", "// none\n"}, {"twice.c", kTwice}, {"main.c", kCallsTwice}},
     {{"util.h", "#include <stdio.h>\n"}}},
    {"CTheHeaderThatIsNotHereIsOfAnotherFile",
     {{"util.h", "#include \"lib/other.h\"\n"}, {"lib/twice.c", kTwice}, {"main.c", kCallsTwice}},
     {{"util.h", "#include \"lib/twice.h\"\n"}}},
    {"CSharpTheBaseGetsAFieldOfAParametersName",
     {{"Lib.cs", kCSharp + "public class Base { }\n"}, {"App.cs", kCSharpUse}},
     {{"Lib.cs", kCSharp + "public class Base { public Cache store; }\n"}}},
    {"CSharpTheBaseLosesAFieldOfAParametersName",
     {{"Lib.cs", kCSharp + "public class Base { public Cache store; }\n"}, {"App.cs", kCSharpUse}},
     {{"Lib.cs", kCSharp + "public class Base { }\n"}}},
    // What a class is built on is looked for in each namespace around it, the nearest first.
    lib_base("CSharpABaseOfANearerNamespaceComes", "class Other {}\n", kCSharpOther),
    lib_base("CSharpABaseOfANearerNamespaceGoes", kCSharpOther, "class Other {}\n"),
    // What the class calls may be the extension's, where that is of this class and no other.
    {"SwiftAnotherClassThatTheExtensionMayBeOfComes",
     {{"A.swift", kSwiftClass}, {"B.swift", kSwiftExtends}, {"C.swift", "let c = 1\n"}},
     {{"C.swift", "class Circle {}\n"}}},
    {"SwiftAnotherClassThatTheExtensionMayBeOfGoes",
     {{"A.swift", kSwiftClass}, {"B.swift", kSwiftExtends}, {"C.swift", "class Circle {}\n"}},
     {{"C.swift", "let c = 1\n"}}},
    // Of two modules that have the class, the imports of the extension's file say which.
    {"SwiftTheFileOfTheExtensionImportsTheOtherModule",
     {{"Sources/Shapes/A.swift", "public " + kSwiftClass},
      {"Sources/Geometry/B.swift", "public class Circle {}\n"},
      {"Sources/App/C.swift", "import Shapes\n" + kSwiftExtends}},
     {{"Sources/App/C.swift", "import Geometry\n" + kSwiftExtends}}},
    {"PythonWhatAClassMakesIsSaidByItsBase",
     {{"store.py", kPython + "\n    def __new__(cls) -> Other: ...\n"}, {"use.py", kPythonLow}},
     {{"store.py", kPython + "\n    def __new__(cls) -> Store: ...\n"}}},
    {"PythonAClassMakesAnother",
     {{"store.py", kPython}, {"use.py", kPythonLow}},
     {{"store.py", kPython + "\n    def __new__(cls) -> Store: ...\n"}}},
    {"PythonAContextGivesAnother",
     {{"node.py", kNode + "\n    def __enter__(self):\n        return self\n" + kLeaf},
      {"use.py", kWith}},
     {{"node.py", kNode + "\n    def __enter__(self):\n        return Other()\n" + kLeaf}}},
    {"PythonAContextComes",
     {{"node.py", kNode + kLeaf}, {"use.py", kWith}},
     {{"node.py", kNode + "\n    def __enter__(self):\n        return self\n" + kLeaf}}},
    {"PythonAMethodBehindTheOneThatIsCalled",
     {{"top.py", kTop + "        return self\n"},
      {"mid.py", "from top import Top\n\nclass Mid(Top):\n    def up(self):\n"
                 "        return self.me()\n"},
      {"low.py", "from mid import Mid\n\nclass Low(Mid):\n    def run(self): ...\n\n"
                 "def go():\n    Low().up().run()\n"}},
     {{"top.py", kTop + "        return Other()\n"}}},
    {"CsharpAPartIsNoneAnyMore",
     {{"a.cs", kPartOne}, {"b.cs", "partial class Till" + kPartTwo}},
     {{"b.cs", "class Till" + kPartTwo}}},
    {"CsharpAPartIsOfAnotherClass",
     {{"a.cs", kPartOne}, {"b.cs", "partial class Till" + kPartTwo}},
     {{"b.cs", "partial class Till<T>" + kPartTwo}}},
    {"CsharpAClassBecomesAPart",
     {{"a.cs", kPartOne}, {"b.cs", "class Till" + kPartTwo}},
     {{"b.cs", "partial class Till" + kPartTwo}}},
    {"SwiftALikelyBaseHasTheMethodToo",
     {{"low.swift", kSwiftLow}, {"use.swift", "class Use {}\n"}},
     {{"use.swift", kSwiftUse}}},
    {"SwiftALikelyBaseComes",
     {{"low.swift", kSwiftLow}, {"use.swift", "class Other {}\n"}},
     {{"use.swift", kSwiftUse}}},
    // As many as before need an argument, and another one of them.
    {"SwiftTheDefaultIsOfAnotherParameter",
     {{"Package.swift", "let package = Package(name: \"Shop\")\n"},
      {"Sources/Shop/low.swift", "class Low: Use {\n  func kit(b: String) {}\n"
                                 "  func go() { self.kit(b: 1) }\n}\n"},
      {"Sources/Shop/use.swift", "class Use { func kit(a: Int = 0, b: Int) {} }\n"}},
     {{"Sources/Shop/use.swift", "class Use { func kit(a: Int, b: Int = 0) {} }\n"}}},
    {"JavaABaseComes",
     {{"Till.java", kJavaTill}, {"Mix.java", "interface Mix { default void shut() {} }\n"}},
     {{"Gone.java", "class Gone { void shut() {} }\n"}}},
    {"JavaASecondInterfaceOfTheNameComes",
     {{"m/p/Till.java", "package p;\nclass Till implements Gone, Mix { void go() { shut(); } }\n"},
      {"m/p/Mix.java", "package p;\ninterface Mix { default void shut() {} }\n"},
      {"a/p/Gone.java", "package p;\ninterface Gone { }\n"}},
     {{"b/p/Gone.java", "package p;\ninterface Gone extends Mix { default void shut() {} }\n"}}},
    {"JavaTheLaterInterfaceGetsTheMethodToo",
     {{"p/Till.java", "package p;\nclass Till implements Mix, Near { void go() { shut(); } }\n"},
      {"p/Mix.java", "package p;\ninterface Mix { default void shut() {} }\n"},
      {"p/Near.java", "package p;\ninterface Near extends Mix { }\n"}},
     {{"p/Near.java", "package p;\ninterface Near extends Mix { default void shut() {} }\n"}}},
    {"JavaTheLaterInterfaceIsBuiltOnTheOtherNoMore",
     {{"p/Till.java", "package p;\nclass Till implements Mix, Near { void go() { shut(); } }\n"},
      {"p/Mix.java", "package p;\ninterface Mix { default void shut() {} }\n"},
      {"p/Near.java", "package p;\ninterface Near extends Mix { default void shut() {} }\n"}},
     {{"p/Near.java", "package p;\ninterface Near { default void shut() {} }\n"}}},
    // `using Bank;` holds in the block of the namespace that it is written in, and in no other.
    {"CSharpAUsingMovesToAnotherBlockOfItsNamespace",
     {{"Bank.cs", "namespace Bank;\npublic class Repo { public void Load() {} }\n"},
      {"Shop.cs", kCSharpShop + "}\nnamespace Shop {\n  class Other {}\n}\n"},
      {"Use.cs", "namespace App;\nclass Use { void Go(Shop.Till t) { t.Get().Load(); } }\n"}},
     {{"Shop.cs", "namespace Shop {\n  public class Till { public Repo Get() { return null; } }\n"
                  "}\nnamespace Shop {\n  using Bank;\n  class Other {}\n}\n"}}},
    // A package.json may name any file for its directory, and the import spells none of it.
    {"JavaScriptTheFileThatAPackageNamesComes",
     {{"use.js", "const { now } = require('./cfg');\nfunction run() { now(); }\n"},
      {"cfg/package.json", R"({"main": "./lib/settings.js"})"},
      {"cfg/index.js", "function now() {}\nmodule.exports = { now };\n"}},
     {{"cfg/lib/settings.js", "function now() {}\nmodule.exports = { now };\n"}}},
    // `real` is the file beside it until there is one at the root. `a.lua` requires neither anew,
    // and the new one says nothing that it asked for: no `M`, and no name that it returns.
    {"LuaAnotherFileAddsToAnotherTable",
     {{"p/a.lua",
       "local M = require('q.real')\nrequire('q.b')\nlocal function run() M.open() end\n"},
      {"q/b.lua", "local M = require('real')\nfunction M.open() end\n"},
      {"q/real.lua", "local M = {}\nreturn M\n"}},
     {{"real.lua", "return {}\n"}}},
    {"LuaTheModulePutsItIntoTheTable",
     {{"main.lua", "local Kit = require('kit')\nlocal function run() Kit.open() end\n"},
      {"kit.lua", "local Kit = {}\nlocal function open() end\nreturn Kit\n"}},
     {{"kit.lua", "local Kit = {}\nlocal function open() end\nKit.open = open\nreturn Kit\n"}}},
    {"KotlinAFunctionOutsideComes",
     {{"use.kt", kKotlinUse}, {"more.kt", "class Other\n"}},
     {{"more.kt", "fun kit(): Kot = Kot()\n"}}},
    // What stands above the last definition of the name is no news, nor is it asked for: the one
    // that comes below has the name.
    {"PythonAnImportComesAboveTheLastDefinition",
     {{"web/store.py", "load = 1\ndef load(id): ...\n"},
      {"web/api.py", "from web.store import load\n\ndef show(id):\n    return load(id)\n"}},
     {{"web/store.py", "load = 1\nfrom web.store import load\ndef load(id): ...\n"}},
     test::Save::Changes::nothing},
    // `$user->posts` runs `posts()` of a model, and which class is one its bases say.
    {"PhpTheBaseRunsWhatIsRead",
     {{"base.php", kPhp + "class Base {}\n"}, {"use.php", kPhpRead}, {"user.php", kPhp + kPhpUser}},
     {{"base.php", kPhp + "class Base extends \\" + kPhpModel + " {}\n"}}},
    {"PhpTheBaseRunsItNoMore",
     {{"base.php", kPhp + "class Base extends \\" + kPhpModel + " {}\n"},
      {"use.php", kPhpRead},
      {"user.php", kPhp + kPhpUser}},
     {{"base.php", kPhp + "class Base {}\n"}}},
    {"PhpTheBaseIsAnotherLibrarys",
     {{"use.php", kPhpRead}, {"user.php", kPhp + "use " + kPhpModel + " as Base;\n" + kPhpUser}},
     {{"user.php", kPhp + "use Lib\\Model as Base;\n" + kPhpUser}}},
    // Of two that may be meant it is a guess, whatever their classes are built on: nobody waits for
    // that, or it hangs on which of the files was there first.
    {"PhpAClassThatComesHasWhatIsRead",
     {{"shape.php", "<?php\ninterface Shape { function area(); }\n"},
      {"use.php", "<?php\nfunction go($it) { return $it->area; }\n"}},
     {{"circle.php", "<?php\nclass Circle implements Shape { function area() { return 1; } }\n"}}},
    // The type of a call that may mean three is what all of them give, and nobody says what the one
    // in lib gives. What stands above it there decides nothing, nor is it news to who calls it.
    {"PhpAFunctionComesAboveTheOneWithoutAType",
     {{"lib/text.php", kPhp + "function area() {}\n"},
      {"src/a.php", kPhp + kPhpArea + "interface Shape { function go(); }\n"},
      {"src/b.php", kPhp + kPhpArea},
      {"use.php", "<?php\nnamespace Web;\nuse function App\\area;\n"
                  "function go() { area()->go(); }\n"}},
     {{"lib/text.php", kPhp + "function format() {}\nfunction area() {}\n"}},
     test::Save::Changes::nothing},
    // Two files say what the class is built on, which no program can: one of them has it, and not
    // because it was there first.
    {"RubyAnotherSuperclassComesBeforeTheOneThereIs",
     {{"b.rb", "class Till < Two\nend\n"},
      {"kit.rb", "class One\n  def tally\n  end\nend\n\n"
                 "class Two\n  def tally\n  end\nend\n"},
      {"use.rb", "class Till\n  def go\n    tally\n  end\nend\n"}},
     {{"a.rb", "class Till < One\nend\n"}}},
    // What the base has is meant before what the class around has.
    {"JavaTheBaseOfAnInnerClassGetsTheMethodToo",
     {{"a/Base.java", "package a;\npublic class Base {}\n"},
      {"b/Outer.java", "package b;\nclass Outer {\n  void hit() {}\n"
                       "  class In extends a.Base { void go() { hit(); } }\n}\n"}},
     {{"a/Base.java", "package a;\npublic class Base { public void hit() {} }\n"}}},
    {"KotlinTheBaseIsBuiltOnOneThatHasTheFunction",
     {{"Base.kt", "package k\nopen class Base\n"},
      {"Top.kt", "package k\nopen class Top { fun hit() {} }\n"},
      {"Use.kt", "package k\nfun hit() {}\nclass In : Base() { fun go() { hit() } }\n"}},
     {{"Base.kt", "package k\nopen class Base : Top()\n"}}},
    // The macro of `on!` is written in a module of one whose file is not there yet.
    {"RustTheFileOfAMacroModuleComes",
     {{"src/lib.rs", "#[macro_use]\nmod rules;\nmod net;\nuse net::dial;\nfn run() { dial(); }\n"},
      {"src/net.rs", "on! {\n    pub fn dial() {}\n}\n"},
      {"src/rules/deeper.rs", "macro_rules! on { ($($i:item)*) => { $($i)* } }\n"}},
     {{"src/rules.rs", "#[macro_use]\nmod deeper;\n"}}},
    // type.rs asks who declares it by the name of the file, and what comes is called `r#type`.
    {"RustAModuleWithAnEscapedNameIsDeclared",
     {{"src/lib.rs", "pub fn go() {}\n"}, {"src/type.rs", "fn run() { super::go(); }\n"}},
     {{"src/lib.rs", "mod r#type;\npub fn go() {}\n"}}},
    // Of a macro that nobody here has, the items may be any: which of two is asked first does not
    // hang on the one that is written first.
    {"RustCallsThatAreGivenItemsTradePlaces",
     {{"src/lib.rs", "mod net;\nfn run(s: &net::Socket) { s.send(); }\n"},
      {"src/net.rs", "pub struct Socket;\nimpl Socket { pub fn send(&self) {} }\n"},
      {"src/other.rs", kOnSocket + kSends + kOffHelper}},
     {{"src/other.rs", kOffHelper + kSends + kOnSocket}},
     test::Save::Changes::nothing}};

class AskedSaves : public testing::TestWithParam<test::Save> {};

TEST_P(AskedSaves, LeaveWhatAFreshGraphSays) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::extracted);
}

TEST_P(AskedSaves, LeaveWhatAFreshGraphSaysOnceRestored) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::restored);
}

INSTANTIATE_TEST_SUITE_P(Saves, AskedSaves, testing::ValuesIn(kSaves),
                         [](const auto& save) { return save.param.name; });

} // namespace
