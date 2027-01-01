// What a kind decides where a name is looked up (ADR 0025). A `static final`, a
// `static let`, a class's `const` is a constant, and still the type's: reached
// through it and bare inside it, never by a bare name from outside. What an object
// holds is a method, but for `module.exports`, whose functions are the module's.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using graph::CodeGraph;
using Files = std::map<std::string, std::string>;

/// The edges into `to`, any certainty, as `from -kind[provenance]`, sorted; no `contains`.
std::string into(const Files& files, const std::string& to) {
    CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    std::string out;
    for (const auto& line : g.dump_edges()) {
        const auto arrow = line.find("-> " + to);
        if (arrow != std::string::npos && line.size() == arrow + 3 + to.size() &&
            line.find(" -contains") == std::string::npos) {
            out += line.substr(0, arrow) + "\n";
        }
    }
    return out;
}

struct Constant {
    const char* language;
    Files files; // `Base.LIMIT`, read in Base's `inside`, through it in `outside`, `bare` elsewhere
    const char* to;
    const char* inside;  // nullptr: a read this language's facts do not hold yet
    const char* outside; // nullptr: the same
};

class TypeConstants : public ::testing::TestWithParam<Constant> {};

TEST_P(TypeConstants, AreReachedThroughTheirTypeAndBareOnlyInsideIt) {
    const auto& c = GetParam();
    const auto edges = into(c.files, c.to);
    for (const auto* reader : {c.inside, c.outside}) {
        if (reader != nullptr) {
            EXPECT_NE(edges.find(std::string(reader) + " -reads[resolved]"), std::string::npos)
                << edges;
        }
    }
    EXPECT_EQ(edges.find("bare"), std::string::npos) << edges;
}

TEST(Kinds, CSharpConstantsAreStaticOnTheExactWrittenType) {
    const Files files{{"Plain.cs", "class Shelf { public const int Limit = 1; }"},
                      {"Generic.cs", "class Shelf<T> { public const int Limit = 2; }"},
                      {"Use.cs", "class Use { int Plain() => Shelf.Limit; "
                                 "int Generic() => Shelf<int>.Limit; }"}};
    EXPECT_EQ(into(files, "Plain.cs:Shelf.Limit"), "Use.cs:Use.Plain -reads[resolved]\n");
    EXPECT_EQ(into(files, "Generic.cs:Shelf.Limit"), "Use.cs:Use.Generic -reads[resolved]\n");
}

INSTANTIATE_TEST_SUITE_P(
    Languages, TypeConstants,
    ::testing::Values(
        Constant{"java",
                 {{"Base.java", "class Base { static final int LIMIT = 8;\n"
                                "  int inside() { return LIMIT; } }\n"},
                  {"Use.java", "class Use { int outside() { return Base.LIMIT; }\n"
                               "  int bare() { return LIMIT; } }\n"}},
                 "Base.java:Base.LIMIT",
                 nullptr,
                 "Use.java:Use.outside"},
        Constant{"csharp",
                 {{"Base.cs", "class Base { public const int LIMIT = 8;\n"
                              "  int Inside() { return LIMIT; } }\n"},
                  {"Use.cs", "class Use { int Outside() { return Base.LIMIT; }\n"
                             "  int bare() { return LIMIT; } }\n"}},
                 "Base.cs:Base.LIMIT",
                 "Base.cs:Base.Inside",
                 "Use.cs:Use.Outside"},
        Constant{"swift",
                 {{"Base.swift", "class Base { static let limit = 8\n"
                                 "  static func inside() -> Int { return limit } }\n"},
                  {"Use.swift", "class Use { func outside() -> Int { return Base.limit }\n"
                                "  func bare() -> Int { return limit } }\n"}},
                 "Base.swift:Base.limit",
                 nullptr,
                 "Use.swift:Use.outside"},
        Constant{"php",
                 {{"Base.php", "<?php\nclass Base { const LIMIT = 8;\n"
                               "  function inside() { return self::LIMIT; } }\n"},
                  {"Use.php", "<?php\nclass Uses { function outside() { return Base::LIMIT; }\n"
                              "  function bare() { return LIMIT; } }\n"}},
                 "Base.php:Base::LIMIT",
                 "Base.php:Base::inside",
                 "Use.php:Uses::outside"},
        Constant{"typescript",
                 {{"base.ts", "export class Base { static readonly LIMIT = 8;\n"
                              "  inside() { return Base.LIMIT; } }\n"},
                  {"use.ts", "import { Base } from './base';\n"
                             "export function outside() { return Base.LIMIT; }\n"
                             "export function bare() { return LIMIT; }\n"}},
                 "base.ts:Base.LIMIT",
                 "base.ts:Base.inside",
                 "use.ts:outside"},
        Constant{
            "python",
            {{"base.py", "class Base:\n    LIMIT = 8\n\n"
                         "    def inside(self):\n        return self.LIMIT\n"},
             {"use.py", "from base import Base\n\n\ndef outside():\n    return Base.LIMIT\n\n\n"
                        "def bare():\n    return LIMIT\n"}},
            "base.py:Base.LIMIT",
            nullptr,
            nullptr},
        Constant{
            "rust",
            {{"src/lib.rs", "pub struct Base;\nimpl Base { pub const LIMIT: u8 = 8;\n"
                            "  fn inside() -> u8 { Self::LIMIT } }\n"
                            "fn outside() -> u8 { Base::LIMIT }\nfn bare() -> u8 { LIMIT }\n"}},
            "src/lib.rs:Base::LIMIT",
            nullptr,
            nullptr}),
    [](const auto& param_info) { return std::string(param_info.param.language); });

