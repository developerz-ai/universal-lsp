// `mod r#type;` is the file type.rs, and `crate::r#type` the module in it: a name is what stands
// behind the escape (rust_unescaped).
#include "edge_cases.hpp"

#include <map>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class RustEscaped : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(RustEscaped, IsTheModuleOfTheName) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

/// A crate with `mod r#type;` at its root and the file of it, where `more` changes none of them.
EdgeCase rust(const char* what, std::map<std::string, std::string> more, const std::string& from,
              const std::string& to, const std::string& expected) {
    more.insert({{"Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\n"
                                "edition = \"2021\"\n"},
                 {"src/lib.rs", "pub mod r#type;\n"},
                 {"src/type.rs", "pub mod low;\npub struct Kind;\n"
                                 "impl Kind { pub fn new() -> Self { Kind } }\n"
                                 "pub fn text() {}\n"},
                 {"src/type/low.rs", "pub fn r#match() {}\n"}});
    return {what, {more.begin(), more.end()}, from, to, expected};
}

/// What `call` runs in a module that has a `mod r#type` beside that of the root.
EdgeCase beside(const char* what, const std::string& call, const std::string& to) {
    return rust(what,
                {{"src/lib.rs", "pub mod r#type;\nmod desk { mod r#type { pub fn text() {} }\n"
                                "fn run() { " +
                                    call + "; } }\n"}},
                "src/lib.rs:desk::run", to, "certain");
}

INSTANTIATE_TEST_SUITE_P(
    Rust, RustEscaped,
    ::testing::Values(
        rust("a use of a function in it",
             {{"src/lib.rs", "pub mod r#type;\nuse r#type::text;\nfn run() { text(); }\n"}},
             "src/lib.rs:run", "src/type.rs:text", "certain"),
        rust("a use of it by another name",
             {{"src/lib.rs", "pub mod r#type;\nuse crate::r#type as kind;\n"
                             "fn run() { kind::text(); }\n"}},
             "src/lib.rs:run", "src/type.rs:text", "certain"),
        rust("a type of it, and what the type has",
             {{"src/lib.rs", "pub mod r#type;\nmod desk;\n"},
              {"src/desk.rs", "use crate::r#type::Kind;\nfn run() { Kind::new(); }\n"}},
             "src/desk.rs:run", "src/type.rs:Kind::new", "certain"),
        rust("the module above", {{"src/type/low.rs", "fn run() { super::text(); }\n"}},
             "src/type/low.rs:run", "src/type.rs:text", "certain"),
        rust("a module of its own", {{"src/type.rs", "mod low;\nfn run() { low::r#match(); }\n"}},
             "src/type.rs:run", "src/type/low.rs:r#match", "certain"),
        rust("its file in a folder",
             {{"src/lib.rs", "mod r#move;\nuse r#move::go;\nfn run() { go(); }\n"},
              {"src/move/mod.rs", "pub fn go() {}\n"}},
             "src/lib.rs:run", "src/move/mod.rs:go", "certain"),
        rust("one with its items in braces",
             {{"src/lib.rs", "mod r#in { pub fn go() {} }\nuse r#in::go;\nfn run() { go(); }\n"}},
             "src/lib.rs:run", "src/lib.rs:r#in::go", "certain"),
        rust("a file below one with braces",
             {{"src/lib.rs", "mod r#in { pub mod r#move; }\nuse r#in::r#move::go;\n"
                             "fn run() { go(); }\n"},
              {"src/in/move.rs", "pub fn go() {}\n"}},
             "src/lib.rs:run", "src/in/move.rs:go", "certain"),
        rust("a file that a path names",
             {{"src/lib.rs", "#[path = \"If.rs\"]\nmod r#if;\nuse r#if::go;\nfn run() { go(); }\n"},
              {"src/If.rs", "pub mod below;\npub fn go() { below::deep(); }\n"},
              {"src/below.rs", "pub fn deep() { super::go(); }\n"}},
             "src/below.rs:deep", "src/If.rs:go", "certain"),
        rust("what is shown in it alone",
             {{"src/type.rs", "pub mod low;\nmod own { pub fn f() {} }\n"
                              "pub(in crate::r#type) use own::f;\n"},
              {"src/type/low.rs", "use super::f;\nfn run() { f(); }\n"}},
             "src/type/low.rs:run", "src/type.rs:own::f", "certain"),
        rust("in the first edition dyn is a name as any other",
             {{"Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\n"},
              {"src/lib.rs", "mod dyn;\nfn run() { dyn::go(); }\n"},
              {"src/dyn.rs", "pub fn go() {}\n"}},
             "src/lib.rs:run", "src/dyn.rs:go", "certain"),
        rust("a path through it",
             {{"src/lib.rs", "pub mod r#type;\nfn run() { r#type::text(); }\n"}}, "src/lib.rs:run",
             "src/type.rs:text", "certain")));

// `text` in the code is of the module that the path before it leads to.
INSTANTIATE_TEST_SUITE_P(
    BesideAModuleOfTheName, RustEscaped,
    ::testing::Values(beside("the nearest", "r#type::text()", "src/lib.rs:desk::r#type::text"),
                      beside("that of the module", "self::r#type::text()",
                             "src/lib.rs:desk::r#type::text"),
                      beside("the root's", "crate::r#type::text()", "src/type.rs:text"),
                      beside("that of the module around", "super::r#type::text()",
                             "src/type.rs:text")));

} // namespace
