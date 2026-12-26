// The items a Rust macro is given: which calls are read as if they were not there, what is
// then defined, and that a text no plain list of items is left as tokens.
#include "analysis/extract/facts_dump.hpp"
#include "analysis/extract/file_facts.hpp"
#include "analysis/extract/rust_macro_names.hpp"
#include "analysis/parse/interactive_tree.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "engine/core/arena.hpp"
#include "engine/core/error.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ulsp::analysis;
namespace modifier = extract::modifier;

/// The definitions of `text`, as `kind qualified::name`, a line each; `?` before one a macro is
/// given.
std::string defined(std::string_view text) {
    const auto f = test::extract("rust", text);
    std::string out;
    for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
        out += (f.defs.modifiers[d] & modifier::given) != 0 ? "?" : "";
        out += extract::to_string(f.defs.kind[d]);
        out += " " + std::string(f.str(f.defs.qualified_name[d])) + "\n";
    }
    return out;
}

TEST(RustGivenItems, WhatACallHoldsIsDefinedWhereTheCallStands) {
    EXPECT_EQ(defined("cfg_net! {\n"
                      "    /// Opens a socket.\n"
                      "    pub fn connect(addr: &str) -> u32 { addr.len() as u32 }\n"
                      "    pub struct Socket { pub fd: u32 }\n"
                      "    impl Socket { fn close(&self) {} }\n"
                      "}\n"
                      "pub fn dial() {}\n"),
              "?function connect\n?struct Socket\nfield Socket::fd\nmethod Socket::close\n"
              "function dial\n");
    // Any brackets, and a path to the macro.
    EXPECT_EQ(defined("a::b!(fn f() {});\nc![const N: u8 = 1;];\n"), "?function f\n?constant N\n");
    // The grammar knows lazy_static!'s own word.
    EXPECT_EQ(defined("lazy_static! { static ref A: u8 = 1; }\n"), "?constant A\n");
    // In a module, an `impl`, a trait, an `extern` block: of what stands around the call.
    EXPECT_EQ(defined("mod m { cfg! { fn f() {} } }\n"), "module m\n?function m::f\n");
    EXPECT_EQ(defined("struct S;\nimpl S { cfg! { pub fn f(&self) {} const N: u8 = 1; } }\n"),
              "struct S\n?method S::f\n?constant S::N\n");
    EXPECT_EQ(defined("trait T { cfg! { fn f(&self); } }\n"), "interface T\n?method T::f\n");
    EXPECT_EQ(defined("extern \"C\" { cfg! { fn f(); } }\n"), "?function f\n");
    // And what such a block holds is the module's, so it is given with the block.
    EXPECT_EQ(defined("cfg! { extern \"C\" { pub fn f(); static A: u8; } fn g() {} }\n"),
              "?function f\n?constant A\n?function g\n");
    // A call in a call, and a module in one.
    EXPECT_EQ(defined("a! { b! { fn f() {} } mod m { c! { fn g() {} } fn h() {} } }\n"),
              "?function f\n?module m\n?function m::g\nfunction m::h\n");
}

TEST(RustGivenItems, ATextThatIsNoListOfItemsIsLeftAsTokens) {
    for (const std::string_view text : {
             "bitflags! { pub struct Flags: u32 { const A = 1; } }",
             "mock! { pub Foo {} impl Foo { fn f(&self); } }",
             "proptest! { fn f(x in 0..10) {} }",
             "cfg_if! { if #[cfg(unix)] { fn f() {} } else { fn f() {} } }",
             "table! { users { id -> Integer, } }",
             // One statement among items is enough, and a broken item.
             "m! { fn f() {} let x = 1; }",
             "m! { fn f() {} f(); }",
             "m! { fn f() {} fn g( }",
             "m! { fn f() }",
             // A method, or a signature, of nothing: what a macro of its own makes one of.
             "methods! { fn f(&self) {} }",
             "dispatch! { fn f(a: u8); }",
             "impl S { m! { struct Inner; } }",
             // Nothing is given.
             "m! {}",
             "m! { other!(1); }",
             "m!(1, 2);",
             // In a function a call may stand for statements, or for a value.
             "const _: () = { let x = quote! { struct A; }; };",
         }) {
        const auto found = defined(text);
        EXPECT_EQ(found.find('?'), std::string::npos) << text << "\n" << found;
        EXPECT_EQ(found.find(" f\n"), std::string::npos) << text << "\n" << found;
    }
    EXPECT_EQ(defined("fn run() { m! { fn f() {} } }\n"), "function run\n");
}

