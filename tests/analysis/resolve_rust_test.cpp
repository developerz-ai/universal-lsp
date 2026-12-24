// What a bare Rust name reaches: never an item of an `impl` or a trait, never
// what another module or another function's `use` shows.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

std::string edges(Files files) {
    files.emplace("Cargo.toml", "[package]\nname = \"app\"\nedition = \"2021\"\n");
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

bool has(const std::string& all, const std::string& edge) {
    return all.find(edge + "\n") != std::string::npos;
}

TEST(RustNames, AnAssociatedTypeIsReachedThroughAPathOnly) {
    const auto all = edges({{"src/lib.rs", "mod error;\nmod matcher;\n"},
                            {"src/error.rs", "pub struct Error;\n"},
                            {"src/matcher.rs", "use crate::error::Error;\n"
                                               "pub trait Matcher { type Error; }\n"
                                               "pub struct RegexMatcher;\n"
                                               "impl RegexMatcher {\n"
                                               "    pub fn new() -> Result<u8, Error> { todo!() }\n"
                                               "}\n"
                                               "impl Matcher for RegexMatcher {\n"
                                               "    type Error = Error;\n"
                                               "}\n"
                                               "fn free() -> Error { todo!() }\n"}});
    EXPECT_TRUE(has(all, "src/matcher.rs:RegexMatcher::new -references[resolved]-> "
                         "src/error.rs:Error"))
        << all;
    EXPECT_TRUE(has(all, "src/matcher.rs:RegexMatcher::Error -references[resolved]-> "
                         "src/error.rs:Error"))
        << all;
    EXPECT_TRUE(has(all, "src/matcher.rs:free -references[resolved]-> src/error.rs:Error")) << all;
    EXPECT_EQ(all.find("-> src/matcher.rs:RegexMatcher::Error"), std::string::npos) << all;
}

TEST(RustNames, APathReachesTheAssociatedType) {
    const auto all =
        edges({{"src/lib.rs", "pub struct Glob;\n"
                              "pub struct Problem;\n"
                              "impl std::str::FromStr for Glob {\n"
                              "    type Err = Problem;\n"
                              "    fn from_str(g: &str) -> Result<Self, Self::Err> {\n"
                              "        check(g)\n"
                              "    }\n"
                              "}\n"
                              "fn check(g: &str) -> Result<Glob, Problem> { Err(Problem) }\n"}});
    EXPECT_TRUE(has(all, "src/lib.rs:Glob::from_str -references[resolved]-> src/lib.rs:Glob::Err"))
        << all;
    // `Err(...)` is the prelude's variant.
    EXPECT_EQ(all.find("src/lib.rs:check -calls"), std::string::npos) << all;
}

TEST(RustNames, ATraitsAssociatedTypeIsNotItsOwnBound) {
    const auto all = edges({{"src/lib.rs", "pub trait Captures { fn len(&self) -> usize; }\n"
                                           "pub trait Matcher { type Captures: Captures; }\n"
                                           "pub struct Regex;\n"
                                           "pub struct Groups;\n"
                                           "impl Matcher for Regex { type Captures = Groups; }\n"
                                           "impl Captures for Groups {\n"
                                           "    fn len(&self) -> usize { 0 }\n"
                                           "}\n"}});
    EXPECT_TRUE(
        has(all, "src/lib.rs:Matcher::Captures -references[resolved]-> src/lib.rs:Captures"))
        << all;
    EXPECT_TRUE(has(all, "src/lib.rs:Groups -extends[resolved]-> src/lib.rs:Captures")) << all;
    EXPECT_EQ(all.find("-references[resolved]-> src/lib.rs:Matcher::Captures"), std::string::npos)
        << all;
    EXPECT_EQ(all.find("-> src/lib.rs:Regex::Captures"), std::string::npos) << all;
    EXPECT_TRUE(has(all, "src/lib.rs:Regex::Captures -overrides[resolved]-> "
                         "src/lib.rs:Matcher::Captures"))
        << "the type an `impl` gives is the one its trait asks for\n"
        << all;
}

TEST(RustNames, AnImplsItemIsNoItemOfItsModule) {
    // `Line::default()`: `Line` has none here, its file's other type does.
    const auto all =
        edges({{"src/lib.rs", "mod lines;\nuse crate::lines::Line;\n"
                              "fn run() { Line::default(); Line::new(); }\n"},
               {"src/lines.rs", "#[derive(Default)]\npub struct Line;\n"
                                "impl Line { pub fn new() -> Line { Line } }\n"
                                "pub struct Binary;\n"
                                "impl Default for Binary { fn default() -> Self { Binary } }\n"}});
    EXPECT_EQ(all.find("Binary::default\n"), std::string::npos) << all;
    EXPECT_TRUE(has(all, "src/lib.rs:run -calls[resolved]-> src/lines.rs:Line::new")) << all;
}

TEST(RustNames, AUseInAFunctionIsThatFunctionsOwn) {
    const auto all =
        edges({{"src/lib.rs",
                "mod seps;\n"
                "fn context() { use crate::seps::Context as Separator; Separator::new(); }\n"
                "fn field() { use crate::seps::Field as Separator; Separator::new(); }\n"
                "fn other() { Separator::new(); }\n"},
               {"src/seps.rs", "pub struct Context;\nimpl Context { pub fn new() {} }\n"
                               "pub struct Field;\nimpl Field { pub fn new() {} }\n"}});
    EXPECT_TRUE(has(all, "src/lib.rs:context -calls[resolved]-> src/seps.rs:Context::new")) << all;
    EXPECT_TRUE(has(all, "src/lib.rs:field -calls[resolved]-> src/seps.rs:Field::new")) << all;
    EXPECT_EQ(all.find("src/lib.rs:other -"), std::string::npos) << all;
}

TEST(RustNames, EachPathOfABracedUseIsItsOwn) {
    const Files files{
        {"src/lib.rs", "pub mod searcher;\npub mod lines;\npub mod sink;\npub enum Error { A }\n"},
        {"src/searcher.rs", "pub struct Searcher;\nimpl Searcher { pub fn new() {} }\n"},
        {"src/lines.rs", "pub struct Line;\npub struct Searcher;\npub fn count() {}\n"},
        {"src/sink.rs",
         "use crate::{\n    lines::{self, Line as Row}, // the rows\n"
         "    searcher::{Config, Searcher},\n    {Error, Match},\n};\n"
         "fn run(_: &Searcher, _: Row, _: Error) { lines::count(); Searcher::new(); }\n"}};
    const auto all = edges(files);
    for (const char* edge : {"src/sink.rs:run -references[resolved]-> src/searcher.rs:Searcher",
                             "src/sink.rs:run -references[resolved]-> src/lines.rs:Line",
                             "src/sink.rs:run -references[resolved]-> src/lib.rs:Error",
                             "src/sink.rs:run -calls[resolved]-> src/lines.rs:count",
                             "src/sink.rs:run -calls[resolved]-> src/searcher.rs:Searcher::new",
                             "src/sink.rs -imports[resolved]-> src/searcher.rs",
                             "src/sink.rs -imports[resolved]-> src/lines.rs",
                             "src/sink.rs -imports[resolved]-> src/lib.rs"}) {
        EXPECT_TRUE(has(all, edge)) << edge << "\n" << all;
    }
    EXPECT_EQ(all.find("-> src/lines.rs:Searcher"), std::string::npos) << all;
}

TEST(RustNames, ABracedUseFindsAFileThatComesLater) {
    const std::string sink =
        "use crate::{other::X, searcher::{Searcher}};\nfn run(_: Searcher) {}\n";
    const std::string found = "pub struct Searcher;\n";
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"src/lib.rs", "mod searcher;\nmod sink;\n"}, {"src/sink.rs", sink}});
    EXPECT_EQ(test::reference_edges(g).find("Searcher\n"), std::string::npos);
    test::feed(g, "src/searcher.rs", found);
    g.settle();
    EXPECT_TRUE(has(test::reference_edges(g),
                    "src/sink.rs:run -references[resolved]-> src/searcher.rs:Searcher"))
        << test::reference_edges(g);
}