TEST(Kinds, WhatModuleExportsHoldsIsImportedByNameAndWhatAnObjectHoldsIsNot) {
    const Files files{{"lib.js", "module.exports = { open() {}, close: () => {} };\n"
                                 "const other = { flush: () => {} };\n"},
                      {"use.js", "const { open, close } = require('./lib');\n"
                                 "function use() { open(); close(); flush(); }\n"}};
    EXPECT_EQ(into(files, "lib.js:open"), "use.js:use -calls[resolved]\n");
    EXPECT_EQ(into(files, "lib.js:close"), "use.js:use -calls[resolved]\n");
    EXPECT_EQ(into(files, "lib.js:other.flush"), "");
}

TEST(Kinds, APhpNamespaceIsJoinedAsPhpJoinsIt) {
    const Files files{
        {"composer.json", R"({"autoload": {"psr-4": {"App\\": "src/"}}})"},
        {"src/Models/User.php", "<?php\nnamespace App\\Models;\nfunction boot() {}\n"
                                "class User { static function find() { boot(); } }\n"},
        {"src/Use.php", "<?php\nnamespace App;\nuse App\\Models\\User;\n"
                        "function short() { User::find(); }\n"
                        "function whole() { \\App\\Models\\User::find(); \\App\\Models\\boot(); }\n"
                        "function relative() { Models\\User::find(); Models\\boot(); }\n"}};
    EXPECT_EQ(into(files, "src/Models/User.php:App\\Models\\User::find"),
              "src/Use.php:App\\relative -calls[resolved]\n"
              "src/Use.php:App\\short -calls[resolved]\n"
              "src/Use.php:App\\whole -calls[resolved]\n");
    EXPECT_EQ(into(files, "src/Models/User.php:App\\Models\\boot"),
              "src/Models/User.php:App\\Models\\User::find -calls[resolved]\n"
              "src/Use.php:App\\relative -calls[resolved]\n"
              "src/Use.php:App\\whole -calls[resolved]\n");
}

TEST(Kinds, APhpTraitGivesWhatAnInterfaceOnlyDeclares) {
    const Files files{{"a.php", "<?php\ninterface Taps { function tap(); }\n"
                                "trait Tapping { function tap() {} }\n"
                                "class Store implements Taps { use Tapping; }\n"
                                "function f(Store $s) { $s->tap(); }\n"}};
    EXPECT_EQ(into(files, "a.php:Tapping::tap"), "a.php:f -calls[resolved]\n");
    EXPECT_EQ(into(files, "a.php:Taps::tap"), "a.php:Tapping::tap -overrides[resolved]\n");
}

TEST(Kinds, ARubyConstantInADocumentIsReadInItsClass) {
    const Files files{{"doc.md", "# Drip\n\n```ruby\nclass Drip\n  LIMIT = 8\n"
                                 "  def go\n    LIMIT\n  end\nend\n```\n"}};
    EXPECT_EQ(into(files, "doc.md:Drip::LIMIT"), "doc.md:Drip::go -references[resolved]\n");
}

TEST(Kinds, AHaskellConstructorIsReadWhereItIsBuiltAndMatched) {
    const Files files{{"A.hs", "module A where\n\ndata Color = Red | Green Int\n\n"
                               "data Point = Point { px :: Int }\n\n"
                               "pick :: Color -> Int\npick (Green n) = n\n\n"
                               "start = Red\n\norigin = Point 0\n"}};
    EXPECT_EQ(into(files, "A.hs:Color.Red"), "A.hs:start -reads[resolved]\n");
    EXPECT_EQ(into(files, "A.hs:Color.Green"), "A.hs:pick -reads[resolved]\n");
    EXPECT_EQ(into(files, "A.hs:Point"), "A.hs:origin -reads[resolved]\n");
}

// Another module's `Red` is another: a constructor is in scope where its type is.
TEST(Kinds, AConstructorIsSeenInTheWholeOfItsModule) {
    const Files haskell{{"A.hs", "module A where\n\ndata Color = Red | Blue\n\nstart = Red\n"},
                        {"B.hs", "module B where\n\ndata Light = Red | Off\n\nlit = Red\n"}};
    EXPECT_EQ(into(haskell, "A.hs:Color.Red"), "A.hs:start -reads[resolved]\n");
    const Files ocaml{{"a.ml", "type color = Red | Blue\nlet start = Red\n"},
                      {"b.ml", "type light = Red | Off\nlet lit = Red\n"}};
    EXPECT_EQ(into(ocaml, "a.ml:color.Red"), "a.ml:start -reads[resolved]\n");
    const Files elm{
        {"A.elm", "module A exposing (..)\n\ntype Color = Red | Blue\n\n\nstart =\n    Red\n"},
        {"B.elm", "module B exposing (..)\n\ntype Light = Red | Off\n\n\nlit =\n    Red\n"}};
    EXPECT_EQ(into(elm, "A.elm:Color.Red"), "A.elm:start -reads[resolved]\n");
    // Rust's is reached through its type.
    const Files rust{{"src/lib.rs", "enum Color { Red }\nfn start() -> Color { Red }\n"}};
    EXPECT_EQ(into(rust, "src/lib.rs:Color::Red").find("[resolved]"), std::string::npos);
}

} // namespace