TEST(RustGivenItems, PlacesAreTheTextsAndTheMacroIsStillUsed) {
    const std::string text = "mod a;\n/* \xC3\xA9\xF0\x9F\x98\x80 */ cfg_net! {\n"
                             "    // Not of it.\n\n"
                             "    /// Opens \xF0\x9F\x98\x80.\n"
                             "    pub fn connect() { helper() }\n"
                             "}\n"
                             "fn helper() {}\n";
    const auto f = test::extract("rust", text);
    const auto slice = [&](extract::Span at) {
        return std::string_view(text).substr(at.begin, at.end - at.begin);
    };
    const auto connect = test::find_def(f, "connect");
    ASSERT_NE(connect, extract::kNone);
    EXPECT_EQ(slice(f.defs.range[connect].bytes), "pub fn connect() { helper() }");
    EXPECT_EQ(slice(f.defs.name_range[connect].bytes), "connect");
    EXPECT_EQ(slice(f.defs.doc[connect]), "/// Opens \xF0\x9F\x98\x80.");
    EXPECT_EQ(f.defs.range[connect].start_line, 5U);
    EXPECT_FALSE(f.syntax_errors);

    std::string refs;
    for (std::uint32_t r = 0; r < f.refs.size(); ++r) {
        refs += std::string(extract::to_string(f.refs.context[r])) + " " +
                std::string(slice(f.refs.range[r].bytes)) +
                (f.refs.guarded[r] != 0 ? " guarded" : "") +
                (f.refs.enclosing[r] == connect ? " in connect\n" : "\n");
    }
    EXPECT_EQ(refs, "macro cfg_net\ncall helper in connect\n");

    ASSERT_EQ(f.given->size(), 1U);
    EXPECT_EQ(f.str(f.given->macro[0]), "cfg_net");
    EXPECT_EQ(f.given->around(f.defs.range[connect].bytes.begin), 0U);
    EXPECT_EQ(f.given->around(static_cast<std::uint32_t>(text.find("fn helper"))), extract::kNone);
}

TEST(RustGivenItems, AnAttributeOfTheCallIsOfAllItsItems) {
    const auto f = test::extract("rust", "#[cfg(unix)]\n#[allow(x)]\nm! {\n fn f() {}\n fn g() {}\n"
                                         " use a::b;\n n! { fn h() {} }\n}\nfn after() {}\n"
                                         "#[allow(x)]\nm! { fn i() {} }\n");
    for (const std::string_view name : {"f", "g", "h"}) {
        const auto row = test::find_def(f, name);
        ASSERT_NE(row, extract::kNone) << name;
        EXPECT_NE(f.defs.modifiers[row] & modifier::conditional, 0U) << name;
    }
    for (const std::string_view name : {"after", "i"}) {
        EXPECT_EQ(f.defs.modifiers[test::find_def(f, name)] & modifier::conditional, 0U) << name;
    }
    ASSERT_EQ(f.imports.size(), 1U);
    EXPECT_EQ(f.imports.conditional[0], extract::Imports::kConditional | extract::Imports::kGiven);
}

TEST(RustGivenItems, WhatAMacroHandsOnItsRulesSay) {
    struct Rules {
        std::string_view text;
        std::string_view said;
    };

    constexpr auto on = extract::kRustHandsOn;
    constexpr auto built = extract::kRustHandsOnBuilt;
    for (const auto& [text, said] : std::vector<Rules>{
             {"($($item:item)*) => { $( $item )* }", on},
             {"($($t:tt)*) => { $($t)* }", on},
             {"($item:item) => { $item }", on},
             {"($($item:item)*) => { $( #[doc(hidden)] $item )* }", on},
             {"($($item:item)*) => { $( #[cfg_attr(docsrs, doc(cfg(unix)))] $item )* }", on},
             {"($($i:item)*) => { fn mine() { a(); } $($i)* use b::c; }", on},
             {"() => {}; ($($i:item)+) => { $($i)+ }", on},
             {"($($item:item)*) => { $( #[cfg(feature = \"net\")] $item )* }", built},
             {"($($i:item)*) => { $( #[cfg(unix)] #[cfg_attr(x, doc(y))] /* */ $i )* }", built},
             {"($($i:item)*) => { $( #[cfg_attr(x, cfg(unix))] $i )* }", built},
             {"($($i:item)*) => { #[cfg(unix)] $($i)* }", built},
             {"(#![$meta:meta] $($i:item)*) => { $( #[cfg($meta)] $i )* }", built},
             {"(#![$meta:meta] $($i:item)*) => { $( #[$meta] $i )* }", built},
             {"($($i:item)*) => { $($i)* }; ($($i:item)*) => { $( #[cfg(unix)] $i )* }", built},
             // Dropped, moved, handed to another macro, written twice, taken apart.
             {"($($i:item)*) => {}", ""},
             {"($($i:item)*) => { mod inner { $($i)* } }", ""},
             {"($($i:item)*) => { const _: () = { $($i)* }; }", ""},
             {"($($i:item)*) => { other! { $($i)* } }", ""},
             {"($($i:item)*) => { $($i)* $($i)* }", ""},
             {"($($i:item)*) => { $( pub $i )* }", ""},
             {"(fn $name:ident $($t:tt)*) => { fn $name $($t)* }", ""},
             {"($vis:vis $($i:item)*) => { $($i)* }", ""},
             {"($($e:expr),*) => { $($e)* }", ""},
             {"($($i:item)*) => { $($i)* }; ($($t:tt)*) => {}", ""},
             {"() => {}", ""},
         }) {
        const auto f = test::extract("rust", "macro_rules! m { " + std::string(text) + " }\n");
        ASSERT_EQ(f.defs.size(), 1U) << text;
        EXPECT_EQ(f.called_with(0), said) << text;
    }
}

