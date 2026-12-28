// The items a Rust macro is given, resolved: certain as far as the rules of the macro say that
// it writes them where the call stands, candidates where nobody here knows them.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

const std::string kApp = "[package]\nname = \"app\"\nedition = \"2021\"\n";
const std::string kOn = "macro_rules! on { ($($i:item)*) => { $( #[doc(hidden)] $i )* } }\n";
const std::string kNet =
    "macro_rules! cfg_net { ($($i:item)*) => { $( #[cfg(feature = \"net\")] $i )* } }\n";
const std::string kNone = "macro_rules! on { ($($i:item)*) => {} }\n";
const std::string kDrop = "macro_rules! drop_it { ($($i:item)*) => {} }\n";

std::string edges(Files files) {
    files.emplace("Cargo.toml", kApp);
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

struct Case {
    Files files;
    std::string want; // a line of the edges; `!` first: no part of them
};

void check(const std::vector<Case>& cases) {
    for (const auto& c : cases) {
        std::string trace = c.want;
        for (const auto& [path, text] : c.files) {
            trace += "\n--- " + path + "\n" + text;
        }
        SCOPED_TRACE(trace);
        const auto found = edges(c.files);
        if (c.want.starts_with("!")) {
            EXPECT_EQ(found.find(c.want.substr(1)), std::string::npos) << found;
        } else {
            EXPECT_NE(found.find(c.want + "\n"), std::string::npos) << found;
        }
    }
}

const std::string kItems = "{\n pub fn connect() { helper() }\n}\n"
                           "fn helper() {}\npub fn dial() { connect() }\n";
const std::string kForeign = "{\n extern \"C\" { pub fn connect(); }\n}\n"
                             "pub fn dial() { unsafe { connect() } }\n";
/// It may have any name, which a build without the item means then.
const std::string kUnseen = "use dep::*;\n";
const std::string kInto = "src/lib.rs:dial -calls[resolved]-> src/lib.rs:connect";
const std::string kIntoMaybe = "src/lib.rs:dial -calls_candidate[heuristic of 1]-> "
                               "src/lib.rs:connect";
const std::string kOut = "src/lib.rs:connect -calls[resolved]-> src/lib.rs:helper";
const std::string kOutMaybe = "src/lib.rs:connect -calls_candidate[heuristic of 1]-> "
                              "src/lib.rs:helper";

TEST(RustGivenItemsResolved, AreCertainWhereTheMacroWritesThemInPlace) {
    check({
        {{{"src/lib.rs", kOn + "on! " + kItems}}, kInto},
        {{{"src/lib.rs", kOn + "on! " + kItems}}, kOut},
        // Under an `#[cfg]` of the macro's, as under one of their own.
        {{{"src/lib.rs", kNet + "cfg_net! " + kItems}}, kInto},
        {{{"src/lib.rs", kNet + kUnseen + "cfg_net! " + kItems}}, kIntoMaybe},
        {{{"src/lib.rs", kNet + "cfg_net! " + kItems}}, kOut},
        {{{"src/lib.rs", kOn + kUnseen + "#[cfg(unix)]\non! " + kItems}}, kIntoMaybe},
        // What an `extern` block declares is an item of the module as well.
        {{{"src/lib.rs", kOn + "on! " + kForeign}}, kInto},
        {{{"src/lib.rs", kNet + kUnseen + "cfg_net! " + kForeign}}, kIntoMaybe},
        // Nobody here knows what becomes of them.
        {{{"src/lib.rs", "other! " + kItems}}, kIntoMaybe},
        {{{"src/lib.rs", "other! " + kItems}}, kOutMaybe},
        {{{"src/lib.rs", kDrop + "drop_it! " + kItems}}, kIntoMaybe},
        // `other!` is given what `on!` is, and says what becomes of it.
        {{{"src/lib.rs", kOn + "on! { other! {\n pub fn connect() { helper() }\n} }\n"
                               "fn helper() {}\npub fn dial() { connect() }\n"}},
         kOutMaybe},
        {{{"src/lib.rs", kOn + "other! { on! {\n pub fn connect() { helper() }\n} }\n"
                               "fn helper() {}\npub fn dial() { connect() }\n"}},
         kIntoMaybe},
        {{{"src/lib.rs", kOn + kNet +
                             "on! { cfg_net! {\n pub fn connect() { helper() }\n} }\n"
                             "fn helper() {}\npub fn dial() { connect() }\n"}},
         kOut},
        // Of two that have the name, the last one above the call.
        {{{"src/lib.rs", kNone + kOn + "on! " + kItems}}, kInto},
        {{{"src/lib.rs", kOn + kNone + "on! " + kItems}}, kIntoMaybe},
        // The call is still a use of the macro.
        {{{"src/lib.rs", kOn + "mod m { on! { fn f() {} } }\n"}},
         "src/lib.rs:m -calls[resolved]-> src/lib.rs:on"},
    });
}

TEST(RustGivenItemsResolved, TheMacroIsFoundWhereverItIs) {
    const auto by = [](const std::string& call, const std::string& top, const std::string& there) {
        return Files{{"src/lib.rs", top}, {"src/m.rs", there}, {"src/a.rs", call + kItems}};
    };
    const std::string into = "src/a.rs:dial -calls[resolved]-> src/a.rs:connect";
    check({
        {by("on! ", "#[macro_use]\nmod m;\nmod a;\n", kOn), into},
        {by("on! ", "mod m;\nmod a;\n", kOn), "!" + into},
        {by("use crate::m::on;\non! ", "mod m;\nmod a;\n", kOn + "pub(crate) use on;\n"), into},
        {by("crate::on! ", "mod m;\nmod a;\n", "#[macro_export]\n" + kOn), into},
        {by("crate::m::on! ", "mod m;\nmod a;\n", kOn + "pub(crate) use on;\n"), into},
        // Two that a `cfg` picks one of.
        {by("on! ", "#[macro_use]\nmod m;\nmod a;\n", "#[cfg(unix)]\n" + kOn), "!" + into},
        // std's, and pin-project-lite's.
        {by("thread_local! ", "mod a;\n", ""), into},
        {by("std::thread_local! ", "mod a;\n", ""), into},
        {by("loom::thread_local! ", "mod a;\n", ""), "!" + into},
        {by("use loom::thread_local;\nthread_local! ", "mod a;\n", ""), "!" + into},
        {by("use pin_project_lite::pin_project;\npin_project! ", "mod a;\n", ""), into},
        {by("pin_project_lite::pin_project! ", "mod a;\n", ""), into},
        {by("::pin_project_lite::pin_project! ", "mod a;\n", ""), into},
        {by("mine::pin_project_lite::pin_project! ", "mod a;\n", ""), "!" + into},
        {by("extern crate lazy_static;\nlazy_static! ", "mod a;\n", ""), into},
        {by("extern crate mine as lazy_static;\nlazy_static! ", "mod a;\n", ""), "!" + into},
        {by("#[cfg(loom)]\nuse loom::thread_local;\n#[cfg(not(loom))]\n"
            "use std::thread_local;\nthread_local! ",
            "mod a;\n", ""),
         "!" + into},
        {by("use mine::pin_project;\npin_project! ", "mod a;\n", ""), "!" + into},
        {by("thread_local! ", "#[macro_use]\nmod m;\nmod a;\n",
            "macro_rules! thread_local { ($($t:tt)*) => {} }\n"),
         "!" + into},
    });
}

TEST(RustGivenItemsResolved, ModulesAndUsesAreFollowed) {
    const std::string found = "src/lib.rs:run -calls[resolved]-> src/net.rs:connect";
    const std::string maybe = "src/lib.rs:run -calls_candidate[heuristic of 1]-> "
                              "src/net.rs:connect";
    const auto net = [](const std::string& macro, const std::string& call,
                        const std::string& path) {
        return Files{{"src/lib.rs", macro + call + "fn run() { " + path + "() }\n"},
                     {"src/net.rs", "pub fn connect() {}\n"}};
    };
    check({
        {net(kOn, "on! { pub mod net; }\n", "crate::net::connect"), found},
        {net(kOn, "on! { pub mod net; pub use net::connect; }\n", "connect"), found},
        {net(kNet, "cfg_net! { pub mod net; }\n", "crate::net::connect"), found},
        {net(kNet, "mod net;\ncfg_net! { use net::connect; }\n", "connect"), found},
        {net(kNet, "use dep::*;\ncfg_net! { pub mod net; }\n", "crate::net::connect"), maybe},
        {net(kNet, "use dep::*;\nmod net;\ncfg_net! { use net::connect; }\n", "connect"), maybe},
        {net("", "mod net;\nother! { use net::connect; }\n", "connect"), maybe},
        // One an item of the file's own stands beside: either may be meant.
        {{{"src/lib.rs",
           kNet + "cfg_net! { fn f() {} }\n#[cfg(x)]\nfn f() {}\nfn run() { f() }\n"}},
         "!run -calls[resolved]"},
    });
}

TEST(RustGivenItemsResolved, AFileImportsTheLastModuleThatIsCertain) {
    const auto files = [](const std::string& beside) {
        return Files{
            {"src/lib.rs", "pub mod io;\nmod a;\n"},
            {"src/io.rs", kNet + beside + "cfg_net! { mod copy; pub use self::copy::copy; }\n"},
            {"src/io/copy.rs", "pub fn copy() {}\n"},
            {"src/a.rs", "use crate::io::copy;\nfn run() { copy(); }\n"}};
    };
    const auto in_crate = [](const std::string& beside) {
        return Files{{"src/lib.rs", kNet + beside + "cfg_net! { mod net; }\nmod a;\n"},
                     {"src/net.rs", "pub fn dial() {}\n"},
                     {"src/a.rs", "use crate::net::dial;\n"}};
    };
    check({
        {files(""), "src/a.rs -imports[resolved]-> src/io/copy.rs"},
        {files("pub use dep::*;\n"), "src/a.rs -imports[resolved]-> src/io.rs"},
        {files("pub use dep::*;\n"), "!src/a.rs -imports[resolved]-> src/io/copy.rs"},
        {files("pub use dep::*;\n"), "!src/a.rs -imports[resolved]-> src/lib.rs"},
        {in_crate(""), "src/a.rs -imports[resolved]-> src/net.rs"},
        {in_crate("pub use dep::*;\n"), "!src/a.rs -imports"},
    });
}

TEST(RustGivenItemsResolved, MethodsAndFieldsAreTheTypes) {
    const std::string use = "pub fn run(s: &Socket) { s.close(); let _ = s.fd; }\n";
    const auto with = [&](const std::string& macro, const std::string& call) {
        return Files{{"src/lib.rs", macro + call +
                                        "! {\n pub struct Socket { pub fd: u32 }\n"
                                        " impl Socket { pub fn close(&self) {} }\n}\n" +
                                        use}};
    };
    const std::string close = "src/lib.rs:run -calls[resolved]-> src/lib.rs:Socket::close";
    const std::string fd = "src/lib.rs:run -reads[resolved]-> src/lib.rs:Socket::fd";
    check({
        {with(kOn, "on"), close},
        {with(kOn, "on"), fd},
        {with("", "other"), "!run -calls[resolved]"},
        {with("", "other"), "!run -reads[resolved]"},
        // In the `impl` itself.
        {{{"src/lib.rs", kOn +
                             "pub struct Socket;\nimpl Socket { on! { pub fn close(&self) {} } }\n"
                             "pub fn run(s: &Socket) { s.close(); }\n"}},
         close},
    });
}

TEST(RustGivenItemsResolved, WhatAnUnknownMacroIsGivenOverridesNothingForCertain) {
    const auto with = [](const std::string& macro, const std::string& call) {
        return Files{{"src/lib.rs", "pub trait Area { fn area(&self); }\npub struct S;\n" + macro +
                                        call + "! { impl Area for S { fn area(&self) {} } }\n"}};
    };
    const std::string from = "src/lib.rs:S::area -overrides";
    check({
        {with(kOn, "on"), from + "[resolved]-> src/lib.rs:Area::area"},
        {with("", "other"), "!" + from + "[resolved]"},
        {with(kOn, "on"), "src/lib.rs:S -extends[resolved]-> src/lib.rs:Area"},
        {with("", "other"), "!extends[resolved]"},
    });
}

/// The edges after `second` replaced the files of `first`, which must be those of a graph that
/// never saw `first`.
void after_save(const Files& first, const Files& second) {
    Files before = first;
    before.emplace("Cargo.toml", kApp);
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, before);
    for (const auto& [path, text] : second) {
        test::feed(g, path, text);
    }
    g.settle();
    Files whole = before;
    for (const auto& [path, text] : second) {
        whole[path] = text;
    }
    EXPECT_NE(test::reference_edges(g), edges(before)) << "the save changes nothing";
    EXPECT_EQ(test::reference_edges(g), edges(whole));
}

