// What many ways lead to is looked at once, not once a way, and what one name is asked for is
// not looked for among all the others: Rust modules, included headers, the names of a file.
// Counted in steps (steps.hpp).
#include "analysis/resolve/resolver.hpp"
#include "steps.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>

namespace {

using namespace ulsp::analysis;

using Files = std::map<std::string, std::string>;

constexpr int kFew = 250;

std::shared_ptr<const resolve::FactsSource> facts(const std::string& language,
                                                  const std::string& text) {
    return resolve::in_memory(
        std::make_shared<const extract::FileFacts>(test::extract(language, text)));
}

/// What the imports and references of `files` cost to look up, their extraction left out.
std::uint64_t steps_to_resolve(const std::string& language, const Files& files) {
    resolve::Resolver resolver{parse::LanguageRegistry::builtin()};
    for (const auto& [path, text] : files) {
        (void)resolver.upsert(path, facts(language, text));
    }
    const auto taken = ulsp::test::steps_of([&] { resolver.resolve([](auto, auto) {}); });
    EXPECT_TRUE(resolver.cut_short().empty());
    return taken;
}

std::string repeated(int n, const std::function<std::string(int)>& one) {
    std::string out;
    for (int i = 0; i < n; ++i) {
        out += one(i);
    }
    return out;
}

/// `mod a;` and `mod a { .. }` side by side, `depth` times one in the other.
std::string both_forms(int depth) {
    return repeated(depth, [](int) { return "mod a;\nmod a {\n"; }) +
           repeated(depth, [](int) { return "}\n"; });
}

// An `#[cfg]` keeps one of the two forms, so either may lead on, and at each level both lead to
// the same modules: twice the ways a level, and a level more is a module or two more.
TEST(ResolveWays, RustModulesOfBothForms) {
    const auto cost = [](int depth, bool from_above) {
        Files files{{"src/lib.rs", both_forms(depth) + "fn g() {}\n"}};
        std::string dir = "src/";
        for (int level = 1; level <= depth; ++level) {
            files[dir + "a.rs"] = both_forms(depth - level) + (level == depth ? "mod z;\n" : "");
            dir += "a/";
        }
        const auto path =
            from_above ? "crate::" : repeated(depth + 1, [](int) { return "super::"; });
        files[dir + "z.rs"] = "fn f() { " + path + "g(); }\n";
        return static_cast<double>(steps_to_resolve("rust", files));
    };
    for (const bool from_above : {true, false}) {
        const auto shallow = cost(7, from_above);
        EXPECT_GT(shallow, 0);
        EXPECT_LE(cost(14, from_above), 32 * shallow) << (from_above ? "crate::" : "super::");
    }
}

// Every `#if` of the root is one more way to each header below, and none has all the ways
// before it to look through.
TEST(ResolveWays, HeadersIncludedUnderManyIfs) {
    const auto cost = [](int n) {
        return steps_to_resolve(
            "cpp",
            {{"main.cpp", repeated(n, [](int) { return "#if X\n#include \"o.hpp\"\n#endif\n"; }) +
                              "int f() { return g(); }\n"},
             {"o.hpp", "#pragma once\n#include \"p.hpp\"\n"},
             {"p.hpp", "#pragma once\nint g();\n"}});
    };
    EXPECT_LE(ulsp::test::growth(cost, kFew), ulsp::test::linear);
}

TEST(ResolveWays, HeadersInAChainThatAllIncludeOne) {
    const auto cost = [](int n) {
        const auto header = [](int i) { return "h" + std::to_string(i) + ".hpp"; };
        Files files{{"main.cpp", "#include \"h0.hpp\"\nint f() { return g(); }\n"},
                    {"p.hpp", "#pragma once\nint g();\n"},
                    {header(n), "#pragma once\n"}};
        for (int i = 0; i < n; ++i) {
            files[header(i)] =
                "#pragma once\n#include \"p.hpp\"\n#include \"" + header(i + 1) + "\"\n";
        }
        return steps_to_resolve("cpp", files);
    };
    EXPECT_LE(ulsp::test::growth(cost, kFew), ulsp::test::linear);
}

TEST(ResolveWays, InlineNamespacesOfOneNamespace) {
    const auto cost = [](int n) {
        return steps_to_resolve("cpp", {{"main.cpp", repeated(n, [](int i) {
                                                         return "inline namespace n" +
                                                                std::to_string(i) + " {}\n";
                                                     }) + "void g();\nvoid f() { g(); }\n"}});
    };
    EXPECT_LE(ulsp::test::growth(cost, kFew), ulsp::test::linear);
}

/// What it costs to take in `text` as "a" once `before` is there.
std::uint64_t steps_to_take_in(const std::string& language, const Files& before,
                               const std::string& text) {
    resolve::Resolver resolver{parse::LanguageRegistry::builtin()};
    for (const auto& [path, old] : before) {
        (void)resolver.upsert(path, facts(language, old));
    }
    const auto read = facts(language, text);
    return ulsp::test::steps_of([&] { (void)resolver.upsert("a", read); });
}

// Which class an extension is written on, an import of the file may say.
TEST(ResolveWays, ExtensionsWrittenOnImportedNames) {
    const auto cost = [](int n) {
        const auto name = [](int i) { return "T" + std::to_string(i); };
        return steps_to_take_in(
            "kotlin", {}, "package q\n" + repeated(n, [&](int i) {
                              return "import p.S as " + name(i) + "\n";
                          }) + repeated(n, [&](int i) { return "fun " + name(i) + ".g() {}\n"; }));
    };
    EXPECT_LE(ulsp::test::growth(cost, kFew), ulsp::test::linear);
}

// As many files come as there are that import something of their name: the imports of each
// that waits are resolved for all of them at once.
TEST(ResolveWays, NewFilesOfANameThatManyImport) {
    const auto cost = [](int n) {
        resolve::Resolver resolver{parse::LanguageRegistry::builtin()};
        const auto user = facts("typescript", "import { f } from './index';\nf();\n");
        const auto index = facts("typescript", "export function g() {}\n");
        for (int i = 0; i < n; ++i) {
            (void)resolver.upsert("use" + std::to_string(i) + "/a.ts", user);
        }
        resolver.resolve([](auto, auto) {});
        const auto before = resolver.files_resolved();
        const auto taken = ulsp::test::steps_of([&] {
            for (int i = 0; i < n; ++i) {
                (void)resolver.upsert("new" + std::to_string(i) + "/index.ts", index);
            }
            resolver.resolve([](auto, auto) {});
        });
        EXPECT_EQ(resolver.files_resolved() - before, static_cast<std::uint64_t>(n));
        return taken;
    };
    EXPECT_LE(ulsp::test::growth(cost, kFew), ulsp::test::linear);
}

// A file saved gives up its names first: one it has many times, and another file too.
TEST(ResolveWays, OneNameDefinedOverAndOver) {
    const auto cost = [](int n) {
        const auto text = repeated(n, [](int) { return "def g(): pass\n"; });
        return steps_to_take_in("python", {{"a", text}, {"b", text}}, text + "def f(): pass\n");
    };
    EXPECT_LE(ulsp::test::growth(cost, kFew), ulsp::test::linear);
}

} // namespace
