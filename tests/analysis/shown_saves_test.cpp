// What a file shows to others that no name of a definition says: which of two imports of a name
// comes first, what stands above a macro's call, the package that a file's own class is in. A save
// that changes nothing else is news to who read it.
#include "one_save.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;

/// Two packages that both have an `Item`, and what a file between them and its user imports.
const std::string kGoItem = "package store\n\ntype Item struct{}\n\nfunc (i Item) Hit() {}\n";
const std::string kGoMid = "\ntype Mid struct{}\n\n"
                           "func (m Mid) Make() store.Item { return store.Item{} }\n";
const std::string kGoLow = "package low\n\nimport \"m/mid\"\n\n"
                           "func Go(m mid.Mid) { m.Make().Hit() }\n";
const std::string kKotlinMid = "class Mid { fun make(): Item = Item() }\n";
const std::string kKotlinLow = "package l\nimport m.Mid\nfun go(m: Mid) { m.make().hit() }\n";
const std::string kJavaMid = "public class Mid { public Item make() { return null; } }\n";
const std::string kJavaLow = "package l;\nimport m.Mid;\n"
                             "class Low { void go(Mid m) { m.make().hit(); } }\n";
const std::string kPhpMid = "class Mid { function make(): Item { } }\n";
const std::string kPhpLow = "<?php\nnamespace L;\nuse M\\Mid;\n"
                            "function go(Mid $m) { $m->make()->hit(); }\n";
const std::string kCSharpMid = "namespace M { public class Mid { "
                               "public Item Make() { return null; } } }\n";
const std::string kCSharpLow = "using M;\nclass Low { void Go(Mid m) { m.Make().Hit(); } }\n";

/// A class, and a file with another part of it that calls what both have.
const std::string kCSharpPart = "public partial class Till { public void Open() {} }\n";
const std::string kCSharpClass = "public class Till { public void Open() {} }\n";
const std::string kCSharpOther = "public interface IDoor { void Open(); }\n"
                                 "public partial class Till : IDoor {\n  void IDoor.Open() {}\n"
                                 "  public static void Open(string s) {}\n"
                                 "  void Run() { Open(); }\n}\n";

const std::string kTop = "fun top(): Int { return 1 }\n";
const std::string kImportsTheClass = "package q;\nimport static p.UtilKt.top;\nclass Use {}\n";

/// A macro that writes the items it is given, and others that drop them.
const std::string kOn = "macro_rules! on { ($($i:item)*) => { $($i)* } }\n";
const std::string kDropsOn = "macro_rules! on { ($($i:item)*) => {} }\n";
const std::string kOff = "macro_rules! off { ($($i:item)*) => {} }\n";
const std::string kRustLib = "#[macro_use]\nmod rules;\nmod net;\nmod real;\nuse net::dial;\n"
                             "fn run() { dial(); }\n";

/// `side` of the class: its body declares it, or no more than a method assigns it.
const std::string kAssigns = "    def __init__(self, side):\n        self.side = LIMIT\n";
const std::string kDeclares = "LIMIT = 3\n\n\nclass Box:\n    side = LIMIT\n\n" + kAssigns;
const std::string kOnlyAssigns = "LIMIT = 3\n\n\nclass Box:\n" + kAssigns;
/// It assigns one of its own, but where a base declares it.
const std::string kLow = "from box import Box\n\n\nclass Low(Box):\n    def put(self):\n"
                         "        self.side = 1\n";
const std::string kOfLow = "from low import Low\n\n\ndef go():\n    return Low(1).side\n";
/// Whose decorator makes a constructor of the attributes that the bodies declare.
const std::string kRow = "from lib import dataclass\nfrom box import Box\n\n\n@dataclass\n"
                         "class Row(Box):\n    pass\n";
const std::string kOfRow = "from row import Row\n\nRow(side=1)\n";

const std::string kGlobals = "export {};\ndeclare global {\n  var shopEnv: string;\n}\n";