TEST(RustGivenItemsResolved, ASaveOfTheMacroOrTheCallIsSeen) {
    const Files files{{"src/lib.rs", "#[macro_use]\nmod m;\nmod a;\nmod b;\n"},
                      {"src/m.rs", kOn + kNet},
                      {"src/a.rs", "pub use dep::*;\non! {\n pub fn connect() {}\n pub struct S;\n"
                                   " impl S { pub fn go(&self) {} }\n}\n"},
                      {"src/b.rs", "use crate::a::{connect, S};\n"
                                   "fn dial(s: &S) { connect(); s.go(); }\n"}};
    // The macro's rules, its name, its place; the call's macro, and the call itself.
    after_save(files, {{"src/m.rs",
                        "macro_rules! on { ($($i:item)*) => { $( #[cfg(x)] $i )* } }\n" + kNet}});
    after_save(files, {{"src/m.rs", "macro_rules! on { ($($i:item)*) => {} }\n" + kNet}});
    after_save(files, {{"src/m.rs", kNet}});
    after_save(files, {{"src/lib.rs", "mod a;\nmod b;\n#[macro_use]\nmod m;\n"}});
    after_save(files, {{"src/a.rs", "other! {\n pub fn connect() {}\n pub struct S;\n"
                                    " impl S { pub fn go(&self) {} }\n}\n"}});
    after_save(files, {{"src/a.rs", "pub fn connect() {}\npub struct S;\nother! {\n"
                                    " impl S { pub fn go(&self) {} }\n}\n"}});
    after_save(files, {{"src/a.rs", "on! {\n pub fn connect() {}\n pub struct S;\n"
                                    " impl S { pub fn go(&self) {} }\n"}}); // half typed
    // The macro and one of its name change places around the call.
    const std::string call = "on! {\n pub fn connect() {}\n}\n";
    after_save({{"src/lib.rs", kOn + call + kNone + "mod b;\n"},
                {"src/b.rs", "fn dial() { crate::connect() }\n"}},
               {{"src/lib.rs", kNone + call + kOn + "mod b;\n"}});
    after_save({{"src/lib.rs", kOn + call + kNone + "mod b;\n"},
                {"src/b.rs", "fn dial() { crate::connect() }\n"}},
               {{"src/lib.rs", kOn + kNone + call + "mod b;\n"}});
}

} // namespace