TEST(RustNames, ATypeOfThatNameInAnotherFileLendsNoMember) {
    // `Mode` derives `default`; buffer.rs writes one for its own `Mode`. An
    // `impl` of this file's type may stand in any file of the crate.
    const auto all = edges({{"src/lib.rs", "pub mod buffer;\npub mod more;\n"
                                           "pub struct Mode;\npub struct Plain;\n"
                                           "fn run() { Mode::default(); Plain::extra(); }\n"},
                            {"src/buffer.rs", "pub enum Mode { A }\n"
                                              "impl Mode { pub fn default() {} }\n"},
                            {"src/more.rs", "use crate::Plain;\n"
                                            "impl Plain { pub fn extra() {} }\n"}});
    EXPECT_EQ(all.find("buffer.rs:Mode::default"), std::string::npos) << all;
    EXPECT_TRUE(has(all, "src/lib.rs:run -calls[resolved]-> src/more.rs:Plain::extra")) << all;
}

TEST(RustNames, OneAliasTwiceInOneFunctionIsEachBlocksOwn) {
    const auto all = edges({{"src/lib.rs", "mod seps;\n"
                                           "fn pick(a: bool) {\n"
                                           "    if a { use crate::seps::context as run; run(); }\n"
                                           "    else { use crate::seps::field as run; run(); }\n"
                                           "}\n"
                                           "fn one(a: bool) {\n"
                                           "    if a { use crate::seps::context as run; run(); }\n"
                                           "    else { use crate::seps::field as run; }\n"
                                           "}\n"},
                            {"src/seps.rs", "pub fn context() {}\npub fn field() {}\n"}});
    for (const std::string target : {"context", "field"}) {
        EXPECT_TRUE(has(all, "src/lib.rs:pick -calls[resolved]-> src/seps.rs:" + target)) << all;
    }
    EXPECT_TRUE(has(all, "src/lib.rs:one -calls[resolved]-> src/seps.rs:context")) << all;
    EXPECT_FALSE(has(all, "src/lib.rs:one -calls[resolved]-> src/seps.rs:field")) << all;
}