const std::vector<test::Save> kSaves{
    {"GoTwoImportsOfANameTradePlaces",
     {{"go.mod", "module m\n"},
      {"x/store/s.go", kGoItem},
      {"y/store/s.go", kGoItem},
      {"low/low.go", kGoLow},
      {"mid/mid.go", "package mid\n\nimport \"m/x/store\"\nimport \"m/y/store\"\n" + kGoMid}},
     {{"mid/mid.go", "package mid\n\nimport \"m/y/store\"\nimport \"m/x/store\"\n" + kGoMid}}},
    {"GoTwoImportsUnderOneNameTradePlaces",
     {{"go.mod", "module m\n"},
      {"x/x.go", "package x\n\ntype Item struct{}\n\nfunc (i Item) Hit() {}\n"},
      {"y/y.go", "package y\n\ntype Item struct{}\n\nfunc (i Item) Hit() {}\n"},
      {"low/low.go", kGoLow},
      {"mid/mid.go", "package mid\n\nimport store \"m/x\"\nimport store \"m/y\"\n" + kGoMid}},
     {{"mid/mid.go", "package mid\n\nimport store \"m/y\"\nimport store \"m/x\"\n" + kGoMid}}},
    {"KotlinTwoImportsOfANameTradePlaces",
     {{"x.kt", "package x\nclass Item { fun hit() {} }\n"},
      {"y.kt", "package y\nclass Item { fun hit() {} }\n"},
      {"low.kt", kKotlinLow},
      {"mid.kt", "package m\nimport x.Item\nimport y.Item\n" + kKotlinMid}},
     {{"mid.kt", "package m\nimport y.Item\nimport x.Item\n" + kKotlinMid}}},
    {"JavaTwoImportsOfANameTradePlaces",
     {{"x/Item.java", "package x;\npublic class Item { public void hit() {} }\n"},
      {"y/Item.java", "package y;\npublic class Item { public void hit() {} }\n"},
      {"l/Low.java", kJavaLow},
      {"m/Mid.java", "package m;\nimport x.Item;\nimport y.Item;\n" + kJavaMid}},
     {{"m/Mid.java", "package m;\nimport y.Item;\nimport x.Item;\n" + kJavaMid}}},
    {"PhpTwoImportsOfANameTradePlaces",
     {{"x.php", "<?php\nnamespace X;\nclass Item { function hit() {} }\n"},
      {"y.php", "<?php\nnamespace Y;\nclass Item { function hit() {} }\n"},
      {"low.php", kPhpLow},
      {"mid.php", "<?php\nnamespace M;\nuse X\\Item;\nuse Y\\Item;\n" + kPhpMid}},
     {{"mid.php", "<?php\nnamespace M;\nuse Y\\Item;\nuse X\\Item;\n" + kPhpMid}}},
    {"CSharpTwoAliasesOfANameTradePlaces",
     {{"X.cs", "namespace X { public class Item { public void Hit() {} } }\n"},
      {"Y.cs", "namespace Y { public class Item { public void Hit() {} } }\n"},
      {"Low.cs", kCSharpLow},
      {"Mid.cs", "using Item = X.Item;\nusing Item = Y.Item;\n" + kCSharpMid}},
     {{"Mid.cs", "using Item = Y.Item;\nusing Item = X.Item;\n" + kCSharpMid}}},
    // `partial` is a word of the class alone, and what it has is what it had.
    {"CSharpAPartIsAClassOfItsOwn",
     {{"A.cs", kCSharpPart}, {"B.cs", kCSharpOther}},
     {{"A.cs", kCSharpClass}}},
    {"CSharpAClassIsAPartOfAnother",
     {{"A.cs", kCSharpClass}, {"B.cs", kCSharpOther}},
     {{"A.cs", kCSharpPart}}},
    // The class of a Kotlin file has its package: whoever imports it uses nothing of it.
    {"JavaTheFileOfAnImportedClassLeavesThePackage",
     {{"p/util.kt", "package p\n" + kTop}, {"q/Use.java", kImportsTheClass}},
     {{"p/util.kt", kTop}}},
    {"JavaTheFileOfAnImportedClassJoinsThePackage",
     {{"p/util.kt", kTop}, {"q/Use.java", kImportsTheClass}},
     {{"p/util.kt", "package p\n" + kTop}}},
    {"JavaTheFileOfAnImportedClassGoes",
     {{"src/util.kt", "package p\n" + kTop}, {"q/Use.java", kImportsTheClass}},
     {{"src/util.kt", ""}}},
    // `use on as given;` is of the macro above it.
    {"RustAUseMovesAboveItsMacro",
     {{"src/lib.rs", kRustLib},
      {"src/real.rs", ""},
      {"src/net.rs", "use crate::rules::given;\ngiven! {\n    pub fn dial() {}\n}\n"},
      {"src/rules.rs", kOn + "pub(crate) use on as given;\n"}},
     {{"src/rules.rs", "pub(crate) use on as given;\n" + kOn}}},
    // Two calls of one name, and the macro that the second means between them.
    {"RustAnItemMovesToTheCallAboveTheMacro",
     {{"src/lib.rs", kRustLib},
      {"src/real.rs", ""},
      {"src/net.rs", "on! {\n    pub fn far() {}\n}\n" + kOn + "on! {\n    pub fn dial() {}\n}\n"},
      {"src/rules.rs", kDropsOn}},
     {{"src/net.rs",
       "on! {\n    pub fn dial() {}\n}\n" + kOn + "on! {\n    pub fn far() {}\n}\n"}}},
    {"RustAUseMovesToTheCallOfAnotherMacro",
     {{"src/lib.rs", kRustLib},
      {"src/real.rs", "pub fn dial() {}\n"},
      {"src/net.rs", "on! {\n    pub use crate::real::dial;\n}\noff! {\n    fn far() {}\n}\n"},
      {"src/rules.rs", kOn + kOff}},
     {{"src/net.rs", "on! {\n    fn far() {}\n}\noff! {\n    pub use crate::real::dial;\n}\n"}}},
    // What nobody here has the rules of may write any item beside its call, and none elsewhere.
    // No file had the name `only`, which the glob shows from now on.
    {"RustAGlobOfABlockShowsWhereAUseStarts",
     {{"Cargo.toml", "[package]\nname = \"app\"\nedition = \"2021\"\n"},
      {"src/lib.rs", "mod c;\nmod user;\nmod x;\n"},
      {"src/c.rs", "pub fn f() {}\n"},
      {"src/user.rs", "fn run() {\n    use crate::c::*;\n    use only::go;\n    go();\n}\n"},
      {"src/x.rs", "pub mod other {\n    pub fn go() {}\n}\n"}},
     {{"src/c.rs", "pub fn f() {}\npub use crate::x::other as only;\n"}}},
    {"RustACallMovesIntoAnotherModule",
     {{"src/lib.rs", kRustLib},
      {"src/real.rs", ""},
      {"src/net.rs", "#[cfg(unix)]\npub fn dial() {}\nmod inner {\n}\nother! { fn more() {} }\n"},
      {"src/rules.rs", ""}},
     {{"src/net.rs", "#[cfg(unix)]\npub fn dial() {}\nmod inner {\nother! { fn more() {} }\n}\n"}}},
    // Neither the name of an attribute says whether its class declares it, nor its kind.
    {"PythonAClassDeclaresAnAttributeNoMore",
     {{"box.py", kDeclares}, {"low.py", kLow}, {"use.py", kOfLow}},
     {{"box.py", kOnlyAssigns}}},
    {"PythonAClassDeclaresAnAttributeThatItAssigned",
     {{"box.py", kOnlyAssigns}, {"low.py", kLow}, {"use.py", kOfLow}},
     {{"box.py", kDeclares}}},
    // No edge of use.py is another by that, but what its label names.
    {"PythonALabelNamesTheParameterFromNowOn",
     {{"box.py", kDeclares}, {"row.py", kRow}, {"use.py", kOfRow}},
     {{"box.py", kOnlyAssigns}}},
    {"PythonALabelNamesTheParameterNoMore",
     {{"box.py", kOnlyAssigns}, {"row.py", kRow}, {"use.py", kOfRow}},
     {{"box.py", kDeclares}}},
    // No import leads to a `declare global`: who uses the one of them sees the second.
    {"TypeScriptASecondGlobalOfTheNameComes",
     {{"a.ts", kGlobals},
      {"b.ts", "export {};\ndeclare global {\n}\n"},
      {"use.ts", "export function open() {\n  return shopEnv;\n}\n"}},
     {{"b.ts", kGlobals}}},
    // The import leads nowhere as before, and now for another reason: `p` is a package. That
    // another folder of the name comes or goes is news from then on.
    {"PythonAModuleComesThatItsPackageHides",
     {{"p/__init__.py", "LIMIT = 3\n"}, {"p/lib/index.py", "import lib\n"}},
     {{"p/lib.py", "def f(): ...\n"}},
     test::Save::Changes::waits}};

