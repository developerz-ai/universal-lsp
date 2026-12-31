// A block that adds to a type from outside it, `impl Till {}`, `extension Till {}`, names the type
// and often a base, and where the type is not in the file nothing there has that base. What it
// names it uses: a rename has to write it.
#include "edge_cases.hpp"

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class BlockHeads : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(BlockHeads, NameWhatTheyAddTo) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

/// src/lib.rs with `text`, which names `to`, and beside it src/desk.rs that has a `Till` too.
EdgeCase rust(const char* what, const std::string& text, const std::string& to,
              const std::string& from = "src/lib.rs") {
    return {what,
            {{"src/lib.rs", "pub mod desk;\n" + text}, {"src/desk.rs", "pub struct Till;\n"}},
            from,
            to,
            "certain"};
}

INSTANTIATE_TEST_SUITE_P(
    Rust, BlockHeads,
    ::testing::Values(
        rust("the type's own", "pub struct Low;\nimpl Low { fn open(&self) {} }\n",
             "src/lib.rs:Low"),
        rust("an empty one", "pub struct Low;\nimpl Low {}\n", "src/lib.rs:Low"),
        rust("of an enum", "pub enum Low { A }\nimpl Low { fn open(&self) {} }\n",
             "src/lib.rs:Low"),
        rust("with parameters", "pub struct Low<T>(T);\nimpl<T> Low<T> { fn open(&self) {} }\n",
             "src/lib.rs:Low"),
        rust("a trait's", "pub struct Low;\nimpl Default for Low {}\n", "src/lib.rs:Low"),
        rust("by a path", "impl desk::Till { fn open(&self) {} }\n", "src/desk.rs:Till"),
        rust("by its import", "use crate::desk::Till;\nimpl Till { fn open(&self) {} }\n",
             "src/desk.rs:Till"),
        rust("in a module", "mod low { pub struct Low;\n  impl Low { fn open(&self) {} } }\n",
             "src/lib.rs:low::Low", "src/lib.rs:low"),
        rust("in a function", "fn run() { struct Low;\n  impl Low { fn open(&self) {} } }\n",
             "src/lib.rs:run::Low", "src/lib.rs:run")));

INSTANTIATE_TEST_SUITE_P(
    RustTraits, BlockHeads,
    ::testing::Values(rust("for a type of another file",
                           "pub trait Shop {}\nimpl Shop for desk::Till {}\n", "src/lib.rs:Shop"),
                      rust("for a type of the library", "pub trait Shop {}\nimpl Shop for u32 {}\n",
                           "src/lib.rs:Shop"),
                      rust("for a slice", "pub trait Shop {}\nimpl Shop for [u8] {}\n",
                           "src/lib.rs:Shop"),
                      rust("for every type", "pub trait Shop {}\nimpl<T: Clone> Shop for T {}\n",
                           "src/lib.rs:Shop")));

/// The edges to `to` in `files`, but for what declares it.
std::string edges_to(const std::string& to, const std::map<std::string, std::string>& files) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(g, files);
    std::string out;
    for (const auto& line : g.dump_edges()) {
        if (line.ends_with("-> " + to) && line.find(" -contains[") == std::string::npos) {
            out += line + "\n";
        }
    }
    return out;
}

// What stands around an `impl` is a module or a function, and neither has a base. The type has it.
TEST(BlockBases, AreTheTypesAndNotOfWhatIsAround) {
    const std::map<std::string, std::string> files{
        {"src/lib.rs", "pub trait Shop { fn open(&self) {} }\npub struct Out;\n"
                       "mod tests {\n  use super::*;\n  struct Fake;\n  impl Fake {}\n"
                       "  impl Shop for Fake {}\n  impl Shop for Out {}\n  impl Shop for u32 {}\n"
                       "  fn run() {\n    struct Low;\n    impl Low {}\n    impl Shop for Low {}\n"
                       "    impl Shop for Fake {}\n  }\n"
                       "  mod deep { use super::super::Shop; impl Shop for u8 {} }\n}\n"}};
    EXPECT_EQ(edges_to("src/lib.rs:Shop", files),
              "src/lib.rs:tests -references[resolved]-> src/lib.rs:Shop\n"
              "src/lib.rs:tests::Fake -extends[resolved]-> src/lib.rs:Shop\n"
              "src/lib.rs:tests::deep -references[resolved]-> src/lib.rs:Shop\n"
              "src/lib.rs:tests::run::Low -extends[resolved]-> src/lib.rs:Shop\n");
    EXPECT_EQ(edges_to("src/lib.rs:tests::Fake", files),
              "src/lib.rs:tests -references[resolved]-> src/lib.rs:tests::Fake\n"
              "src/lib.rs:tests::run -references[resolved]-> src/lib.rs:tests::Fake\n");
    EXPECT_EQ(edges_to("src/lib.rs:tests::run::Low", files),
              "src/lib.rs:tests::run -references[resolved]-> src/lib.rs:tests::run::Low\n");
}

