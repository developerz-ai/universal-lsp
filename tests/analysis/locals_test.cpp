// What a name means by its language's locals query (parse::LocalsIndex), through
// the captures docs/plugins/authoring.md lists under "`locals` captures".
#include "analysis/parse/locals.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;

struct Meaning {
    /// LocalsIndex::inner_definition, what extraction asks.
    bool inner = false;
    /// LocalsIndex::definition_site, what navigation asks.
    bool site = false;

    friend bool operator==(const Meaning&, const Meaning&) = default;
};

constexpr Meaning kMarked{.inner = true, .site = true};
constexpr Meaning kAnother{};

/// Whether the name after `@` in `text` means the local after `$`. Neither mark is in the source.
Meaning meaning(std::string_view language, std::string text) {
    const auto take = [&text](char mark) {
        const auto at = text.find(mark);
        EXPECT_NE(at, std::string::npos) << text;
        text.erase(at, 1);
        return static_cast<std::uint32_t>(at);
    };
    auto use = take('@');
    const auto local = take('$');
    use -= local < use ? 1 : 0;
    const auto& spec = test::language(language);
    const auto tree = parse::parse({.language = spec.ts_language(),
                                    .bytes = text,
                                    .old_tree = nullptr,
                                    .included_ranges = {}},
                                   {})
                          .value();
    const TSNode root = ts_tree_root_node(tree.get());
    EXPECT_FALSE(ts_node_has_error(root)) << text;
    parse::RunResult run;
    const auto queries = spec.queries();
    const auto index = parse::LocalsIndex::build(*queries.scope_query(), root, text, {}, run);
    const TSNode node = ts_node_descendant_for_byte_range(root, use, use + 1);
    const auto* inner = index.inner_definition(node, text);
    const auto site = index.definition_site(node, text, {});
    return {.inner = inner != nullptr && inner->position == local,
            .site = site && site->position == local};
}

TEST(LuaLocals, AnInitializerMeansTheOuterName) {
    EXPECT_EQ(meaning("lua", "local $x = 1\ndo local x = @x end\n").site, true);
    EXPECT_EQ(meaning("lua", "function f() local $x = 1; do local x = @x end end\n"), kMarked);
    EXPECT_EQ(meaning("lua", "function f() local x = 1; do local $x = 2; y(@x) end end\n"),
              kMarked);
}

TEST(LuaLocals, TheLastDeclarationWins) {
    EXPECT_EQ(meaning("lua", "local x = 1; local $x = 2; print(@x)\n").site, true);
    EXPECT_EQ(meaning("lua", "local x = 1; local $x; print(@x)\n").site, true);
    EXPECT_EQ(meaning("lua", "local $x = 1; print(@x); local x = 2\n").site, true);
    EXPECT_EQ(meaning("lua", "print(@x); local $x = 1\n").site, false);
    EXPECT_TRUE(
        meaning("lua", "function f() local x = 1; local $x = 2; y(@x); local x = 3 end\n").inner);
}

std::string java(const std::string& body) {
    return "class A { void use(Object o) { " + body + " } }\n";
}

TEST(JavaLocals, AResourceEndsWithTheTrysBody) {
    EXPECT_EQ(meaning("java", java("try (R $r = open()) { @r.read(); }")), kMarked);
    EXPECT_EQ(meaning("java", java("try (R $r = open(); S s = of(@r)) { }")), kMarked);
    EXPECT_EQ(meaning("java", java("try (R $r = open()) { } finally { @r.close(); }")), kAnother);
    EXPECT_EQ(meaning("java", java("try (R $r = open()) { } catch (E e) { @r.close(); }")),
              kAnother);
}

TEST(JavaLocals, APatternIsSeenWhereItMatched) {
    EXPECT_EQ(meaning("java", java("if (o instanceof String $x) { use(@x); }")), kMarked);
    EXPECT_EQ(meaning("java", java("if (o instanceof String $x && @x.isEmpty()) { }")), kMarked);
    EXPECT_EQ(meaning("java", java("if (o instanceof String $x) { } else { use(@x); }")), kAnother);
    EXPECT_EQ(meaning("java", java("if (o instanceof String $x) { } use(@x);")), kAnother);
    EXPECT_EQ(meaning("java", java("if (!(o instanceof String $x)) { return; } use(@x);")),
              kMarked);
    EXPECT_EQ(meaning("java", java("if (!(o instanceof String $x)) { } else { use(@x); }")),
              kMarked);
    EXPECT_EQ(meaning("java", java("use(o instanceof String $x ? @x : y);")), kMarked);
    EXPECT_EQ(meaning("java", java("use(o instanceof String $x ? y : @x);")), kAnother);
}