class ShownSaves : public testing::TestWithParam<test::Save> {};

TEST_P(ShownSaves, LeaveWhatAFreshGraphSays) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::extracted);
}

TEST_P(ShownSaves, LeaveWhatAFreshGraphSaysOnceRestored) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::restored);
}

INSTANTIATE_TEST_SUITE_P(Saves, ShownSaves, testing::ValuesIn(kSaves),
                         [](const auto& save) { return save.param.name; });

// `Box(side=1)` calls the class, and its label names a parameter of the constructor, which moves
// when the class gets a member above it. No edge leads there, and nothing resolves again.
TEST(MovedConstructors, AreFollowedByTheLabelsOfTheirParameters) {
    const std::string init = "    def __init__(self, side): ...\n";
    test::Project files{{"base.py", "class Box:\n" + init},
                        {"use.py", "from base import Box\n\nBox(side=1)\n"}};
    test::ExtractedFiles extracted;
    graph::CodeGraph graph(parse::LanguageRegistry::builtin());
    test::load(graph, files, extracted);
    const auto use = *graph.resolver().find("use.py");
    ASSERT_EQ(graph.resolver().keyword_targets(use).size(), 1U);
    const auto before = graph.resolver().keyword_targets(use).front().callee.def;
    for (const std::string members : {"    tint = 1\n", "    tint = 1\n    low = 2\n", ""}) {
        files["base.py"] = "class Box:\n" + members + init;
        test::feed(graph, "base.py", files["base.py"], extracted);
        for (const auto file : graph.settle()) {
            EXPECT_NE(file, use) << "it is resolved anew, and nothing of it is moved";
        }
        EXPECT_EQ(test::differs(graph, files, {}, extracted), "") << members;
    }
    EXPECT_EQ(graph.resolver().keyword_targets(use).front().callee.def, before);
}

} // namespace