TEST(RustGivenItems, NestedDeeperThanAnyoneWritesItStaysTokens) {
    const auto nested = [](int depth) {
        std::string text;
        for (int i = 0; i < depth; ++i) {
            text += "m! { fn f" + std::to_string(i) + "() {}\n";
        }
        for (int i = 0; i < depth; ++i) {
            text += "}\n";
        }
        return text;
    };
    EXPECT_EQ(defined(nested(2)), "?function f0\n?function f1\n");
    // As many levels as are read, however many there are: each is parsed once more.
    for (const int depth : {200, 20'000}) {
        const auto found = defined(nested(depth));
        EXPECT_EQ(std::count(found.begin(), found.end(), '\n'), 4) << found;
    }
}

/// The facts of `text` read off `tree`, which an editor's edits left.
std::string dumped(const TSTree* tree, std::string_view text) {
    const ulsp::core::ArenaScope scope;
    const auto facts = extract::extract_from_tree(test::language("rust"), tree, text,
                                                  {.registry = &parse::LanguageRegistry::builtin(),
                                                   .stop = {},
                                                   .scratch = scope.resource(),
                                                   .skip = {}});
    return extract::dump(facts.value(), text);
}

// A method typed into a call, a key at a time: broken most of the time, and tokens then.
TEST(RustGivenItems, AnEditInsideACallLeavesWhatAFreshParseDoes) {
    const auto* const rust = test::language("rust").ts_language();
    const std::string before = "struct S;\ncfg_net! {\n    impl S {\n";
    const std::string after = "        fn kept(&self) {}\n    }\n}\nfn below() { S.added(); }\n";
    const std::string typed = "        /// Doc.\n        pub fn added(&self) { self.kept() }\n";
    auto doc = parse::InteractiveTree::open(rust, before + after, {}, 1000).value();
    const auto check = [&] {
        const auto fresh = parse::parse(
            {.language = rust, .bytes = doc.text(), .old_tree = nullptr, .included_ranges = {}},
            {});
        ASSERT_EQ(dumped(doc.tree(), doc.text()), dumped(fresh.value().get(), doc.text()))
            << doc.text();
    };
    std::uint32_t incremental = 0;
    const auto apply = [&](std::size_t begin, std::size_t end, std::string_view text) {
        const auto kind = doc.apply({.begin = static_cast<std::uint32_t>(begin),
                                     .end = static_cast<std::uint32_t>(end),
                                     .replacement = std::string(text)},
                                    {});
        incremental += kind.value() == parse::ReparseKind::incremental ? 1U : 0U;
        check();
    };
    for (std::size_t i = 0; i < typed.size(); ++i) {
        apply(before.size() + i, before.size() + i, std::string_view(typed).substr(i, 1));
    }
    EXPECT_NE(dumped(doc.tree(), doc.text()).find("method S::added @"), std::string::npos);
    // The call's own bracket goes and comes back.
    const auto close = doc.text().find("}\nfn below");
    apply(close, close + 1, "");
    EXPECT_EQ(dumped(doc.tree(), doc.text()).find("S::added @"), std::string::npos);
    apply(close, close, "}");
    apply(before.size(), before.size() + typed.size(), "");
    EXPECT_EQ(doc.text(), before + after);
    EXPECT_GT(incremental, 0U) << "every reparse was full";
}

} // namespace