TEST(KotlinLocals, APlainConstructorParameterIsForInitializers) {
    EXPECT_EQ(meaning("kotlin", "class C($n: Int) { val twice = @n * 2 }\n"), kMarked);
    EXPECT_EQ(meaning("kotlin", "class C($n: Int) { init { use(@n) } }\n"), kMarked);
    EXPECT_EQ(meaning("kotlin", "class C($n: Int) : Base(@n)\n"), kMarked);
    EXPECT_EQ(meaning("kotlin", "class C($n: Int) { val f = { @n } }\n"), kMarked);
    EXPECT_EQ(meaning("kotlin", "class C($n: Int) { val o = object : I { fun f() = @n } }\n"),
              kMarked);
    EXPECT_EQ(meaning("kotlin", "class C($n: Int) { fun read() = @n }\n"), kAnother);
    EXPECT_EQ(meaning("kotlin", "class C($n: Int) { val m: Int get() = @n }\n"), kAnother);
    EXPECT_EQ(meaning("kotlin", "class C($n: Int) {\n  val m: Int\n    get() { return @n }\n}\n"),
              kAnother);
    EXPECT_EQ(meaning("kotlin", "class C($n: Int) { class D { val m = @n } }\n"), kAnother);
    EXPECT_EQ(meaning("kotlin", "class C($n: Int) { companion object { val m = @n } }\n"),
              kAnother);
    EXPECT_EQ(meaning("kotlin", "enum class E($n: Int) { A(1) { override fun f() = @n }; }\n"),
              kAnother);
}

TEST(KotlinLocals, APropertyParameterIsAMember) {
    EXPECT_EQ(meaning("kotlin", "class C(val $n: Int) { fun read() = @n }\n"), kMarked);
    EXPECT_EQ(meaning("kotlin", "class C(private var $n: Int) { fun read() = @n }\n"), kMarked);
}

class ScriptLocals : public testing::TestWithParam<std::string> {
protected:
    static Meaning in(const std::string& text) { return meaning(GetParam(), text); }
};

TEST_P(ScriptLocals, AVarBelongsToItsFunction) {
    EXPECT_EQ(in("function f() { if (a) { var $x = 1; } g(@x); }\n"), kMarked);
    EXPECT_EQ(in("function f() { if (a) var $x = 1; g(@x); }\n"), kMarked);
    EXPECT_EQ(in("function f() { do var $x = 1; while (a); g(@x); }\n"), kMarked);
    EXPECT_EQ(in("function f() { if (a) { var { $x } = b; } g(@x); }\n"), kMarked);
    EXPECT_EQ(in("function f() { for (var $x of b) { } g(@x); }\n"), kMarked);
    EXPECT_EQ(in("function f() { for (var $x = 0; ; ) { } g(@x); }\n"), kMarked);
    EXPECT_EQ(in("function f() { g(@x); { var $x = 1; } }\n"), kMarked) << "hoisted";
    EXPECT_EQ(in("const f = () => { { var $x = 1; } g(@x); }\n"), kMarked);
    EXPECT_EQ(in("function f() { h(() => { var $x = 1; }); g(@x); }\n"), kAnother);
    EXPECT_EQ(in("function f() { { var h = ($x) => 1; } g(@x); }\n"), kAnother);
    EXPECT_EQ(in("function f(a = @x) { var $x = 1; }\n"), kAnother);
}

TEST_P(ScriptLocals, ALetBelongsToItsBlock) {
    EXPECT_EQ(in("function f() { switch (a) { case 0: let $x = 1; } g(@x); }\n"), kAnother);
    EXPECT_EQ(in("function f() { switch (a) { case 0: let $x = 1; default: g(@x); } }\n"), kMarked);
    EXPECT_EQ(in("function f() { switch (a) { case 0: var $x = 1; } g(@x); }\n"), kMarked);
    EXPECT_EQ(in("function f() { if (a) { let $x = 1; g(@x); } }\n"), kMarked);
    EXPECT_EQ(in("function f() { if (a) { let $x = 1; } g(@x); }\n"), kAnother);
    EXPECT_EQ(in("function f() { if (a) { const $x = 1; } g(@x); }\n"), kAnother);
    EXPECT_EQ(in("function f() { for (const $x of b) { } g(@x); }\n"), kAnother);
}

TEST_P(ScriptLocals, ALoopTargetWithoutAKeywordIsTheOuterVariable) {
    EXPECT_EQ(in("function f() { let $x; for (x of b) { g(@x); } }\n"), kMarked);
    EXPECT_EQ(in("function f() { for (const $x of b) { g(@x); } }\n"), kMarked);
    EXPECT_EQ(in("function f() { for (let $x in b) { g(@x); } }\n"), kMarked);
}

INSTANTIATE_TEST_SUITE_P(Languages, ScriptLocals,
                         testing::Values("javascript", "typescript", "tsx"),
                         [](const auto& param) { return param.param; });

} // namespace