INSTANTIATE_TEST_SUITE_P(
    Others, BlockHeads,
    ::testing::Values(
        EdgeCase{"Swift's extension",
                 {{"Sources/Shop/a.swift", "class Till {}\n"},
                  {"Sources/Shop/b.swift", "extension Till { func open() {} }\n"}},
                 "Sources/Shop/b.swift",
                 "Sources/Shop/a.swift:Till",
                 "certain"},
        EdgeCase{"the protocol of one in another file",
                 {{"Sources/Shop/a.swift", "class Till {}\nprotocol Shop {}\n"},
                  {"Sources/Shop/b.swift", "extension Till: Shop {}\n"}},
                 "Sources/Shop/b.swift",
                 "Sources/Shop/a.swift:Shop",
                 "certain"},
        EdgeCase{"and of one to a type of the library",
                 {{"a.swift", "protocol Shop {}\nextension Int: Shop {}\n"}},
                 "a.swift",
                 "a.swift:Shop",
                 "certain"},
        EdgeCase{"Go's receiver",
                 {{"a.go", "package a\n\ntype Till struct{}\n"},
                  {"b.go", "package a\n\nfunc (t *Till) Open() {}\n"}},
                 "b.go:Till.Open",
                 "a.go:Till",
                 "certain"},
        EdgeCase{"what Elixir's defimpl is for",
                 {{"a.ex", "defmodule Till do\n  defstruct [:sum]\nend\n"},
                  {"b.ex", "defimpl Shop, for: Till do\n  def open(x), do: x\nend\n"}},
                 "b.ex",
                 "a.ex:Till",
                 "certain"},
        EdgeCase{"on a line of its own",
                 {{"a.ex", "defmodule Till do\n  defstruct [:sum]\nend\n"},
                  {"b.ex", "defimpl Shop,\n  for:\n    Till do\n  def open(x), do: x\nend\n"}},
                 "b.ex",
                 "a.ex:Till",
                 "certain"},
        EdgeCase{"one of several",
                 {{"a.ex", "defmodule Till do\n  defstruct [:sum]\nend\n"
                           "defimpl Shop, for: [Integer, Till] do\n  def open(x), do: x\nend\n"}},
                 "a.ex",
                 "a.ex:Till",
                 "certain"},
        EdgeCase{"and its protocol",
                 {{"a.ex", "defprotocol Shop do\n  def open(x)\nend\n"
                           "defimpl Shop, for: Integer do\n  def open(x), do: x\nend\n"}},
                 "a.ex",
                 "a.ex:Shop",
                 "certain"},
        EdgeCase{"the class of Haskell's instance",
                 {{"A.hs", "module A where\nclass Shop a where\n  open :: a -> Int\n"
                           "instance Shop Int where\n  open x = x\n"}},
                 "A.hs",
                 "A.hs:Shop",
                 "certain"},
        // No block, and the same: a class without a name has no definition to have the base.
        EdgeCase{"the base of a class without a name, in TypeScript",
                 {{"a.ts", "export class Till {}\n"},
                  {"b.ts", "import { Till } from './a';\nexport default class extends Till {}\n"}},
                 "b.ts",
                 "a.ts:Till",
                 "certain"},
        EdgeCase{"in JavaScript",
                 {{"a.js", "class Till {}\nmodule.exports = class extends Till {};\n"}},
                 "a.js",
                 "a.js:Till",
                 "certain"},
        EdgeCase{"in PHP",
                 {{"a.php", "<?php\nclass Till {}\n$low = new class extends Till {};\n"}},
                 "a.php",
                 "a.php:Till",
                 "certain"}));

// `defimpl Shop, for: Till` in a module: Till has the protocol, and the module has not.
TEST(BlockBases, OfAnImplementationForAnotherAreNotTheModulesAround) {
    EXPECT_EQ(edges_to("a.ex:Shop", {{"a.ex", "defprotocol Shop do\n  def open(x)\nend\n"
                                              "defmodule Desk do\n  defimpl Shop, for: Integer do\n"
                                              "    def open(x), do: x\n  end\nend\n"
                                              "defmodule Low do\n  defimpl Shop do\n"
                                              "    def open(x), do: x\n  end\nend\n"}}),
              "a.ex:Desk -references[resolved]-> a.ex:Shop\n"
              "a.ex:Low -extends[resolved]-> a.ex:Shop\n");
}

} // namespace