TEST(RustNames, AUseInAFunctionHidesAnItemAround) {
    const auto all = edges({{"src/lib.rs", "#[cfg(test)]\nmod tests {\n"
                                           "    fn symlink(a: &str) {\n"
                                           "        use std::os::unix::fs::symlink;\n"
                                           "        symlink(a);\n"
                                           "    }\n"
                                           "    fn link() { symlink(\"a\"); }\n"
                                           "}\n"}});
    EXPECT_EQ(all.find("tests::symlink -calls"), std::string::npos) << all;
    EXPECT_TRUE(has(all, "src/lib.rs:tests::link -calls[resolved]-> src/lib.rs:tests::symlink"))
        << all;
}

TEST(RustNames, AnotherFilesTestsModuleIsAnotherModule) {
    const auto all = edges(
        {{"src/lib.rs", "mod a;\nmod b;\n"},
         {"src/a.rs",
          "#[cfg(test)]\nmod tests {\n    type Result<T> = std::result::Result<T, u8>;\n"
          "    fn ignore() {}\n}\n"},
         {"src/b.rs", "#[cfg(test)]\nmod tests {\n"
                      "    #[ignore]\n    fn run() -> Result<String, u8> { ignore(); todo!() }\n"
                      "}\n"}});
    EXPECT_EQ(all.find("src/b.rs:tests::run -"), std::string::npos) << all;
    EXPECT_EQ(all.find("-> src/a.rs:tests"), std::string::npos) << all;
}

TEST(RustNames, AnItemOfAModuleIsNotInViewAroundIt) {
    const auto all =
        edges({{"src/lib.rs", "pub struct Walk { filter: Option<Filter> }\n"
                              "struct Filter(fn(u8) -> bool);\n"
                              "impl Walk {\n    fn skip(&self) {\n"
                              "        if let Some(Filter(filter)) = &self.filter { filter(1); }\n"
                              "    }\n}\n"
                              "mod tests { fn filter() {} fn run() { filter(); } }\n"}});
    EXPECT_EQ(all.find("Walk::skip -calls"), std::string::npos) << all;
    EXPECT_TRUE(has(all, "src/lib.rs:tests::run -calls[resolved]-> src/lib.rs:tests::filter"))
        << all;
}

// ripgrep's `use regex_syntax::Parser;` beside its own `flags::Parser`.
TEST(RustNames, ATypeOfAnotherCrateLendsNoMemberOfANamesake) {
    const auto found = edges(
        {{"src/parse.rs", "pub struct Parser;\nimpl Parser {\n"
                          "  pub fn new() -> Parser { Parser }\n  pub fn parse(&self) {}\n}\n"},
         {"src/other.rs", "pub struct Other;\nimpl Other { pub fn parse(&self) {} }\n"},
         {"src/lib.rs", "mod parse;\nmod other;\nmod tests {\n  use regex_syntax::Parser;\n"
                        "  fn run() { Parser::new().parse(); }\n"
                        "  fn typed(p: Parser) { p.parse(); }\n}\n"}});
    EXPECT_FALSE(has(found, "calls[resolved]-> src/parse.rs:Parser::parse")) << found;
    EXPECT_FALSE(has(found, "calls[heuristic]-> src/parse.rs:Parser::parse")) << found;
}

// ripgrep's `flags/mod.rs`: a module whose files are private and whose `pub use`
// is what the crate sees.
TEST(RustNames, APubUseShowsTheNameOfAnotherModule) {
    const std::string other = "pub struct Low;\npub struct Args;\n"
                              "impl Low { pub fn stdout(&self) {} }\n";
    const auto facade = [&](const std::string& use) {
        return edges({{"src/main.rs", "mod flags;\nuse crate::flags::{Args, Third};\n"
                                      "fn run(a: &Args) { a.stdout(); }\n"},
                      {"src/flags/mod.rs", use + "\nmod args;\nmod low;\n"},
                      {"src/flags/args.rs", "pub struct Args;\npub struct Own;\n"
                                            "impl Args { pub fn stdout(&self) {} }\n"},
                      {"src/flags/low.rs", other}});
    };
    const std::string edge = "src/main.rs:run -calls[resolved]-> src/flags/args.rs:Args::stdout";
    for (const char* use : {"pub(crate) use crate::flags::{\n    args::Args, // ours\n"
                            "    low::{Low, Other},\n};",
                            "pub use self::args::Args;", "pub use args::*;"}) {
        SCOPED_TRACE(use);
        const auto all = facade(use);
        EXPECT_TRUE(has(all, edge)) << all;
    }
    // Its own use of the name shows nothing; nor does a new name say whose it was.
    for (const char* use : {"use self::args::Args;", "pub use self::args::Own as Args;"}) {
        SCOPED_TRACE(use);
        const auto all = facade(use);
        EXPECT_FALSE(has(all, edge)) << all;
    }
}

} // namespace
