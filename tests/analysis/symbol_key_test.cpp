// ADR 0009: the symbol key has no range. Moving a definition keeps its key;
// renaming, re-kinding or reordering overloads does not.
#include "analysis/extract/symbol_key.hpp"
#include "analysis/index/symbol_table.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <set>
#include <string>

namespace {

using namespace ulsp::analysis;
using extract::DefKind;
using extract::SymbolKey;

constexpr std::string_view kSource = "class Greeter {\n"
                                     "  greet(name) {\n"
                                     "    return helper(name);\n"
                                     "  }\n"
                                     "}\n"
                                     "\n"
                                     "function helper(x) {\n"
                                     "  return x;\n"
                                     "}\n";

std::string key_of(const extract::FileFacts& f, std::string_view qualified) {
    const auto keys = extract::symbol_keys("src/greeter.js", f);
    const auto i = test::find_def(f, qualified);
    return i == extract::kNone ? std::string{} : keys.at(i).canonical();
}

TEST(SymbolKey, MovingAFunctionFortyLinesKeepsItsKey) {
    const auto before = test::extract("javascript", kSource);
    std::string moved(kSource);
    std::string padding;
    for (int i = 0; i < 40; ++i) {
        padding += "// filler line\n";
    }
    moved.insert(moved.find("function helper"), padding);
    const auto after = test::extract("javascript", moved);

    const auto b = test::find_def(before, "helper");
    const auto a = test::find_def(after, "helper");
    ASSERT_NE(b, extract::kNone);
    ASSERT_NE(a, extract::kNone);
    EXPECT_EQ(after.defs.range[a].start_line, before.defs.range[b].start_line + 40);
    EXPECT_EQ(key_of(after, "helper"), key_of(before, "helper"));
    EXPECT_EQ(key_of(after, "Greeter.greet"), key_of(before, "Greeter.greet"));
    const auto k = SymbolKey::make("src/greeter.js", "helper", DefKind::function, 0);
    EXPECT_EQ(k.canonical(), key_of(after, "helper"));
}

TEST(SymbolKey, IdentityChangesChangeTheKey) {
    const auto base = SymbolKey::make("a/b.py", "A.run", DefKind::method, 0);
    EXPECT_NE(base, SymbolKey::make("a/b.py", "A.walk", DefKind::method, 0));
    EXPECT_NE(base, SymbolKey::make("a/b.py", "A.run", DefKind::function, 0));
    EXPECT_NE(base, SymbolKey::make("a/b.py", "A.run", DefKind::method, 1));
    EXPECT_NE(base, SymbolKey::make("a/c.py", "A.run", DefKind::method, 0));
    // Fields cannot shift into each other.
    EXPECT_NE(SymbolKey::make("a", "b.c", DefKind::function, 0),
              SymbolKey::make("a.b", "c", DefKind::function, 0));
}

TEST(SymbolKey, HandleIsHashDerivedHex) {
    const auto k = SymbolKey::make("a/b.py", "A.run", DefKind::method, 0);
    const auto h = k.handle();
    ASSERT_EQ(h.size(), 7U);
    EXPECT_EQ(h.front(), '#');
    EXPECT_EQ(h.find_first_not_of("0123456789abcdef", 1), std::string::npos);
    EXPECT_EQ(k.handle(10).substr(0, 7), h);
    EXPECT_EQ(h, SymbolKey::make("a/b.py", "A.run", DefKind::method, 0).handle());
    EXPECT_THROW((void)k.handle(0), ulsp::core::InvariantError);
}

TEST(SymbolKey, RejectsNonRelativePaths) {
    EXPECT_THROW((void)SymbolKey::make("/abs/x.py", "f", DefKind::function, 0),
                 ulsp::core::InvariantError);
    EXPECT_THROW((void)SymbolKey::make("a\\x.py", "f", DefKind::function, 0),
                 ulsp::core::InvariantError);
    EXPECT_THROW((void)SymbolKey::make("C:/x.py", "f", DefKind::function, 0),
                 ulsp::core::InvariantError);
    EXPECT_THROW((void)SymbolKey::make("", "f", DefKind::function, 0), ulsp::core::InvariantError);
}

TEST(SymbolKey, KeysAreUniqueWithinEveryGoldenFixture) {
    namespace fs = std::filesystem;
    for (const auto& dir : fs::directory_iterator(ULSP_ANALYSIS_FIXTURES)) {
        if (dir.path().filename() == "search") {
            continue; // the search suite's corpus, not a language directory
        }
        for (const auto& file : fs::directory_iterator(dir.path())) {
            if (!file.is_regular_file() || file.path().string().ends_with(".facts.txt")) {
                continue; // resolve/ projects are keyed by the resolution goldens
            }
            SCOPED_TRACE(file.path().string());
            const auto source = test::read_file(file.path().string());
            const auto facts = test::extract(dir.path().filename().string(), source);
            std::set<std::string> seen;
            for (const auto& key : extract::symbol_keys(file.path().filename().string(), facts)) {
                EXPECT_TRUE(seen.insert(key.canonical()).second)
                    << "duplicate key " << key.canonical();
            }
        }
    }
}

TEST(SymbolKey, TheSymbolTableDerivesEveryKeyTheFactsDo) {
    // Overloads share a qualified name and kind: the ordinal tells them apart.
    const auto f = test::extract("cpp", "namespace a {\nint f(int);\nint f(double);\n"
                                        "struct S { int f(); };\n}\nint g();\n");
    index::SymbolTable table;
    table.add_file("src/other.cpp", test::extract("cpp", "int f();\n"), "", {});
    table.add_file("src/a.cpp", f, "", {});
    const auto keys = extract::symbol_keys("src/a.cpp", f);
    const auto rows = table.rows_of("src/a.cpp");
    ASSERT_EQ(rows.size(), keys.size());
    std::size_t i = 0;
    for (const auto r : rows) {
        EXPECT_EQ(table.key(r), keys[i]) << keys[i].canonical();
        ++i;
    }
}

TEST(SymbolKey, EveryDefinitionKindRoundTripsThroughItsNodeKind) {
    for (const auto d : {DefKind::function, DefKind::method, DefKind::class_, DefKind::interface,
                         DefKind::module, DefKind::type, DefKind::constant, DefKind::macro,
                         DefKind::variable, DefKind::field, DefKind::section}) {
        EXPECT_EQ(graph::def_kind(graph::node_kind(d)), d) << extract::to_string(d);
    }
    EXPECT_EQ(graph::def_kind(graph::NodeKind::file), std::nullopt);
}

} // namespace
